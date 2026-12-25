#include "chronovault/recovery/RecoveryEngine.hpp"

#include "chronovault/db/Transaction.hpp"
#include "chronovault/deduplication/DedupCoordinator.hpp"
#include "chronovault/platform/Platform.hpp"

#include <unordered_set>

namespace chronovault {
namespace {

std::uint64_t count_temp_files(const std::filesystem::path& temp_dir) {
    std::uint64_t count = 0;
    std::error_code ec;
    if (!std::filesystem::exists(temp_dir, ec)) {
        return 0;
    }
    for (std::filesystem::directory_iterator it(temp_dir, ec), end;
         it != end && !ec;
         it.increment(ec)) {
        if (it->is_regular_file(ec)) {
            ++count;
        }
    }
    return count;
}

}  // namespace

RecoveryEngine::RecoveryEngine(std::shared_ptr<Logger> logger)
    : logger_(logger ? std::move(logger) : make_null_logger()) {}

Result<RecoveryDiagnosis> RecoveryEngine::inspect(
    db::SqliteConnection& conn,
    const ChunkStore& chunk_store) const {
    RecoveryDiagnosis diag;

    db::JournalRepository journal_repo(conn);
    auto in_prog = journal_repo.list_in_progress();
    if (!in_prog.has_value()) return std::unexpected(in_prog.error());
    diag.in_progress_operations = std::move(*in_prog);

    db::SnapshotRepository snap_repo(conn);
    auto staging = snap_repo.list_by_status(db::SnapshotStatus::Staging);
    if (!staging.has_value()) return std::unexpected(staging.error());
    diag.staging_snapshots = std::move(*staging);

    diag.stale_temp_files = count_temp_files(chunk_store.temp_dir());

    {
        auto stmt = conn.prepare(
            "SELECT COUNT(*) FROM chunks c WHERE c.ref_count != ("
            "  SELECT COUNT(*) FROM file_chunks fc "
            "  JOIN snapshot_entries se ON se.id = fc.entry_id "
            "  JOIN snapshots s ON s.id = se.snapshot_id "
            "  WHERE fc.chunk_hash = c.hash AND s.status = 'COMMITTED'"
            ");");
        if (!stmt.has_value()) return std::unexpected(stmt.error());
        auto row = stmt->step();
        if (!row.has_value()) return std::unexpected(row.error());
        diag.ref_count_mismatches = static_cast<std::uint64_t>(*row ? stmt->column_int64(0) : 0);
    }

    db::ChunkRepository chunk_repo(conn);
    auto db_hashes = chunk_repo.list_all_hashes();
    if (!db_hashes.has_value()) return std::unexpected(db_hashes.error());
    auto disk_hashes = chunk_store.list_physical_chunks();
    if (!disk_hashes.has_value()) return std::unexpected(disk_hashes.error());

    std::unordered_set<Digest, DigestHash> db_set(db_hashes->begin(), db_hashes->end());
    std::unordered_set<Digest, DigestHash> disk_set(disk_hashes->begin(), disk_hashes->end());

    for (const auto& dh : *disk_hashes) {
        if (!db_set.contains(dh)) {
            diag.orphan_disk_chunks.push_back(dh);
        }
    }
    for (const auto& bh : *db_hashes) {
        if (!disk_set.contains(bh)) {
            diag.missing_referenced_chunks.push_back(bh);
        }
    }

    return diag;
}

Result<RecoveryReport> RecoveryEngine::recover(
    db::SqliteConnection& conn,
    ChunkStore& chunk_store,
    bool remove_orphan_chunks) const {
    RecoveryReport report;

    auto purged = chunk_store.purge_temp_files();
    if (!purged.has_value()) return std::unexpected(purged.error());
    report.temp_files_purged = *purged;
    if (*purged > 0) {
        report.actions.push_back("Purged " + std::to_string(*purged) + " stale temporary file(s)");
    }

    {
        auto tx = db::Transaction::begin(conn, db::TransactionMode::Immediate);
        if (!tx.has_value()) return std::unexpected(tx.error());

        db::SnapshotRepository snap_repo(conn);
        db::JournalRepository journal_repo(conn);
        db::ChunkRepository chunk_repo(conn);

        auto staging = snap_repo.list_by_status(db::SnapshotStatus::Staging);
        if (!staging.has_value()) return std::unexpected(staging.error());
        for (const auto& s : *staging) {
            if (auto r = snap_repo.mark_rolled_back(s.id); !r.has_value()) {
                return std::unexpected(r.error());
            }
            ++report.staging_snapshots_rolled_back;
            report.actions.push_back(
                "Rolled back incomplete staging snapshot #" + std::to_string(s.id));
        }

        auto in_prog = journal_repo.list_in_progress();
        if (!in_prog.has_value()) return std::unexpected(in_prog.error());
        for (const auto& j : *in_prog) {
            if (auto r = journal_repo.finish_operation(j.id, db::JournalStatus::RolledBack);
                !r.has_value()) {
                return std::unexpected(r.error());
            }
            ++report.interrupted_operations_rolled_back;
            report.actions.push_back(
                "Marked interrupted journal operation #" + std::to_string(j.id) +
                " (" + j.op_type + ") as ROLLED_BACK");
        }

        auto repaired = chunk_repo.recompute_ref_counts();
        if (!repaired.has_value()) return std::unexpected(repaired.error());
        report.ref_count_mismatches_repaired = *repaired;
        if (*repaired > 0) {
            report.actions.push_back(
                "Repaired " + std::to_string(*repaired) + " chunk reference count mismatch(es)");
        }

        if (auto r = tx->commit(); !r.has_value()) {
            return std::unexpected(r.error());
        }
    }

    db::ChunkRepository chunk_repo(conn);
    auto db_hashes = chunk_repo.list_all_hashes();
    if (!db_hashes.has_value()) return std::unexpected(db_hashes.error());
    auto disk_hashes = chunk_store.list_physical_chunks();
    if (!disk_hashes.has_value()) return std::unexpected(disk_hashes.error());

    std::unordered_set<Digest, DigestHash> db_set(db_hashes->begin(), db_hashes->end());
    std::unordered_set<Digest, DigestHash> disk_set(disk_hashes->begin(), disk_hashes->end());

    if (remove_orphan_chunks) {
        for (const auto& dh : *disk_hashes) {
            if (!db_set.contains(dh)) {
                std::error_code ec;
                const auto p = chunk_store.chunk_path(dh);
                const auto sz = std::filesystem::file_size(p, ec);
                if (chunk_store.remove_chunk(dh).has_value()) {
                    ++report.orphan_disk_chunks_removed;
                    if (!ec) report.bytes_reclaimed += sz;
                }
            }
        }
        if (report.orphan_disk_chunks_removed > 0) {
            report.actions.push_back(
                "Removed " + std::to_string(report.orphan_disk_chunks_removed) +
                " unreferenced orphan chunk file(s)");
        }
    }

    for (const auto& bh : *db_hashes) {
        if (!disk_set.contains(bh)) {
            report.missing_referenced_chunks.push_back(bh);
        }
    }
    if (!report.missing_referenced_chunks.empty()) {
        report.actions.push_back(
            "WARNING: Detected " + std::to_string(report.missing_referenced_chunks.size()) +
            " missing referenced chunk(s) on disk");
    }

    logger_->info("RecoveryEngine", "Recovery check complete",
                  {{"staging_rolled_back", std::to_string(report.staging_snapshots_rolled_back)},
                   {"journal_rolled_back", std::to_string(report.interrupted_operations_rolled_back)},
                   {"orphans_removed", std::to_string(report.orphan_disk_chunks_removed)}});
    return report;
}

}  // namespace chronovault
