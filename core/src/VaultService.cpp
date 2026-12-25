#include "chronovault/VaultService.hpp"

#include "chronovault/chunking/FastCdcChunker.hpp"
#include "chronovault/db/MigrationRunner.hpp"
#include "chronovault/db/Transaction.hpp"

#include <nlohmann/json.hpp>

namespace chronovault {
namespace {

nlohmann::json serialize_manifest(
    const VaultSettings& s,
    const std::optional<KeyEnvelope>& env) {
    nlohmann::json j{
        {"schema_version", s.schema_version},
        {"chunking", {
            {"min_size", s.chunking.min_size},
            {"avg_size", s.chunking.avg_size},
            {"max_size", s.chunking.max_size},
        }},
        {"compression", {
            {"enabled", s.compression.enabled},
            {"level", s.compression.level},
            {"max_decompressed_bytes", s.compression.max_decompressed_bytes},
        }},
        {"worker_count", s.worker_count},
        {"encrypted", s.encrypted},
    };
    if (env.has_value()) {
        j["key_envelope"] = env->to_json();
    }
    return j;
}

Result<std::pair<VaultSettings, std::optional<KeyEnvelope>>> parse_manifest(
    const std::filesystem::path& manifest_path) {
    auto bytes = platform::read_file_bytes(manifest_path);
    if (!bytes.has_value()) {
        return std::unexpected(bytes.error());
    }
    const auto j = nlohmann::json::parse(bytes->begin(), bytes->end(), nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        return fail(ErrorCode::CorruptedData, "Invalid vault.json manifest");
    }

    VaultSettings s;
    s.schema_version = j.value("schema_version", 1U);
    if (j.contains("chunking") && j["chunking"].is_object()) {
        const auto& c = j["chunking"];
        s.chunking.min_size = c.value("min_size", kDefaultMinChunkSize);
        s.chunking.avg_size = c.value("avg_size", kDefaultAvgChunkSize);
        s.chunking.max_size = c.value("max_size", kDefaultMaxChunkSize);
    }
    if (j.contains("compression") && j["compression"].is_object()) {
        const auto& comp = j["compression"];
        s.compression.enabled = comp.value("enabled", true);
        s.compression.level = comp.value("level", kDefaultCompressionLevel);
        s.compression.max_decompressed_bytes = comp.value("max_decompressed_bytes", kMaxSupportedChunkSize);
    }
    s.worker_count = j.value("worker_count", 0U);
    s.encrypted = j.value("encrypted", false);

    if (!s.chunking.is_valid()) {
        return fail(ErrorCode::CorruptedData, "Invalid chunking configuration in vault.json");
    }

    std::optional<KeyEnvelope> env;
    if (s.encrypted) {
        if (!j.contains("key_envelope")) {
            return fail(ErrorCode::CorruptedData, "Encrypted vault missing key_envelope in vault.json");
        }
        auto parsed_env = KeyEnvelope::from_json(j["key_envelope"]);
        if (!parsed_env.has_value()) {
            return std::unexpected(parsed_env.error());
        }
        env = std::move(*parsed_env);
    }

    return std::make_pair(s, std::move(env));
}

}  // namespace

VaultService::VaultService(
    std::filesystem::path vault_root,
    VaultSettings settings,
    std::optional<KeyEnvelope> key_envelope,
    platform::AdvisoryFileLock lock,
    db::SqliteConnection conn,
    std::shared_ptr<Logger> logger,
    std::shared_ptr<ZstdCompressor> compressor,
    std::shared_ptr<SodiumAeadCipher> cipher)
    : vault_root_(std::move(vault_root)),
      settings_(settings),
      key_envelope_(std::move(key_envelope)),
      lock_(std::move(lock)),
      conn_(std::move(conn)),
      logger_(logger ? std::move(logger) : make_null_logger()),
      compressor_(std::move(compressor)),
      cipher_(std::move(cipher)),
      chunk_store_(vault_root_, logger_, settings_.compression.enabled ? compressor_ : nullptr, cipher_) {}

VaultService::~VaultService() = default;

Result<std::unique_ptr<VaultService>> VaultService::init_vault(
    const std::filesystem::path& vault_root,
    const VaultSettings& settings,
    std::optional<std::string_view> passphrase,
    bool interactive_kdf,
    std::shared_ptr<Logger> logger) {
    if (!settings.chunking.is_valid()) {
        return fail(ErrorCode::InvalidArgument, "Invalid FastCDC chunking configuration");
    }

    std::error_code ec;
    const auto abs_root = std::filesystem::weakly_canonical(vault_root, ec);
    const auto effective_root = ec ? vault_root : abs_root;
    const auto manifest_path = effective_root / "vault.json";
    if (std::filesystem::exists(manifest_path, ec)) {
        return fail(ErrorCode::AlreadyExists, "Vault already initialized at path", platform::path_to_utf8(effective_root));
    }

    VaultSettings final_settings = settings;
    std::optional<KeyEnvelope> env;
    std::shared_ptr<SodiumAeadCipher> cipher;

    if (final_settings.encrypted) {
        if (!passphrase.has_value() || passphrase->empty()) {
            return fail(ErrorCode::PassphraseRequired, "Passphrase is required to initialize an encrypted vault");
        }
        auto created = KeyManager::create_vault_key(*passphrase, interactive_kdf);
        if (!created.has_value()) {
            return std::unexpected(created.error());
        }
        env = std::move(created->second);
        auto c = SodiumAeadCipher::create(std::move(created->first));
        if (!c.has_value()) {
            return std::unexpected(c.error());
        }
        cipher = std::make_shared<SodiumAeadCipher>(std::move(*c));
    }

    auto zstd = ZstdCompressor::create(
        final_settings.compression.level,
        final_settings.compression.max_decompressed_bytes);
    if (!zstd.has_value()) {
        return std::unexpected(zstd.error());
    }
    auto compressor = std::make_shared<ZstdCompressor>(std::move(*zstd));

    std::filesystem::create_directories(effective_root / "chunks", ec);
    std::filesystem::create_directories(effective_root / "tmp", ec);
    std::filesystem::create_directories(effective_root / "logs", ec);
    if (ec) {
        return fail(ErrorCode::IoError, ec.message(), platform::path_to_utf8(effective_root));
    }

    auto lock = platform::AdvisoryFileLock::try_acquire(effective_root / "vault.lock");
    if (!lock.has_value()) {
        return std::unexpected(lock.error());
    }

    auto conn = db::SqliteConnection::open(effective_root / "vault.db");
    if (!conn.has_value()) {
        return std::unexpected(conn.error());
    }
    if (auto m = db::MigrationRunner::migrate(*conn); !m.has_value()) {
        return std::unexpected(m.error());
    }

    const std::string manifest_str = serialize_manifest(final_settings, env).dump(2) + "\n";
    if (auto wr = platform::atomic_write_file(
            manifest_path,
            std::span<const std::uint8_t>(
                reinterpret_cast<const std::uint8_t*>(manifest_str.data()), manifest_str.size()),
            effective_root / "tmp");
        !wr.has_value()) {
        return std::unexpected(wr.error());
    }

    if (!logger) {
        logger = std::make_shared<Logger>(LogLevel::Info, false);
    }
    (void)logger->set_file_sink(effective_root / "logs" / "chronovault.log");

    auto service = std::unique_ptr<VaultService>(new VaultService(
        effective_root,
        final_settings,
        std::move(env),
        std::move(*lock),
        std::move(*conn),
        std::move(logger),
        std::move(compressor),
        std::move(cipher)));

    service->logger_->info("VaultService", "Vault initialized",
                           {{"root", platform::path_to_utf8(effective_root)},
                            {"encrypted", final_settings.encrypted ? "true" : "false"}});
    return service;
}

Result<std::unique_ptr<VaultService>> VaultService::open_vault(
    const std::filesystem::path& vault_root,
    std::optional<std::string_view> passphrase,
    std::shared_ptr<Logger> logger) {
    std::error_code ec;
    const auto abs_root = std::filesystem::weakly_canonical(vault_root, ec);
    const auto effective_root = ec ? vault_root : abs_root;
    const auto manifest_path = effective_root / "vault.json";
    if (!std::filesystem::is_regular_file(manifest_path, ec)) {
        return fail(ErrorCode::NotFound, "Not a valid ChronoVault directory (missing vault.json)", platform::path_to_utf8(effective_root));
    }

    auto parsed = parse_manifest(manifest_path);
    if (!parsed.has_value()) {
        return std::unexpected(parsed.error());
    }
    auto [settings, env] = std::move(*parsed);

    std::shared_ptr<SodiumAeadCipher> cipher;
    if (settings.encrypted && passphrase.has_value() && !passphrase->empty()) {
        auto mk = KeyManager::unlock_vault_key(*passphrase, *env);
        if (!mk.has_value()) {
            return std::unexpected(mk.error());
        }
        auto c = SodiumAeadCipher::create(std::move(*mk));
        if (!c.has_value()) {
            return std::unexpected(c.error());
        }
        cipher = std::make_shared<SodiumAeadCipher>(std::move(*c));
    }

    auto zstd = ZstdCompressor::create(
        settings.compression.level,
        settings.compression.max_decompressed_bytes);
    if (!zstd.has_value()) {
        return std::unexpected(zstd.error());
    }
    auto compressor = std::make_shared<ZstdCompressor>(std::move(*zstd));

    auto lock = platform::AdvisoryFileLock::try_acquire(effective_root / "vault.lock");
    if (!lock.has_value()) {
        return std::unexpected(lock.error());
    }

    auto conn = db::SqliteConnection::open(effective_root / "vault.db");
    if (!conn.has_value()) {
        return std::unexpected(conn.error());
    }
    if (auto m = db::MigrationRunner::migrate(*conn); !m.has_value()) {
        return std::unexpected(m.error());
    }

    if (!logger) {
        logger = std::make_shared<Logger>(LogLevel::Info, false);
    }
    (void)logger->set_file_sink(effective_root / "logs" / "chronovault.log");

    auto service = std::unique_ptr<VaultService>(new VaultService(
        effective_root,
        settings,
        std::move(env),
        std::move(*lock),
        std::move(*conn),
        std::move(logger),
        std::move(compressor),
        std::move(cipher)));

    db::ChunkRepository chunk_repo(service->conn_);
    if (auto hashes = chunk_repo.list_all_hashes(); hashes.has_value()) {
        service->dedup_.seed(*hashes);
    }

    return service;
}

VaultSettings VaultService::settings() const {
    std::lock_guard lock(mutex_);
    return settings_;
}

bool VaultService::is_encrypted() const noexcept {
    std::lock_guard lock(mutex_);
    return settings_.encrypted;
}

bool VaultService::is_unlocked() const noexcept {
    std::lock_guard lock(mutex_);
    return !settings_.encrypted || cipher_ != nullptr;
}

VoidResult VaultService::unlock(std::string_view passphrase) {
    std::lock_guard lock(mutex_);
    if (!settings_.encrypted) {
        return {};
    }
    if (!key_envelope_.has_value()) {
        return fail(ErrorCode::CorruptedData, "Missing key envelope for encrypted vault");
    }
    auto mk = KeyManager::unlock_vault_key(passphrase, *key_envelope_);
    if (!mk.has_value()) {
        return std::unexpected(mk.error());
    }
    auto c = SodiumAeadCipher::create(std::move(*mk));
    if (!c.has_value()) {
        return std::unexpected(c.error());
    }
    cipher_ = std::make_shared<SodiumAeadCipher>(std::move(*c));
    chunk_store_.set_cipher(cipher_);
    return {};
}

VoidResult VaultService::save_manifest_locked() const {
    const std::string manifest_str = serialize_manifest(settings_, key_envelope_).dump(2) + "\n";
    return platform::atomic_write_file(
        vault_root_ / "vault.json",
        std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t*>(manifest_str.data()), manifest_str.size()),
        vault_root_ / "tmp");
}

