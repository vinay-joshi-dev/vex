#include "chronovault/merkle/IntegrityVerifier.hpp"

#include "chronovault/deduplication/DedupCoordinator.hpp"
#include "chronovault/merkle/MerkleTree.hpp"

#include <chrono>
#include <unordered_set>

namespace chronovault {
namespace {

Result<VerificationReport> verify_single_snapshot_impl(
    db::SqliteConnection& conn,
    const ChunkStore& chunk_store,
    SnapshotId snapshot_id,
    bool verify_chunk_payloads,
    std::unordered_set<Digest, DigestHash>& verified_chunks_cache,
    std::stop_token stop_token,
    const VerifyProgressCallback& progress_cb) {
    const auto start_tp = std::chrono::steady_clock::now();

    db::SnapshotRepository snap_repo(conn);
    auto snap_opt = snap_repo.find_by_id(snapshot_id);
    if (!snap_opt.has_value()) {
        return std::unexpected(snap_opt.error());
    }
    if (!snap_opt->has_value()) {
        return fail(ErrorCode::NotFound, "Snapshot not found", std::to_string(snapshot_id));
    }

    const auto& snap = **snap_opt;
    if (snap.status != db::SnapshotStatus::Committed) {
        return fail(
            ErrorCode::InvalidSnapshot,
            "Cannot verify non-committed snapshot",
            std::to_string(snapshot_id));
    }

    auto entries_res = snap_repo.list_entries(snapshot_id);
    if (!entries_res.has_value()) {
        return std::unexpected(entries_res.error());
    }

    VerificationReport report;
    report.snapshot_id = snapshot_id;

    std::vector<MerkleTreeEntry> tree_entries;
    tree_entries.reserve(entries_res->size());

    for (const auto& entry : *entries_res) {
        if (stop_token.stop_requested()) {
            return fail(ErrorCode::Cancelled, "Integrity verification cancelled");
        }

        Digest effective_file_merkle{};
        if (entry.entry_type == 1U) {
            ++report.files_checked;
            auto chunks_res = snap_repo.list_file_chunks(entry.id);
            if (!chunks_res.has_value()) {
                return std::unexpected(chunks_res.error());
            }

            std::vector<MerkleChunkLeaf> leaves;
            leaves.reserve(chunks_res->size());
            std::uint64_t reconstructed_size = 0;

            for (const auto& fc : *chunks_res) {
                if (stop_token.stop_requested()) {
                    return fail(ErrorCode::Cancelled, "Integrity verification cancelled");
                }
                leaves.push_back(MerkleChunkLeaf{fc.chunk_seq, fc.chunk_hash, fc.chunk_size});
                reconstructed_size += fc.chunk_size;

                if (!verified_chunks_cache.contains(fc.chunk_hash)) {
                    ++report.chunks_checked;
                    if (!chunk_store.exists(fc.chunk_hash)) {
                        ++report.missing_chunks;
                        report.passed = false;
                        report.issues.push_back(IntegrityIssue{
                            snapshot_id,
                            entry.relative_path,
                            digest_to_hex(fc.chunk_hash),
                            ErrorCode::NotFound,
                            "Chunk file missing from CAS storage",
                        });
                    } else if (verify_chunk_payloads) {
                        const auto vr = chunk_store.verify_chunk(fc.chunk_hash);
                        if (!vr.has_value()) {
                            ++report.corrupted_chunks;
                            report.passed = false;
                            report.issues.push_back(IntegrityIssue{
                                snapshot_id,
                                entry.relative_path,
                                digest_to_hex(fc.chunk_hash),
                                vr.error().code,
                                vr.error().format(),
                            });
                        } else {
                            verified_chunks_cache.insert(fc.chunk_hash);
                        }
                    } else {
                        verified_chunks_cache.insert(fc.chunk_hash);
                    }
                }
            }

            effective_file_merkle = MerkleTree::compute_file_merkle(leaves);
            if (reconstructed_size != entry.size_bytes) {
                ++report.merkle_mismatches;
                report.passed = false;
                report.issues.push_back(IntegrityIssue{
                    snapshot_id,
                    entry.relative_path,
                    {},
                    ErrorCode::CorruptedData,
                    "Sum of file chunk sizes does not match entry size_bytes",
                });
            }
            if (!entry.file_merkle.has_value() || *entry.file_merkle != effective_file_merkle) {
                ++report.merkle_mismatches;
                report.passed = false;
                report.issues.push_back(IntegrityIssue{
                    snapshot_id,
                    entry.relative_path,
                    {},
                    ErrorCode::HashMismatch,
                    "File-level Merkle root mismatch",
                });
            }
        }

        tree_entries.push_back(MerkleTreeEntry{
            entry.relative_path,
            entry.entry_type,
            entry.size_bytes,
            entry.permissions,
            entry.symlink_target,
            entry.file_merkle.value_or(effective_file_merkle),
        });

        if (progress_cb && (report.files_checked % 50U == 0U)) {
            progress_cb(report.files_checked, entry.relative_path);
        }
    }

    const Digest recomputed_root = MerkleTree::compute_snapshot_merkle(tree_entries);
    if (!snap.merkle_root.has_value() || *snap.merkle_root != recomputed_root) {
        ++report.merkle_mismatches;
        report.passed = false;
        report.issues.push_back(IntegrityIssue{
            snapshot_id,
            "<snapshot-root>",
            {},
            ErrorCode::HashMismatch,
            "Snapshot root Merkle digest mismatch",
        });
    }

    const auto end_tp = std::chrono::steady_clock::now();
    report.duration_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(end_tp - start_tp).count();
    return report;
}

}  // namespace

IntegrityVerifier::IntegrityVerifier(std::shared_ptr<Logger> logger)
    : logger_(logger ? std::move(logger) : make_null_logger()) {}

Result<VerificationReport> IntegrityVerifier::verify_snapshot(
    db::SqliteConnection& conn,
    const ChunkStore& chunk_store,
    SnapshotId snapshot_id,
    bool verify_chunk_payloads,
    std::stop_token stop_token,
    const VerifyProgressCallback& progress_cb) const {
    std::unordered_set<Digest, DigestHash> cache;
    auto res = verify_single_snapshot_impl(
        conn, chunk_store, snapshot_id, verify_chunk_payloads, cache, stop_token, progress_cb);
    if (res.has_value() && !res->passed) {
        logger_->error(
            "IntegrityVerifier",
            "Snapshot integrity verification failed",
            {{"snapshot_id", std::to_string(snapshot_id)},
             {"issues", std::to_string(res->issues.size())}});
    }
    return res;
}

Result<VaultVerificationReport> IntegrityVerifier::verify_vault(
    db::SqliteConnection& conn,
    const ChunkStore& chunk_store,
    bool verify_chunk_payloads,
    std::stop_token stop_token,
    const VerifyProgressCallback& progress_cb) const {
    const auto start_tp = std::chrono::steady_clock::now();
    db::SnapshotRepository snap_repo(conn);
    auto snapshots = snap_repo.list_committed();
    if (!snapshots.has_value()) {
        return std::unexpected(snapshots.error());
    }

    VaultVerificationReport full;
    std::unordered_set<Digest, DigestHash> cache;

    for (const auto& snap : *snapshots) {
        if (stop_token.stop_requested()) {
            return fail(ErrorCode::Cancelled, "Vault verification cancelled");
        }
        auto single = verify_single_snapshot_impl(
            conn, chunk_store, snap.id, verify_chunk_payloads, cache, stop_token, progress_cb);
        if (!single.has_value()) {
            return std::unexpected(single.error());
        }
        ++full.snapshots_checked;
        full.total_files_checked += single->files_checked;
        full.total_issues += single->issues.size();
        if (!single->passed) {
            full.passed = false;
        }
        full.snapshot_reports.push_back(std::move(*single));
    }

    full.total_unique_chunks_checked = cache.size();
    const auto end_tp = std::chrono::steady_clock::now();
    full.duration_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(end_tp - start_tp).count();
    return full;
}

}  // namespace chronovault
