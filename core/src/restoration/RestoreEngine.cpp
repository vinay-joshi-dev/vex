#include "chronovault/restoration/RestoreEngine.hpp"

#include "chronovault/chunking/FastCdcChunker.hpp"
#include "chronovault/db/Transaction.hpp"
#include "chronovault/hashing/Blake3Hasher.hpp"
#include "chronovault/merkle/MerkleTree.hpp"
#include "chronovault/platform/Platform.hpp"

#include <atomic>
#include <chrono>
#include <fstream>
#include <vector>

namespace chronovault {
namespace {

std::atomic<std::uint64_t> g_restore_tmp_seq{1};

bool is_safe_relative_path(std::string_view rel) noexcept {
    if (rel.empty() || rel.front() == '/' || rel.front() == '\\') {
        return false;
    }
    if (rel.size() >= 2 && rel[1] == ':') {
        return false;
    }
    std::size_t start = 0;
    while (start < rel.size()) {
        const auto slash = rel.find('/', start);
        const auto seg = slash == std::string_view::npos
                             ? rel.substr(start)
                             : rel.substr(start, slash - start);
        if (seg == ".." || seg == ".") {
            return false;
        }
        if (slash == std::string_view::npos) break;
        start = slash + 1;
    }
    return true;
}

std::string normalize_target_prefix(std::string target) {
    std::replace(target.begin(), target.end(), '\\', '/');
    while (!target.empty() && target.front() == '/') {
        target.erase(0, 1);
    }
    while (!target.empty() && target.back() == '/') {
        target.pop_back();
    }
    return target;
}

bool entry_matches_target(std::string_view entry_rel, std::string_view target) noexcept {
    if (target.empty()) {
        return true;
    }
    if (entry_rel == target) {
        return true;
    }
    if (entry_rel.size() > target.size() &&
        entry_rel.starts_with(target) &&
        entry_rel[target.size()] == '/') {
        return true;
    }
    return false;
}

std::filesystem::path compute_dest_path(
    const std::filesystem::path& dest_dir,
    std::string_view entry_rel,
    std::string_view target_prefix,
    bool strip_prefix,
    bool target_is_single_file) {
    std::string_view rel = entry_rel;
    if (strip_prefix && !target_prefix.empty()) {
        if (target_is_single_file && entry_rel == target_prefix) {
            const auto pos = entry_rel.rfind('/');
            rel = pos == std::string_view::npos ? entry_rel : entry_rel.substr(pos + 1);
        } else if (entry_rel.size() > target_prefix.size() &&
                   entry_rel.starts_with(target_prefix) &&
                   entry_rel[target_prefix.size()] == '/') {
            rel = entry_rel.substr(target_prefix.size() + 1);
        }
    }
    return dest_dir / platform::utf8_to_path(rel);
}

std::filesystem::path make_renamed_path(
    const std::filesystem::path& orig,
    SnapshotId snap_id) {
    const auto parent = orig.parent_path();
    const auto stem = orig.stem();
    const auto ext = orig.extension();
    for (int i = 0; i < 1000; ++i) {
        const std::string suffix = i == 0
                                       ? (".restored-s" + std::to_string(snap_id))
                                       : (".restored-s" + std::to_string(snap_id) + "-" + std::to_string(i));
        auto candidate = parent / (platform::path_to_utf8(stem) + suffix + platform::path_to_utf8(ext));
        std::error_code ec;
        if (!std::filesystem::exists(candidate, ec)) {
            return candidate;
        }
    }
    return parent / (platform::path_to_utf8(stem) + ".restored" + platform::path_to_utf8(ext));
}

Result<std::vector<db::SnapshotEntryRecord>> select_restore_entries(
    db::SnapshotRepository& snap_repo,
    SnapshotId snapshot_id,
    std::string_view target_prefix,
    bool& target_is_single_file) {
    auto snap_opt = snap_repo.find_by_id(snapshot_id);
    if (!snap_opt.has_value()) return std::unexpected(snap_opt.error());
    if (!snap_opt->has_value()) {
        return fail(ErrorCode::NotFound, "Snapshot not found", std::to_string(snapshot_id));
    }
    if ((*snap_opt)->status != db::SnapshotStatus::Committed) {
        return fail(ErrorCode::InvalidSnapshot, "Cannot restore from non-committed snapshot");
    }

    auto all = snap_repo.list_entries(snapshot_id);
    if (!all.has_value()) return std::unexpected(all.error());

    std::vector<db::SnapshotEntryRecord> selected;
    target_is_single_file = false;
    for (auto& e : *all) {
        if (!is_safe_relative_path(e.relative_path)) {
            return fail(
                ErrorCode::CorruptedData,
                "Unsafe relative path in snapshot metadata",
                e.relative_path);
        }
        if (entry_matches_target(e.relative_path, target_prefix)) {
            if (!target_prefix.empty() && e.relative_path == target_prefix && e.entry_type != 2U) {
                target_is_single_file = true;
            }
            selected.push_back(std::move(e));
        }
    }

    if (!target_prefix.empty() && selected.empty()) {
        return fail(
            ErrorCode::NotFound,
            "Target path not found in snapshot",
            std::string(target_prefix));
    }
    return selected;
}

VoidResult verify_restored_file_on_disk(
    const std::filesystem::path& file_path,
    const db::SnapshotEntryRecord& entry,
    const std::vector<db::FileChunkRecord>& chunks) {
    std::error_code ec;
    const auto actual_size = std::filesystem::file_size(file_path, ec);
    if (ec) {
        return fail(ErrorCode::IoError, ec.message(), platform::path_to_utf8(file_path));
    }
    if (actual_size != entry.size_bytes) {
        return fail(
            ErrorCode::CorruptedData,
            "Restored file size mismatch",
            platform::path_to_utf8(file_path));
    }

    std::ifstream ifs(file_path, std::ios::binary);
    if (!ifs.is_open()) {
        return fail(ErrorCode::IoError, "Unable to reopen restored file for verification");
    }

    std::vector<MerkleChunkLeaf> leaves;
    leaves.reserve(chunks.size());
    std::vector<std::uint8_t> buf;

    for (const auto& fc : chunks) {
        buf.resize(static_cast<std::size_t>(fc.chunk_size));
        if (fc.chunk_size > 0) {
            ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(fc.chunk_size));
            if (static_cast<std::uint64_t>(ifs.gcount()) != fc.chunk_size) {
                return fail(ErrorCode::CorruptedData, "Short read during post-restore verification");
            }
        }
        const Digest actual_hash = Blake3Hasher::hash_bytes(buf);
        if (actual_hash != fc.chunk_hash) {
            return fail(
                ErrorCode::HashMismatch,
                "Post-restore chunk hash verification failed",
                entry.relative_path);
        }
        leaves.push_back(MerkleChunkLeaf{fc.chunk_seq, actual_hash, fc.chunk_size});
    }