void VaultService::apply_compressor_locked() {
    auto zstd = ZstdCompressor::create(
        settings_.compression.level,
        settings_.compression.max_decompressed_bytes);
    if (zstd.has_value()) {
        compressor_ = std::make_shared<ZstdCompressor>(std::move(*zstd));
    }
    chunk_store_.set_compressor(settings_.compression.enabled ? compressor_ : nullptr);
}

VoidResult VaultService::update_settings(const VaultSettings& settings) {
    std::lock_guard lock(mutex_);
    if (!settings.chunking.is_valid()) {
        return fail(ErrorCode::InvalidArgument, "Invalid chunking configuration");
    }
    auto zstd = ZstdCompressor::create(
        settings.compression.level,
        settings.compression.max_decompressed_bytes);
    if (!zstd.has_value()) {
        return std::unexpected(zstd.error());
    }

    settings_.chunking = settings.chunking;
    settings_.compression = settings.compression;
    settings_.worker_count = settings.worker_count;
    compressor_ = std::make_shared<ZstdCompressor>(std::move(*zstd));
    chunk_store_.set_compressor(settings_.compression.enabled ? compressor_ : nullptr);
    return save_manifest_locked();
}

Result<db::SourceRecord> VaultService::add_source(
    const std::filesystem::path& source_dir,
    const std::vector<std::string>& exclusions,
    bool ignore_hidden,
    bool follow_symlinks) {
    std::lock_guard lock(mutex_);
    std::error_code ec;
    const auto canonical = std::filesystem::weakly_canonical(source_dir, ec);
    const auto& effective = ec ? source_dir : canonical;
    if (!std::filesystem::is_directory(effective, ec)) {
        return fail(ErrorCode::InvalidArgument, "Source path is not an existing directory", platform::path_to_utf8(effective));
    }
    db::SourceRepository repo(conn_);
    return repo.add(platform::path_to_utf8(effective), exclusions, ignore_hidden, follow_symlinks);
}

