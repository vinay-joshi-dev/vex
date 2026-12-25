#pragma once

#include "chronovault/common/Error.hpp"
#include "chronovault/common/Logger.hpp"
#include "chronovault/common/Types.hpp"
#include "chronovault/db/Repositories.hpp"
#include "chronovault/db/SqliteConnection.hpp"
#include "chronovault/storage/ChunkStore.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace chronovault {

struct RecoveryDiagnosis {
    std::vector<db::JournalRecord> in_progress_operations;
    std::vector<db::SnapshotRecord> staging_snapshots;
    std::uint64_t stale_temp_files{0};
    std::uint64_t ref_count_mismatches{0};
    std::vector<Digest> orphan_disk_chunks;
    std::vector<Digest> missing_referenced_chunks;

    [[nodiscard]] bool needs_recovery() const noexcept {
        return !in_progress_operations.empty() ||
               !staging_snapshots.empty() ||
               stale_temp_files > 0 ||
               ref_count_mismatches > 0 ||
               !orphan_disk_chunks.empty();
    }
};

struct RecoveryReport {
    std::uint64_t interrupted_operations_rolled_back{0};
    std::uint64_t staging_snapshots_rolled_back{0};
    std::uint64_t temp_files_purged{0};
    std::uint64_t ref_count_mismatches_repaired{0};
    std::uint64_t orphan_disk_chunks_removed{0};
    std::uint64_t bytes_reclaimed{0};
    std::vector<Digest> missing_referenced_chunks;
    std::vector<std::string> actions;
};

class RecoveryEngine {
public:
    explicit RecoveryEngine(std::shared_ptr<Logger> logger = nullptr);

    [[nodiscard]] Result<RecoveryDiagnosis> inspect(
        db::SqliteConnection& conn,
        const ChunkStore& chunk_store) const;

    [[nodiscard]] Result<RecoveryReport> recover(
        db::SqliteConnection& conn,
        ChunkStore& chunk_store,
        bool remove_orphan_chunks = true) const;

private:
    std::shared_ptr<Logger> logger_;
};

}  // namespace chronovault
