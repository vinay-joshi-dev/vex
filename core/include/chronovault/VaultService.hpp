#pragma once

#include "chronovault/common/Error.hpp"
#include "chronovault/common/Logger.hpp"
#include "chronovault/common/Types.hpp"
#include "chronovault/compression/ZstdCompressor.hpp"
#include "chronovault/db/Repositories.hpp"
#include "chronovault/db/SqliteConnection.hpp"
#include "chronovault/deduplication/DedupCoordinator.hpp"
#include "chronovault/encryption/CryptoEngine.hpp"
#include "chronovault/filesystem/FileScanner.hpp"
#include "chronovault/merkle/IntegrityVerifier.hpp"
#include "chronovault/platform/Platform.hpp"
#include "chronovault/recovery/RecoveryEngine.hpp"
#include "chronovault/restoration/RestoreEngine.hpp"
#include "chronovault/snapshots/SnapshotEngine.hpp"
#include "chronovault/storage/ChunkStore.hpp"

#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace chronovault {

struct SnapshotInspection {
    db::SnapshotRecord snapshot;
    std::vector<db::SnapshotEntryRecord> entries;
};

struct VaultStatusInfo {
    std::filesystem::path vault_root;
    VaultSettings settings;
    bool unlocked{true};
    db::StorageStatsRecord storage_stats;
    RecoveryDiagnosis recovery_diagnosis;
    std::vector<db::SourceRecord> sources;
    std::vector<db::SnapshotRecord> snapshots;
    std::vector<db::JournalRecord> recent_journal;
};

class VaultService {
public:
    ~VaultService();

    VaultService(const VaultService&) = delete;
    VaultService& operator=(const VaultService&) = delete;

    [[nodiscard]] static Result<std::unique_ptr<VaultService>> init_vault(
        const std::filesystem::path& vault_root,
        const VaultSettings& settings = {},
        std::optional<std::string_view> passphrase = std::nullopt,
        bool interactive_kdf = false,
        std::shared_ptr<Logger> logger = nullptr);

    [[nodiscard]] static Result<std::unique_ptr<VaultService>> open_vault(
        const std::filesystem::path& vault_root,
        std::optional<std::string_view> passphrase = std::nullopt,
        std::shared_ptr<Logger> logger = nullptr);

    [[nodiscard]] const std::filesystem::path& vault_root() const noexcept { return vault_root_; }
    [[nodiscard]] VaultSettings settings() const;
    [[nodiscard]] bool is_encrypted() const noexcept;
    [[nodiscard]] bool is_unlocked() const noexcept;
    [[nodiscard]] std::shared_ptr<Logger> logger() const noexcept { return logger_; }

    [[nodiscard]] VoidResult unlock(std::string_view passphrase);
    [[nodiscard]] VoidResult update_settings(const VaultSettings& settings);

    [[nodiscard]] Result<db::SourceRecord> add_source(
        const std::filesystem::path& source_dir,
        const std::vector<std::string>& exclusions = {},
        bool ignore_hidden = false,
        bool follow_symlinks = false);

    [[nodiscard]] VoidResult update_source_exclusions(
        std::int64_t source_id,
        const std::vector<std::string>& exclusions,
        bool ignore_hidden);

    [[nodiscard]] VoidResult remove_source(std::int64_t source_id);
    [[nodiscard]] Result<std::vector<db::SourceRecord>> list_sources();

    [[nodiscard]] Result<ScanResult> scan_source(
        std::int64_t source_id,
        std::stop_token stop_token = {},
        const ScanProgressCallback& progress_cb = {});

    [[nodiscard]] Result<SnapshotSummary> create_snapshot(
        std::int64_t source_id,
        std::string_view name = "",
        bool verify_unchanged = false,
        std::optional<std::uint32_t> worker_override = std::nullopt,
        std::stop_token stop_token = {},
        const SnapshotProgressCallback& progress_cb = {});

    [[nodiscard]] Result<std::vector<db::SnapshotRecord>> list_snapshots();
    [[nodiscard]] Result<SnapshotInspection> inspect_snapshot(SnapshotId snapshot_id);
    [[nodiscard]] Result<SnapshotDiff> compare_snapshots(SnapshotId snap_a, SnapshotId snap_b);
    [[nodiscard]] Result<std::vector<db::FileVersionRecord>> file_history(std::string_view relative_path);
    [[nodiscard]] Result<std::vector<db::ChunkRecord>> list_chunks();
    [[nodiscard]] VoidResult delete_snapshot(SnapshotId snapshot_id);

    [[nodiscard]] Result<GcReport> run_gc(std::stop_token stop_token = {});

    [[nodiscard]] Result<VerificationReport> verify_snapshot(
        SnapshotId snapshot_id,
        bool verify_payloads = true,
        std::stop_token stop_token = {},
        const VerifyProgressCallback& progress_cb = {});

    [[nodiscard]] Result<VaultVerificationReport> verify_vault(
        bool verify_payloads = true,
        std::stop_token stop_token = {},
        const VerifyProgressCallback& progress_cb = {});

    [[nodiscard]] Result<std::vector<RestoreConflict>> inspect_restore_conflicts(
        const RestoreOptions& options);

    [[nodiscard]] Result<RestoreReport> restore(
        const RestoreOptions& options,
        std::stop_token stop_token = {},
        const RestoreProgressCallback& progress_cb = {});

    [[nodiscard]] Result<RecoveryDiagnosis> inspect_recovery();
    [[nodiscard]] Result<RecoveryReport> run_recovery(bool remove_orphans = true);
    [[nodiscard]] Result<VaultStatusInfo> status();

private:
    VaultService(
        std::filesystem::path vault_root,
        VaultSettings settings,
        std::optional<KeyEnvelope> key_envelope,
        platform::AdvisoryFileLock lock,
        db::SqliteConnection conn,
        std::shared_ptr<Logger> logger,
        std::shared_ptr<ZstdCompressor> compressor,
        std::shared_ptr<SodiumAeadCipher> cipher);

    [[nodiscard]] VoidResult save_manifest_locked() const;
    void apply_compressor_locked();

    mutable std::mutex mutex_;
    std::filesystem::path vault_root_;
    VaultSettings settings_;
    std::optional<KeyEnvelope> key_envelope_;
    platform::AdvisoryFileLock lock_;
    db::SqliteConnection conn_;
    std::shared_ptr<Logger> logger_;
    std::shared_ptr<ZstdCompressor> compressor_;
    std::shared_ptr<SodiumAeadCipher> cipher_;
    ChunkStore chunk_store_;
    DedupCoordinator dedup_;
};

}  // namespace chronovault