VoidResult VaultService::update_source_exclusions(
    std::int64_t source_id,
    const std::vector<std::string>& exclusions,
    bool ignore_hidden) {
    std::lock_guard lock(mutex_);
    db::SourceRepository repo(conn_);
    return repo.update_exclusions(source_id, exclusions, ignore_hidden);
}

VoidResult VaultService::remove_source(std::int64_t source_id) {
    std::lock_guard lock(mutex_);
    db::SourceRepository repo(conn_);
    return repo.remove(source_id);
}

Result<std::vector<db::SourceRecord>> VaultService::list_sources() {
    std::lock_guard lock(mutex_);
    db::SourceRepository repo(conn_);
    return repo.list_all();
}

Result<ScanResult> VaultService::scan_source(
    std::int64_t source_id,
    std::stop_token stop_token,
    const ScanProgressCallback& progress_cb) {
    std::lock_guard lock(mutex_);
    db::SourceRepository src_repo(conn_);
    db::SnapshotRepository snap_repo(conn_);
    auto src_opt = src_repo.find_by_id(source_id);
    if (!src_opt.has_value()) return std::unexpected(src_opt.error());
    if (!src_opt->has_value()) return fail(ErrorCode::NotFound, "Source not found");
    const auto& src = **src_opt;

    ScanOptions opts;
    opts.exclusions = ExclusionRules(src.exclusions);
    opts.exclusions.set_ignore_hidden(src.ignore_hidden);
    opts.follow_symlinks = src.follow_symlinks;

    auto latest = snap_repo.find_latest_committed(source_id);
    if (latest.has_value() && latest->has_value()) {
        auto entries = snap_repo.list_entries((*latest)->id);
        if (entries.has_value()) {
            for (const auto& e : *entries) {
                EntryType et = EntryType::RegularFile;
                if (e.entry_type == 2U) et = EntryType::Directory;
                else if (e.entry_type == 3U) et = EntryType::Symlink;
                opts.prior_state.emplace(
                    e.relative_path,
                    PriorFileState{e.size_bytes, e.mtime_ns, e.permissions, et});
            }
        }
    }

    FileScanner scanner(logger_);
    return scanner.scan(platform::utf8_to_path(src.root_path), opts, stop_token, progress_cb);
}

