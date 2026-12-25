#pragma once

#include "chronovault/chunking/FastCdcChunker.hpp"
#include "chronovault/common/Error.hpp"
#include "chronovault/common/Logger.hpp"
#include "chronovault/common/Types.hpp"
#include "chronovault/db/Repositories.hpp"
#include "chronovault/deduplication/DedupCoordinator.hpp"
#include "chronovault/filesystem/FileScanner.hpp"
#include "chronovault/snapshots/SnapshotEngine.hpp"
#include "chronovault/storage/ChunkStore.hpp"

#include <cstdint>
#include <memory>
#include <stop_token>
#include <vector>

namespace chronovault {

struct PipelineFileOutput {
    std::size_t entry_index{0};
    std::uint64_t actual_size{0};
    Digest file_merkle{};
    std::vector<db::FileChunkRecord> file_chunks;
};

struct PipelineResult {
    std::vector<PipelineFileOutput> file_outputs;
    std::vector<db::ChunkRecord> new_chunks;
    std::vector<Digest> newly_claimed_digests;
    std::uint64_t unique_bytes_written{0};
    std::uint64_t files_processed{0};
};

class BackupPipeline {
public:
    static constexpr std::size_t kDefaultQueueItems = 256;
    static constexpr std::size_t kDefaultQueueBytes = 32ULL * 1024ULL * 1024ULL;

    explicit BackupPipeline(std::shared_ptr<Logger> logger = nullptr);

    [[nodiscard]] Result<PipelineResult> process_files(
        const std::vector<ScannedEntry>& entries,
        const std::vector<std::size_t>& file_indices_to_process,
        const IChunker& chunker,
        ChunkStore& chunk_store,
        DedupCoordinator& dedup,
        std::uint32_t worker_count = 0,
        std::stop_token stop_token = {},
        const SnapshotProgressCallback& progress_cb = {}) const;

private:
    std::shared_ptr<Logger> logger_;
};

}  // namespace chronovault