    const Digest recomputed_merkle = MerkleTree::compute_file_merkle(leaves);
    if (entry.file_merkle.has_value() && *entry.file_merkle != recomputed_merkle) {
        return fail(
            ErrorCode::HashMismatch,
            "Post-restore file Merkle verification failed",
            entry.relative_path);
    }
    return {};
}

}  // namespace

RestoreEngine::RestoreEngine(std::shared_ptr<Logger> logger)
    : logger_(logger ? std::move(logger) : make_null_logger()) {}

Result<std::vector<RestoreConflict>> RestoreEngine::inspect_conflicts(
    db::SqliteConnection& conn,
    const RestoreOptions& options) const {
    db::SnapshotRepository snap_repo(conn);
    const std::string target = normalize_target_prefix(options.target_relative_path);
    bool single_file = false;
    auto selected = select_restore_entries(snap_repo, options.snapshot_id, target, single_file);
    if (!selected.has_value()) return std::unexpected(selected.error());

    std::vector<RestoreConflict> conflicts;
    std::error_code ec;
    for (const auto& entry : *selected) {
        if (entry.entry_type == 2U) {
            continue;
        }
        const auto dest = compute_dest_path(
            options.destination_dir, entry.relative_path, target, options.strip_target_prefix, single_file);
        if (std::filesystem::exists(std::filesystem::symlink_status(dest, ec))) {
            const auto sz = std::filesystem::is_regular_file(dest, ec)
                                ? std::filesystem::file_size(dest, ec)
                                : 0ULL;
            conflicts.push_back(RestoreConflict{entry.relative_path, dest, ec ? 0ULL : sz});
        }
    }
    return conflicts;
}