Result<SnapshotSummary> VaultService::create_snapshot(
    std::int64_t source_id,
    std::string_view name,
    bool verify_unchanged,
    std::optional<std::uint32_t> worker_override,
    std::stop_token stop_token,
    const SnapshotProgressCallback& progress_cb) {
    std::lock_guard lock(mutex_);
    if (settings_.encrypted && !cipher_) {
        return fail(ErrorCode::PassphraseRequired, "Vault is encrypted and locked; unlock before creating snapshot");
    }

    auto chunker = FastCdcChunker::create(settings_.chunking);
    if (!chunker.has_value()) return std::unexpected(chunker.error());

    SnapshotCreateOptions opts;
    opts.source_id = source_id;
    opts.name = std::string(name);
    opts.verify_unchanged_contents = verify_unchanged;
    opts.worker_count = worker_override.value_or(settings_.worker_count);

    SnapshotEngine engine(logger_);
    return engine.create_snapshot(conn_, chunk_store_, dedup_, *chunker, opts, stop_token, progress_cb);
}

Result<std::vector<db::SnapshotRecord>> VaultService::list_snapshots() {
    std::lock_guard lock(mutex_);
    db::SnapshotRepository repo(conn_);
    return repo.list_committed();
}

Result<SnapshotInspection> VaultService::inspect_snapshot(SnapshotId snapshot_id) {
    std::lock_guard lock(mutex_);
    db::SnapshotRepository repo(conn_);
    auto snap = repo.find_by_id(snapshot_id);
    if (!snap.has_value()) return std::unexpected(snap.error());
    if (!snap->has_value()) return fail(ErrorCode::NotFound, "Snapshot not found", std::to_string(snapshot_id));
    auto entries = repo.list_entries(snapshot_id);
    if (!entries.has_value()) return std::unexpected(entries.error());
    return SnapshotInspection{**snap, std::move(*entries)};
}

