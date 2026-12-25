#include "chronovault/snapshots/SnapshotEngine.hpp"

#include "chronovault/concurrency/BackupPipeline.hpp"
#include "chronovault/db/Transaction.hpp"
#include "chronovault/filesystem/FileScanner.hpp"
#include "chronovault/hashing/Blake3Hasher.hpp"
#include "chronovault/merkle/MerkleTree.hpp"
#include "chronovault/platform/Platform.hpp"

#include <chrono>
#include <unordered_map>
#include <unordered_set>

namespace chronovault {
namespace {

struct PreparedFileChunks {
    std::vector<db::FileChunkRecord> chunks;
    Digest file_merkle{};
};

struct PriorSnapshotCache {
    std::unordered_map<std::string, PriorFileState> prior_states;
    std::unordered_map<std::string, db::SnapshotEntryRecord> prior_entries;
};

Result<PriorSnapshotCache> load_prior_cache(
    db::SnapshotRepository& snap_repo,
    SnapshotId parent_id) {
    auto entries_res = snap_repo.list_entries(parent_id);
    if (!entries_res.has_value()) {
        return std::unexpected(entries_res.error());
    }

    PriorSnapshotCache cache;
    cache.prior_states.reserve(entries_res->size());
    cache.prior_entries.reserve(entries_res->size());

    for (auto& e : *entries_res) {
        EntryType et = EntryType::RegularFile;
        if (e.entry_type == 2U) et = EntryType::Directory;
        else if (e.entry_type == 3U) et = EntryType::Symlink;

        cache.prior_states.emplace(
            e.relative_path,
            PriorFileState{e.size_bytes, e.mtime_ns, e.permissions, et});
        cache.prior_entries.emplace(e.relative_path, std::move(e));
    }
    return cache;
}

}  // namespace

SnapshotEngine::SnapshotEngine(std::shared_ptr<Logger> logger)
    : logger_(logger ? std::move(logger) : make_null_logger()) {}

Result<SnapshotSummary> SnapshotEngine::create_snapshot(
    db::SqliteConnection& conn,
    ChunkStore& chunk_store,
    DedupCoordinator& dedup,
    const IChunker& chunker,
    const SnapshotCreateOptions& options,
    std::stop_token stop_token,
    const SnapshotProgressCallback& progress_cb) const {
    const auto start_tp = std::chrono::steady_clock::now();

    db::SourceRepository src_repo(conn);
    db::ChunkRepository chunk_repo(conn);
    db::SnapshotRepository snap_repo(conn);
    db::JournalRepository journal_repo(conn);

    auto src_opt = src_repo.find_by_id(options.source_id);
    if (!src_opt.has_value()) return std::unexpected(src_opt.error());
    if (!src_opt->has_value()) {
        return fail(ErrorCode::NotFound, "Source not found", std::to_string(options.source_id));
    }
    const auto source = **src_opt;

    auto existing_hashes = chunk_repo.list_all_hashes();
    if (!existing_hashes.has_value()) return std::unexpected(existing_hashes.error());
    dedup.seed(*existing_hashes);
    dedup.reset_session_stats();

    auto parent_opt = snap_repo.find_latest_committed(source.id);
    if (!parent_opt.has_value()) return std::unexpected(parent_opt.error());
    const std::optional<SnapshotId> parent_id =
        parent_opt->has_value() ? std::optional<SnapshotId>((*parent_opt)->id) : std::nullopt;

    PriorSnapshotCache prior_cache;
    if (parent_id.has_value()) {
        auto loaded = load_prior_cache(snap_repo, *parent_id);
        if (!loaded.has_value()) return std::unexpected(loaded.error());
        prior_cache = std::move(*loaded);
    }

    const std::string snap_name =
        options.name.empty() ? ("snap-" + std::to_string(platform::now_utc_ns())) : options.name;

    auto journal_id_res = journal_repo.begin_operation("SNAPSHOT_CREATE", std::nullopt, "{}");
    if (!journal_id_res.has_value()) return std::unexpected(journal_id_res.error());
    const std::int64_t journal_id = *journal_id_res;

    auto staging_res = snap_repo.create_staging(snap_name, source.id, parent_id, source.root_path);
    if (!staging_res.has_value()) {
        (void)journal_repo.finish_operation(journal_id, db::JournalStatus::RolledBack);
        return std::unexpected(staging_res.error());
    }
    const SnapshotId staging_id = staging_res->id;
    (void)journal_repo.finish_operation(journal_id, db::JournalStatus::InProgress, staging_id);

    std::vector<Digest> newly_claimed_chunks;
    auto abort_and_rollback = [&](Error err) -> Result<SnapshotSummary> {
        for (const auto& d : newly_claimed_chunks) {
            dedup.release_uncommitted_claim(d);
        }
        (void)snap_repo.mark_rolled_back(staging_id);
        (void)journal_repo.finish_operation(journal_id, db::JournalStatus::RolledBack, staging_id);
        return std::unexpected(std::move(err));
    };

    if (progress_cb) {
        progress_cb(SnapshotProgress{"Scanning", source.root_path, 0, 0, 0});
    }

    ScanOptions scan_opts;
    scan_opts.exclusions = ExclusionRules(source.exclusions);
    scan_opts.exclusions.set_ignore_hidden(source.ignore_hidden);
    scan_opts.follow_symlinks = source.follow_symlinks;
    scan_opts.prior_state = std::move(prior_cache.prior_states);

    FileScanner scanner(logger_);
    auto scan_res = scanner.scan(platform::utf8_to_path(source.root_path), scan_opts, stop_token);
    if (!scan_res.has_value()) {
        return abort_and_rollback(scan_res.error());
    }

    std::vector<db::SnapshotEntryRecord> entry_records(scan_res->entries.size());
    std::vector<PreparedFileChunks> per_entry_chunks(scan_res->entries.size());
    std::vector<std::size_t> files_to_ingest;

    std::uint64_t total_files = 0;
    std::uint64_t total_dirs = 0;
    std::uint64_t total_symlinks = 0;
    std::uint64_t logical_bytes = 0;
    std::uint64_t reused_unchanged = 0;

    for (std::size_t idx = 0; idx < scan_res->entries.size(); ++idx) {
        if (stop_token.stop_requested()) {
            return abort_and_rollback(Error{ErrorCode::Cancelled, "Snapshot creation cancelled", {}});
        }

        const auto& entry = scan_res->entries[idx];
        auto& rec = entry_records[idx];
        rec.snapshot_id = staging_id;
        rec.relative_path = entry.relative_path;
        rec.entry_type = static_cast<std::uint8_t>(entry.type);
        rec.size_bytes = entry.size_bytes;
        rec.mtime_ns = entry.mtime_ns;
        rec.permissions = entry.permissions;
        rec.file_id = entry.file_id;
        rec.symlink_target = entry.symlink_target;

        if (entry.type == EntryType::Directory) {
            ++total_dirs;
        } else if (entry.type == EntryType::Symlink) {
            ++total_symlinks;
        } else {
            ++total_files;
            bool reused_parent = false;
            if (!options.verify_unchanged_contents &&
                entry.change_kind == ChangeKind::Unchanged) {
                const auto pit = prior_cache.prior_entries.find(entry.relative_path);
                if (pit != prior_cache.prior_entries.end() && pit->second.file_merkle.has_value()) {
                    auto pchunks = snap_repo.list_file_chunks(pit->second.id);
                    if (pchunks.has_value()) {
                        bool all_present = true;
                        for (const auto& fc : *pchunks) {
                            if (!dedup.contains(fc.chunk_hash) || !chunk_store.exists(fc.chunk_hash)) {
                                all_present = false;
                                break;
                            }
                        }
                        if (all_present) {
                            for (const auto& fc : *pchunks) {
                                dedup.record_duplicate(fc.chunk_size);
                            }
                            per_entry_chunks[idx].chunks = std::move(*pchunks);
                            per_entry_chunks[idx].file_merkle = *pit->second.file_merkle;
                            rec.file_merkle = per_entry_chunks[idx].file_merkle;
                            logical_bytes += rec.size_bytes;
                            reused_parent = true;
                            ++reused_unchanged;
                        }
                    }
                }
            }
            if (!reused_parent) {
                files_to_ingest.push_back(idx);
            }
        }
    }

    BackupPipeline pipeline(logger_);
    auto pipe_res = pipeline.process_files(
        scan_res->entries,
        files_to_ingest,
        chunker,
        chunk_store,
        dedup,
        options.worker_count,
        stop_token,
        progress_cb);
    if (!pipe_res.has_value()) {
        return abort_and_rollback(pipe_res.error());
    }

    newly_claimed_chunks = std::move(pipe_res->newly_claimed_digests);
    for (auto& fo : pipe_res->file_outputs) {
        auto& rec = entry_records[fo.entry_index];
        rec.size_bytes = fo.actual_size;
        rec.file_merkle = fo.file_merkle;
        logical_bytes += fo.actual_size;
        per_entry_chunks[fo.entry_index].chunks = std::move(fo.file_chunks);
        per_entry_chunks[fo.entry_index].file_merkle = fo.file_merkle;
    }

    std::vector<MerkleTreeEntry> merkle_entries;
    merkle_entries.reserve(entry_records.size());
    for (const auto& rec : entry_records) {
        merkle_entries.push_back(MerkleTreeEntry{
            rec.relative_path,
            rec.entry_type,
            rec.size_bytes,
            rec.permissions,
            rec.symlink_target,
            rec.file_merkle.value_or(Digest{}),
        });
    }
    const Digest snapshot_merkle = MerkleTree::compute_snapshot_merkle(merkle_entries);

    {
        if (progress_cb) {
            progress_cb(SnapshotProgress{"Committing", "SQLite WAL transaction", total_files, total_files, logical_bytes});
        }
        auto tx = db::Transaction::begin(conn, db::TransactionMode::Immediate);
        if (!tx.has_value()) {
            return abort_and_rollback(tx.error());
        }

        for (const auto& c : pipe_res->new_chunks) {
            if (auto r = chunk_repo.insert_if_absent(c); !r.has_value()) {
                return abort_and_rollback(r.error());
            }
        }

        for (std::size_t i = 0; i < entry_records.size(); ++i) {
            auto entry_id = snap_repo.insert_entry(entry_records[i]);
            if (!entry_id.has_value()) {
                return abort_and_rollback(entry_id.error());
            }
            if (!per_entry_chunks[i].chunks.empty()) {
                for (auto& fc : per_entry_chunks[i].chunks) {
                    fc.entry_id = *entry_id;
                }
                if (auto r = snap_repo.insert_file_chunks(per_entry_chunks[i].chunks); !r.has_value()) {
                    return abort_and_rollback(r.error());
                }
            }
        }

        if (auto r = snap_repo.commit_snapshot(
                staging_id,
                snapshot_merkle,
                total_files,
                total_dirs,
                total_symlinks,
                logical_bytes,
                pipe_res->unique_bytes_written);
            !r.has_value()) {
            return abort_and_rollback(r.error());
        }

        (void)src_repo.update_last_scan(source.id, platform::now_utc_ns());

        if (auto r = journal_repo.finish_operation(journal_id, db::JournalStatus::Committed, staging_id);
            !r.has_value()) {
            return abort_and_rollback(r.error());
        }

        if (auto r = tx->commit(); !r.has_value()) {
            return abort_and_rollback(r.error());
        }
    }

    auto committed = snap_repo.find_by_id(staging_id);
    if (!committed.has_value() || !committed->has_value()) {
        return fail(ErrorCode::DatabaseError, "Committed snapshot could not be reloaded");
    }

    const auto end_tp = std::chrono::steady_clock::now();
    SnapshotSummary summary;
    summary.snapshot = **committed;
    summary.dedup_stats = dedup.stats();
    summary.reused_unchanged_files = reused_unchanged;
    summary.processed_files = pipe_res->files_processed + reused_unchanged;
    summary.scan_warnings = scan_res->stats.warnings_count;
    summary.duration_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(end_tp - start_tp).count();

    logger_->info("SnapshotEngine", "Snapshot committed",
                  {{"snapshot_id", std::to_string(staging_id)},
                   {"files", std::to_string(total_files)},
                   {"logical_bytes", std::to_string(logical_bytes)},
                   {"unique_bytes", std::to_string(pipe_res->unique_bytes_written)}});
    return summary;
}

Result<SnapshotDiff> SnapshotEngine::compare_snapshots(
    db::SqliteConnection& conn,
    SnapshotId snapshot_a,
    SnapshotId snapshot_b) const {
    db::SnapshotRepository snap_repo(conn);
    auto a_opt = snap_repo.find_by_id(snapshot_a);
    if (!a_opt.has_value()) return std::unexpected(a_opt.error());
    if (!a_opt->has_value()) return fail(ErrorCode::NotFound, "Snapshot A not found");

    auto b_opt = snap_repo.find_by_id(snapshot_b);
    if (!b_opt.has_value()) return std::unexpected(b_opt.error());
    if (!b_opt->has_value()) return fail(ErrorCode::NotFound, "Snapshot B not found");

    auto a_entries = snap_repo.list_entries(snapshot_a);
    if (!a_entries.has_value()) return std::unexpected(a_entries.error());
    auto b_entries = snap_repo.list_entries(snapshot_b);
    if (!b_entries.has_value()) return std::unexpected(b_entries.error());

    std::unordered_map<std::string, const db::SnapshotEntryRecord*> map_a;
    map_a.reserve(a_entries->size());
    for (const auto& e : *a_entries) {
        map_a.emplace(e.relative_path, &e);
    }

    SnapshotDiff diff;
    diff.snapshot_a = snapshot_a;
    diff.snapshot_b = snapshot_b;

    std::unordered_set<std::string> seen_b;
    seen_b.reserve(b_entries->size());

    for (const auto& eb : *b_entries) {
        seen_b.insert(eb.relative_path);
        const auto it = map_a.find(eb.relative_path);
        if (it == map_a.end()) {
            diff.added.push_back(DiffEntry{eb.relative_path, eb.entry_type, 0, eb.size_bytes});
        } else {
            const auto* ea = it->second;
            const bool changed = (ea->entry_type != eb.entry_type) ||
                                 (ea->size_bytes != eb.size_bytes) ||
                                 (ea->file_merkle != eb.file_merkle) ||
                                 (ea->symlink_target != eb.symlink_target);
            if (changed) {
                diff.modified.push_back(DiffEntry{
                    eb.relative_path, eb.entry_type, ea->size_bytes, eb.size_bytes});
            } else {
                ++diff.unchanged_count;
            }
        }
    }

    for (const auto& ea : *a_entries) {
        if (!seen_b.contains(ea.relative_path)) {
            diff.removed.push_back(DiffEntry{ea.relative_path, ea.entry_type, ea.size_bytes, 0});
        }
    }

    return diff;
}

VoidResult SnapshotEngine::delete_snapshot(
    db::SqliteConnection& conn,
    SnapshotId snapshot_id) const {
    db::SnapshotRepository snap_repo(conn);
    db::JournalRepository journal_repo(conn);

    auto snap_opt = snap_repo.find_by_id(snapshot_id);
    if (!snap_opt.has_value()) return std::unexpected(snap_opt.error());
    if (!snap_opt->has_value()) {
        return fail(ErrorCode::NotFound, "Snapshot not found", std::to_string(snapshot_id));
    }

    auto jid = journal_repo.begin_operation("SNAPSHOT_DELETE", snapshot_id, "{}");
    if (!jid.has_value()) return std::unexpected(jid.error());

    auto tx = db::Transaction::begin(conn, db::TransactionMode::Immediate);
    if (!tx.has_value()) {
        (void)journal_repo.finish_operation(*jid, db::JournalStatus::RolledBack, snapshot_id);
        return std::unexpected(tx.error());
    }

    if (auto r = snap_repo.delete_committed_snapshot(snapshot_id); !r.has_value()) {
        (void)journal_repo.finish_operation(*jid, db::JournalStatus::RolledBack, snapshot_id);
        return r;
    }

    if (auto r = journal_repo.finish_operation(*jid, db::JournalStatus::Committed, snapshot_id);
        !r.has_value()) {
        return r;
    }
    return tx->commit();
}

Result<GcReport> SnapshotEngine::collect_garbage(
    db::SqliteConnection& conn,
    ChunkStore& chunk_store,
    std::stop_token stop_token) const {
    const auto start_tp = std::chrono::steady_clock::now();

    db::ChunkRepository chunk_repo(conn);
    db::JournalRepository journal_repo(conn);

    auto jid = journal_repo.begin_operation("GC_RUN", std::nullopt, "{}");
    if (!jid.has_value()) return std::unexpected(jid.error());

    GcReport report;
    std::vector<Digest> to_delete_files;

    {
        auto tx = db::Transaction::begin(conn, db::TransactionMode::Immediate);
        if (!tx.has_value()) {
            (void)journal_repo.finish_operation(*jid, db::JournalStatus::RolledBack);
            return std::unexpected(tx.error());
        }

        auto unref = chunk_repo.list_unreferenced_hashes();
        if (!unref.has_value()) {
            (void)journal_repo.finish_operation(*jid, db::JournalStatus::RolledBack);
            return std::unexpected(unref.error());
        }

        to_delete_files = *unref;
        for (const auto& h : *unref) {
            if (auto r = chunk_repo.delete_chunk(h); !r.has_value()) {
                (void)journal_repo.finish_operation(*jid, db::JournalStatus::RolledBack);
                return std::unexpected(r.error());
            }
            ++report.unreferenced_db_chunks_removed;
        }

        if (auto r = tx->commit(); !r.has_value()) {
            (void)journal_repo.finish_operation(*jid, db::JournalStatus::RolledBack);
            return std::unexpected(r.error());
        }
    }

    for (const auto& h : to_delete_files) {
        if (stop_token.stop_requested()) {
            break;
        }
        std::error_code ec;
        const auto p = chunk_store.chunk_path(h);
        const auto sz = std::filesystem::file_size(p, ec);
        if (chunk_store.remove_chunk(h).has_value() && !ec) {
            report.bytes_reclaimed += sz;
        }
    }

    auto all_db_hashes = chunk_repo.list_all_hashes();
    auto physical_hashes = chunk_store.list_physical_chunks();
    if (all_db_hashes.has_value() && physical_hashes.has_value()) {
        std::unordered_set<Digest, DigestHash> db_set(all_db_hashes->begin(), all_db_hashes->end());
        for (const auto& ph : *physical_hashes) {
            if (stop_token.stop_requested()) break;
            if (!db_set.contains(ph)) {
                std::error_code ec;
                const auto p = chunk_store.chunk_path(ph);
                const auto sz = std::filesystem::file_size(p, ec);
                if (chunk_store.remove_chunk(ph).has_value()) {
                    ++report.orphan_disk_chunks_removed;
                    if (!ec) report.bytes_reclaimed += sz;
                }
            }
        }
    }

    (void)journal_repo.finish_operation(*jid, db::JournalStatus::Committed);

    const auto end_tp = std::chrono::steady_clock::now();
    report.duration_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(end_tp - start_tp).count();
    return report;
}

}  // namespace chronovault