Result<RestoreReport> RestoreEngine::restore(
    db::SqliteConnection& conn,
    const ChunkStore& chunk_store,
    const RestoreOptions& options,
    std::stop_token stop_token,
    const RestoreProgressCallback& progress_cb) const {
    const auto start_tp = std::chrono::steady_clock::now();

    if (options.destination_dir.empty()) {
        return fail(ErrorCode::InvalidArgument, "Restore destination directory cannot be empty");
    }

    db::SnapshotRepository snap_repo(conn);
    db::JournalRepository journal_repo(conn);

    const std::string target = normalize_target_prefix(options.target_relative_path);
    bool single_file = false;
    auto selected = select_restore_entries(snap_repo, options.snapshot_id, target, single_file);
    if (!selected.has_value()) return std::unexpected(selected.error());

    if (options.conflict_policy == ConflictPolicy::Abort) {
        auto conflicts = inspect_conflicts(conn, options);
        if (!conflicts.has_value()) return std::unexpected(conflicts.error());
        if (!conflicts->empty()) {
            return fail(
                ErrorCode::AlreadyExists,
                "Destination already contains " + std::to_string(conflicts->size()) +
                    " conflicting file(s); confirm overwrite, skip, or rename",
                platform::path_to_utf8((*conflicts)[0].destination_path));
        }
    }

    auto jid = journal_repo.begin_operation("RESTORE", options.snapshot_id, "{}");
    if (!jid.has_value()) return std::unexpected(jid.error());

    std::error_code ec;
    std::filesystem::create_directories(options.destination_dir, ec);
    if (ec) {
        (void)journal_repo.finish_operation(*jid, db::JournalStatus::RolledBack, options.snapshot_id);
        return fail(ErrorCode::IoError, ec.message(), platform::path_to_utf8(options.destination_dir));
    }

    RestoreReport report;
    report.snapshot_id = options.snapshot_id;

    std::uint64_t total_files = 0;
    for (const auto& e : *selected) {
        if (e.entry_type == 1U) ++total_files;
    }

    // Create directories first
    for (const auto& entry : *selected) {
        if (stop_token.stop_requested()) {
            (void)journal_repo.finish_operation(*jid, db::JournalStatus::RolledBack, options.snapshot_id);
            return fail(ErrorCode::Cancelled, "Restore cancelled");
        }
        if (entry.entry_type == 2U) {
            const auto dest = compute_dest_path(
                options.destination_dir, entry.relative_path, target, options.strip_target_prefix, single_file);
            std::filesystem::create_directories(dest, ec);
            if (ec) {
                (void)journal_repo.finish_operation(*jid, db::JournalStatus::RolledBack, options.snapshot_id);
                return fail(ErrorCode::IoError, ec.message(), platform::path_to_utf8(dest));
            }
            ++report.dirs_created;
        }
    }

    // Restore files and symlinks
    std::uint64_t done_files = 0;
    for (const auto& entry : *selected) {
        if (stop_token.stop_requested()) {
            (void)journal_repo.finish_operation(*jid, db::JournalStatus::RolledBack, options.snapshot_id);
            return fail(ErrorCode::Cancelled, "Restore cancelled");
        }
        if (entry.entry_type == 2U) {
            continue;
        }

        auto dest = compute_dest_path(
            options.destination_dir, entry.relative_path, target, options.strip_target_prefix, single_file);
        if (dest.has_parent_path()) {
            std::filesystem::create_directories(dest.parent_path(), ec);
            if (ec) {
                (void)journal_repo.finish_operation(*jid, db::JournalStatus::RolledBack, options.snapshot_id);
                return fail(ErrorCode::IoError, ec.message(), platform::path_to_utf8(dest.parent_path()));
            }
        }

        const bool exists = std::filesystem::exists(std::filesystem::symlink_status(dest, ec));
        if (exists) {
            if (options.conflict_policy == ConflictPolicy::Skip) {
                ++report.skipped_conflicts;
                continue;
            }
            if (options.conflict_policy == ConflictPolicy::Rename) {
                dest = make_renamed_path(dest, options.snapshot_id);
                ++report.renamed_conflicts;
            }
        }

        if (entry.entry_type == 3U) {
            if (exists && options.conflict_policy == ConflictPolicy::Overwrite) {
                std::filesystem::remove(dest, ec);
            }
            std::filesystem::create_symlink(platform::utf8_to_path(entry.symlink_target), dest, ec);
            if (ec) {
                report.warnings.push_back(
                    "Failed to create symlink " + entry.relative_path + ": " + ec.message());
            } else {
                ++report.symlinks_restored;
            }
            continue;
        }

        auto chunks_res = snap_repo.list_file_chunks(entry.id);
        if (!chunks_res.has_value()) {
            (void)journal_repo.finish_operation(*jid, db::JournalStatus::RolledBack, options.snapshot_id);
            return std::unexpected(chunks_res.error());
        }

        const std::filesystem::path tmp_file =
            dest.parent_path() /
            (".chronovault_restore_" + std::to_string(g_restore_tmp_seq.fetch_add(1)) + ".tmp");

        {
            std::ofstream ofs(tmp_file, std::ios::binary | std::ios::trunc);
            if (!ofs.is_open()) {
                (void)journal_repo.finish_operation(*jid, db::JournalStatus::RolledBack, options.snapshot_id);
                return fail(ErrorCode::IoError, "Cannot open restore temp file", platform::path_to_utf8(tmp_file));
            }

            for (const auto& fc : *chunks_res) {
                if (stop_token.stop_requested()) {
                    ofs.close();
                    std::filesystem::remove(tmp_file, ec);
                    (void)journal_repo.finish_operation(*jid, db::JournalStatus::RolledBack, options.snapshot_id);
                    return fail(ErrorCode::Cancelled, "Restore cancelled");
                }
                auto data = chunk_store.get_chunk(fc.chunk_hash, true);
                if (!data.has_value()) {
                    ofs.close();
                    std::filesystem::remove(tmp_file, ec);
                    (void)journal_repo.finish_operation(*jid, db::JournalStatus::RolledBack, options.snapshot_id);
                    return std::unexpected(data.error());
                }
                if (!data->empty()) {
                    ofs.write(reinterpret_cast<const char*>(data->data()), static_cast<std::streamsize>(data->size()));
                    if (!ofs.good()) {
                        ofs.close();
                        std::filesystem::remove(tmp_file, ec);
                        (void)journal_repo.finish_operation(*jid, db::JournalStatus::RolledBack, options.snapshot_id);
                        return fail(ErrorCode::DiskFull, "Failed writing restored file bytes", platform::path_to_utf8(tmp_file));
                    }
                }
            }
            ofs.flush();
            if (!ofs.good()) {
                ofs.close();
                std::filesystem::remove(tmp_file, ec);
                (void)journal_repo.finish_operation(*jid, db::JournalStatus::RolledBack, options.snapshot_id);
                return fail(ErrorCode::IoError, "Failed flushing restored file", platform::path_to_utf8(tmp_file));
            }
        }

        if (exists && options.conflict_policy == ConflictPolicy::Overwrite) {
            std::filesystem::remove(dest, ec);
        }
        std::filesystem::rename(tmp_file, dest, ec);
        if (ec) {
            std::filesystem::remove(tmp_file, ec);
            (void)journal_repo.finish_operation(*jid, db::JournalStatus::RolledBack, options.snapshot_id);
            return fail(ErrorCode::IoError, "Failed finalizing restored file: " + ec.message(), platform::path_to_utf8(dest));
        }

        if (entry.mtime_ns != 0) {
            std::filesystem::last_write_time(dest, platform::utc_ns_to_file_time(entry.mtime_ns), ec);
            ec.clear();
        }
        if (entry.permissions != 0) {
            std::filesystem::permissions(
                dest,
                static_cast<std::filesystem::perms>(entry.permissions),
                std::filesystem::perm_options::replace,
                ec);
            ec.clear();
        }

        ++report.files_restored;
        report.bytes_restored += entry.size_bytes;
        ++done_files;

        if (options.verify_after_restore) {
            auto vr = verify_restored_file_on_disk(dest, entry, *chunks_res);
            if (!vr.has_value()) {
                ++report.verification_failures;
                (void)journal_repo.finish_operation(*jid, db::JournalStatus::RolledBack, options.snapshot_id);
                return std::unexpected(vr.error());
            }
            ++report.verified_files;
        }

        if (progress_cb && (done_files % 20U == 0U || done_files == total_files)) {
            progress_cb(done_files, total_files, entry.relative_path);
        }
    }

    (void)journal_repo.finish_operation(*jid, db::JournalStatus::Committed, options.snapshot_id);

    const auto end_tp = std::chrono::steady_clock::now();
    report.duration_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(end_tp - start_tp).count();
    logger_->info("RestoreEngine", "Restore completed",
                  {{"snapshot_id", std::to_string(options.snapshot_id)},
                   {"files_restored", std::to_string(report.files_restored)},
                   {"bytes_restored", std::to_string(report.bytes_restored)}});
    return report;
}

}  // namespace chronovault