Result<SnapshotDiff> VaultService::compare_snapshots(SnapshotId snap_a, SnapshotId snap_b) {
    std::lock_guard lock(mutex_);
    SnapshotEngine engine(logger_);
    return engine.compare_snapshots(conn_, snap_a, snap_b);
}

Result<std::vector<db::FileVersionRecord>> VaultService::file_history(std::string_view relative_path) {
    std::lock_guard lock(mutex_);
    db::SnapshotRepository repo(conn_);
    return repo.list_file_history(relative_path);
}

Result<std::vector<db::ChunkRecord>> VaultService::list_chunks() {
    std::lock_guard lock(mutex_);
    db::ChunkRepository repo(conn_);
    return repo.list_all();
}

VoidResult VaultService::delete_snapshot(SnapshotId snapshot_id) {
    std::lock_guard lock(mutex_);
    SnapshotEngine engine(logger_);
    return engine.delete_snapshot(conn_, snapshot_id);
}

Result<GcReport> VaultService::run_gc(std::stop_token stop_token) {
    std::lock_guard lock(mutex_);
    SnapshotEngine engine(logger_);
    auto rep = engine.collect_garbage(conn_, chunk_store_, stop_token);
    if (rep.has_value()) {
        db::ChunkRepository chunk_repo(conn_);
        DedupCoordinator fresh;
        if (auto hashes = chunk_repo.list_all_hashes(); hashes.has_value()) {
            fresh.seed(*hashes);
        }
        dedup_.seed({});
    }
    return rep;
}

