#pragma once

#include "chronovault/common/Types.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <shared_mutex>
#include <span>
#include <unordered_set>

namespace chronovault {

struct DigestHash {
    std::size_t operator()(const Digest& d) const noexcept {
        std::size_t h = 0;
        std::memcpy(&h, d.data(), sizeof(h));
        return h;
    }
};

struct DedupStats {
    std::uint64_t total_chunks{0};
    std::uint64_t unique_new_chunks{0};
    std::uint64_t deduplicated_chunks{0};
    std::uint64_t logical_bytes{0};
    std::uint64_t unique_raw_bytes{0};
    std::uint64_t deduplicated_bytes{0};

    [[nodiscard]] double dedup_ratio() const noexcept {
        if (logical_bytes == 0) return 1.0;
        const std::uint64_t kept = logical_bytes - deduplicated_bytes;
        return kept == 0 ? 1.0 : static_cast<double>(logical_bytes) / static_cast<double>(kept);
    }
};

class DedupCoordinator {
public:
    static constexpr std::size_t kShardCount = 16;

    void seed(std::span<const Digest> existing_hashes);

    [[nodiscard]] bool contains(const Digest& digest) const;

    // Atomically checks and reserves a chunk hash so concurrent workers never duplicate work.
    // Returns true if this caller is the first to claim this digest (must write it);
    // returns false if the chunk already exists or was already claimed.
    [[nodiscard]] bool claim_if_absent(const Digest& digest, std::uint64_t raw_size);

    void release_uncommitted_claim(const Digest& digest);

    void record_duplicate(std::uint64_t raw_size) noexcept;

    [[nodiscard]] DedupStats stats() const noexcept;
    void reset_session_stats() noexcept;

private:
    struct Shard {
        mutable std::shared_mutex mutex;
        std::unordered_set<Digest, DigestHash> known;
    };

    [[nodiscard]] std::size_t shard_index(const Digest& d) const noexcept {
        return static_cast<std::size_t>(d[0]) % kShardCount;
    }

    std::array<Shard, kShardCount> shards_;
    std::atomic<std::uint64_t> total_chunks_{0};
    std::atomic<std::uint64_t> unique_new_chunks_{0};
    std::atomic<std::uint64_t> deduplicated_chunks_{0};
    std::atomic<std::uint64_t> logical_bytes_{0};
    std::atomic<std::uint64_t> unique_raw_bytes_{0};
    std::atomic<std::uint64_t> deduplicated_bytes_{0};
};

}  // namespace chronovault
