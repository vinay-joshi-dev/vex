#pragma once

#include "chronovault/chunking/FastCdcChunker.hpp"
#include "chronovault/common/Error.hpp"
#include "chronovault/common/Logger.hpp"
#include "chronovault/common/Types.hpp"
#include "chronovault/db/Repositories.hpp"
#include "chronovault/db/SqliteConnection.hpp"
#include "chronovault/deduplication/DedupCoordinator.hpp"
#include "chronovault/storage/ChunkStore.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

namespace chronovault {

struct SnapshotCreateOptions {
    std::int64_t source_id{0};
    std::string name;
    bool verify_unchanged_contents{false};
    std::uint32_t worker_count{0};
};

struct SnapshotSummary {
    db::SnapshotRecord snapshot;
    DedupStats dedup_stats;
    std::uint64_t reused_unchanged_files{0};
    std::uint64_t processed_files{0};
    std::uint64_t scan_warnings{0};
    std::int64_t duration_ms{0};
};

struct DiffEntry {
    std::string relative_path;
    std::uint8_t entry_type{1};
    std::uint64_t old_size{0};
    std::uint64_t new_size{0};
};

struct SnapshotDiff {
    SnapshotId snapshot_a{0};
    SnapshotId snapshot_b{0};
    std::vector<DiffEntry> added;
    std::vector<DiffEntry> removed;
    std::vector<DiffEntry> modified;
    std::uint64_t unchanged_count{0};
};

struct GcReport {
    std::uint64_t unreferenced_db_chunks_removed{0};
    std::uint64_t orphan_disk_chunks_removed{0};
    std::uint64_t bytes_reclaimed{0};
    std::int64_t duration_ms{0};
};

struct SnapshotProgress {
    std::string stage;
    std::string current_path;
    std::uint64_t files_done{0};
    std::uint64_t files_total{0};
    std::uint64_t bytes_processed{0};
};

using SnapshotProgressCallback = std::function<void(const SnapshotProgress&)>;

class SnapshotEngine {
public:
    explicit SnapshotEngine(std::shared_ptr<Logger> logger = nullptr);

    [[nodiscard]] Result<SnapshotSummary> create_snapshot(
        db::SqliteConnection& conn,
        ChunkStore& chunk_store,
        DedupCoordinator& dedup,
        const IChunker& chunker,
        const SnapshotCreateOptions& options,
        std::stop_token stop_token = {},
        const SnapshotProgressCallback& progress_cb = {}) const;

    [[nodiscard]] Result<SnapshotDiff> compare_snapshots(
        db::SqliteConnection& conn,
        SnapshotId snapshot_a,
        SnapshotId snapshot_b) const;

    [[nodiscard]] VoidResult delete_snapshot(
        db::SqliteConnection& conn,
        SnapshotId snapshot_id) const;

    [[nodiscard]] Result<GcReport> collect_garbage(
        db::SqliteConnection& conn,
        ChunkStore& chunk_store,
        std::stop_token stop_token = {}) const;

private:
    std::shared_ptr<Logger> logger_;
};

}  // namespace chronovault