Result<VerificationReport> VaultService::verify_snapshot(
    SnapshotId snapshot_id,
    bool verify_payloads,
    std::stop_token stop_token,
    const VerifyProgressCallback& progress_cb) {
    std::lock_guard lock(mutex_);
    if (verify_payloads && settings_.encrypted && !cipher_) {
        return fail(ErrorCode::PassphraseRequired, "Vault is encrypted and locked; unlock before payload verification");
    }
    IntegrityVerifier verifier(logger_);
    return verifier.verify_snapshot(conn_, chunk_store_, snapshot_id, verify_payloads, stop_token, progress_cb);
}

Result<VaultVerificationReport> VaultService::verify_vault(
    bool verify_payloads,
    std::stop_token stop_token,
    const VerifyProgressCallback& progress_cb) {
    std::lock_guard lock(mutex_);
    if (verify_payloads && settings_.encrypted && !cipher_) {
        return fail(ErrorCode::PassphraseRequired, "Vault is encrypted and locked; unlock before payload verification");
    }
    IntegrityVerifier verifier(logger_);
    return verifier.verify_vault(conn_, chunk_store_, verify_payloads, stop_token, progress_cb);
}

Result<std::vector<RestoreConflict>> VaultService::inspect_restore_conflicts(
    const RestoreOptions& options) {
    std::lock_guard lock(mutex_);
    RestoreEngine engine(logger_);
    return engine.inspect_conflicts(conn_, options);
}

Result<RestoreReport> VaultService::restore(
    const RestoreOptions& options,
    std::stop_token stop_token,
    const RestoreProgressCallback& progress_cb) {
    std::lock_guard lock(mutex_);
    if (settings_.encrypted && !cipher_) {
        return fail(ErrorCode::PassphraseRequired, "Vault is encrypted and locked; unlock before restoring");
    }
    RestoreEngine engine(logger_);
    return engine.restore(conn_, chunk_store_, options, stop_token, progress_cb);
}

Result<RecoveryDiagnosis> VaultService::inspect_recovery() {
    std::lock_guard lock(mutex_);
    RecoveryEngine engine(logger_);
    return engine.inspect(conn_, chunk_store_);
}

Result<RecoveryReport> VaultService::run_recovery(bool remove_orphans) {
    std::lock_guard lock(mutex_);
    RecoveryEngine engine(logger_);
    return engine.recover(conn_, chunk_store_, remove_orphans);
}

Result<VaultStatusInfo> VaultService::status() {
    std::lock_guard lock(mutex_);
    VaultStatusInfo info;
    info.vault_root = vault_root_;
    info.settings = settings_;
    info.unlocked = !settings_.encrypted || cipher_ != nullptr;

    db::ChunkRepository chunk_repo(conn_);
    auto st = chunk_repo.get_storage_stats();
    if (!st.has_value()) return std::unexpected(st.error());
    info.storage_stats = *st;

    RecoveryEngine rec(logger_);
    auto diag = rec.inspect(conn_, chunk_store_);
    if (!diag.has_value()) return std::unexpected(diag.error());
    info.recovery_diagnosis = std::move(*diag);

    db::SourceRepository src_repo(conn_);
    auto srcs = src_repo.list_all();
    if (!srcs.has_value()) return std::unexpected(srcs.error());
    info.sources = std::move(*srcs);

    db::SnapshotRepository snap_repo(conn_);
    auto snaps = snap_repo.list_committed();
    if (!snaps.has_value()) return std::unexpected(snaps.error());
    info.snapshots = std::move(*snaps);

    db::JournalRepository j_repo(conn_);
    auto jr = j_repo.list_recent(20);
    if (!jr.has_value()) return std::unexpected(jr.error());
    info.recent_journal = std::move(*jr);

    return info;
}

}  // namespace chronovault
