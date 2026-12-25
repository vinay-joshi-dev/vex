#include "chronovault/concurrency/BackupPipeline.hpp"

#include "chronovault/concurrency/BoundedQueue.hpp"
#include "chronovault/hashing/Blake3Hasher.hpp"
#include "chronovault/merkle/MerkleTree.hpp"
#include "chronovault/platform/Platform.hpp"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <optional>
#include <thread>

namespace chronovault {
namespace {

struct FileJob {
    std::size_t result_slot{0};
    std::size_t entry_index{0};
    std::filesystem::path file_path;
};

struct EncodedChunkJob {
    Digest digest{};
    std::uint64_t raw_size{0};
    std::uint8_t flags{0};
    std::vector<std::uint8_t> encoded_frame;
};

}  // namespace

BackupPipeline::BackupPipeline(std::shared_ptr<Logger> logger)
    : logger_(logger ? std::move(logger) : make_null_logger()) {}

Result<PipelineResult> BackupPipeline::process_files(
    const std::vector<ScannedEntry>& entries,
    const std::vector<std::size_t>& file_indices_to_process,
    const IChunker& chunker,
    ChunkStore& chunk_store,
    DedupCoordinator& dedup,
    std::uint32_t worker_count,
    std::stop_token external_stop,
    const SnapshotProgressCallback& progress_cb) const {
    PipelineResult result;
    result.file_outputs.resize(file_indices_to_process.size());
    if (file_indices_to_process.empty()) {
        return result;
    }

    const std::size_t hw = std::max<std::size_t>(1, std::thread::hardware_concurrency());
    const std::size_t num_workers = std::min<std::size_t>(
        file_indices_to_process.size(),
        worker_count == 0 ? hw : static_cast<std::size_t>(worker_count));

    std::stop_source internal_stop;
    std::stop_callback forward_cancel(external_stop, [&]() { internal_stop.request_stop(); });

    std::mutex error_mutex;
    std::optional<Error> first_error;
    auto record_error = [&](Error err) {
        {
            std::lock_guard lock(error_mutex);
            if (!first_error.has_value()) {
                first_error = std::move(err);
            }
        }
        internal_stop.request_stop();
    };

    BoundedQueue<FileJob> file_queue(kDefaultQueueItems, kDefaultQueueBytes);
    BoundedQueue<EncodedChunkJob> write_queue(kDefaultQueueItems, kDefaultQueueBytes);

    std::mutex claims_mutex;
    std::atomic<std::uint64_t> files_done{0};
    std::atomic<std::uint64_t> bytes_done{0};
    const std::uint64_t total_files = file_indices_to_process.size();

    // Stage 4: Dedicated storage writer consuming pre-compressed/pre-encrypted frames
    std::jthread writer_thread([&]() {
        while (auto job = write_queue.pop(internal_stop.get_token())) {
            if (internal_stop.stop_requested()) {
                break;
            }
            auto put_res = chunk_store.put_encoded_frame(
                job->digest, job->raw_size, job->flags, job->encoded_frame);
            if (!put_res.has_value()) {
                record_error(put_res.error());
                write_queue.notify_stop();
                break;
            }
            if (!put_res->already_existed) {
                result.unique_bytes_written += put_res->stored_size;
            }
            result.new_chunks.push_back(db::ChunkRecord{
                job->digest,
                job->raw_size,
                put_res->stored_size,
                job->flags,
                0,
                platform::now_utc_ns(),
            });
        }
    });

    // Stages 2 & 3: Parallel chunking + BLAKE3 hashing + Dedup claim + Zstd/AEAD encoding
    {
        std::vector<std::jthread> workers;
        workers.reserve(num_workers);
        for (std::size_t w = 0; w < num_workers; ++w) {
            workers.emplace_back([&]() {
                while (auto fjob = file_queue.pop(internal_stop.get_token())) {
                    if (internal_stop.stop_requested()) {
                        break;
                    }

                    PipelineFileOutput out;
                    out.entry_index = fjob->entry_index;
                    std::vector<MerkleChunkLeaf> leaves;
                    std::uint64_t seq = 0;

                    auto chunk_res = chunker.chunk_file(
                        fjob->file_path,
                        [&](const ChunkView& view) -> VoidResult {
                            const Digest digest = Blake3Hasher::hash_bytes(view.data);
                            const bool is_new = dedup.claim_if_absent(digest, view.data.size());
                            if (is_new) {
                                {
                                    std::lock_guard lock(claims_mutex);
                                    result.newly_claimed_digests.push_back(digest);
                                }
                                std::uint8_t flags = 0;
                                auto frame_res = chunk_store.encode_chunk_frame(digest, view.data, flags);
                                if (!frame_res.has_value()) {
                                    return std::unexpected(frame_res.error());
                                }
                                const std::size_t frame_bytes = frame_res->size();
                                if (!write_queue.push(
                                        EncodedChunkJob{digest, view.data.size(), flags, std::move(*frame_res)},
                                        frame_bytes,
                                        internal_stop.get_token())) {
                                    return fail(ErrorCode::Cancelled, "Pipeline write queue stopped");
                                }
                            }

                            db::FileChunkRecord fc;
                            fc.chunk_seq = seq;
                            fc.chunk_hash = digest;
                            fc.offset_in_file = view.offset;
                            fc.chunk_size = view.data.size();
                            out.file_chunks.push_back(fc);
                            leaves.push_back(MerkleChunkLeaf{seq, digest, view.data.size()});
                            ++seq;
                            return {};
                        },
                        internal_stop.get_token());

                    if (!chunk_res.has_value()) {
                        record_error(chunk_res.error());
                        file_queue.notify_stop();
                        write_queue.notify_stop();
                        break;
                    }

                    out.actual_size = *chunk_res;
                    out.file_merkle = MerkleTree::compute_file_merkle(leaves);
                    result.file_outputs[fjob->result_slot] = std::move(out);

                    const auto done_now = files_done.fetch_add(1, std::memory_order_relaxed) + 1;
                    const auto b_now = bytes_done.fetch_add(out.actual_size, std::memory_order_relaxed) + out.actual_size;
                    if (progress_cb && (done_now % 16U == 0U || done_now == total_files)) {
                        progress_cb(SnapshotProgress{
                            "Ingesting",
                            entries[fjob->entry_index].relative_path,
                            done_now,
                            total_files,
                            b_now,
                        });
                    }
                }
            });
        }

        // Stage 1 Producer: Feed scanned files into bounded file_queue
        for (std::size_t i = 0; i < file_indices_to_process.size(); ++i) {
            if (internal_stop.stop_requested()) {
                break;
            }
            const std::size_t entry_idx = file_indices_to_process[i];
            const auto& entry = entries[entry_idx];
            if (!file_queue.push(
                    FileJob{i, entry_idx, entry.absolute_path},
                    sizeof(FileJob) + entry.relative_path.size(),
                    internal_stop.get_token())) {
                break;
            }
        }
        file_queue.close();
        // workers join here at end of scope
    }

    write_queue.close();
    writer_thread.join();

    if (first_error.has_value()) {
        for (const auto& d : result.newly_claimed_digests) {
            dedup.release_uncommitted_claim(d);
        }
        return std::unexpected(*first_error);
    }
    if (external_stop.stop_requested()) {
        for (const auto& d : result.newly_claimed_digests) {
            dedup.release_uncommitted_claim(d);
        }
        return fail(ErrorCode::Cancelled, "Backup pipeline cancelled");
    }

    result.files_processed = files_done.load();
    return result;
}

}  // namespace chronovault
