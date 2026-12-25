#include "chronovault/deduplication/DedupCoordinator.hpp"

namespace chronovault {

void DedupCoordinator::seed(std::span<const Digest> existing_hashes) {
    for (const auto& d : existing_hashes) {
        auto& shard = shards_[shard_index(d)];
        std::unique_lock lock(shard.mutex);
        shard.known.insert(d);
    }
}

bool DedupCoordinator::contains(const Digest& digest) const {
    const auto& shard = shards_[shard_index(digest)];
    std::shared_lock lock(shard.mutex);
    return shard.known.contains(digest);
}

bool DedupCoordinator::claim_if_absent(const Digest& digest, std::uint64_t raw_size) {
    auto& shard = shards_[shard_index(digest)];
    bool inserted = false;
    {
        std::unique_lock lock(shard.mutex);
        inserted = shard.known.insert(digest).second;
    }

    total_chunks_.fetch_add(1, std::memory_order_relaxed);
    logical_bytes_.fetch_add(raw_size, std::memory_order_relaxed);

    if (inserted) {
        unique_new_chunks_.fetch_add(1, std::memory_order_relaxed);
        unique_raw_bytes_.fetch_add(raw_size, std::memory_order_relaxed);
        return true;
    }

    deduplicated_chunks_.fetch_add(1, std::memory_order_relaxed);
    deduplicated_bytes_.fetch_add(raw_size, std::memory_order_relaxed);
    return false;
}

void DedupCoordinator::release_uncommitted_claim(const Digest& digest) {
    auto& shard = shards_[shard_index(digest)];
    std::unique_lock lock(shard.mutex);
    shard.known.erase(digest);
}

void DedupCoordinator::record_duplicate(std::uint64_t raw_size) noexcept {
    total_chunks_.fetch_add(1, std::memory_order_relaxed);
    logical_bytes_.fetch_add(raw_size, std::memory_order_relaxed);
    deduplicated_chunks_.fetch_add(1, std::memory_order_relaxed);
    deduplicated_bytes_.fetch_add(raw_size, std::memory_order_relaxed);
}

DedupStats DedupCoordinator::stats() const noexcept {
    return DedupStats{
        total_chunks_.load(std::memory_order_relaxed),
        unique_new_chunks_.load(std::memory_order_relaxed),
        deduplicated_chunks_.load(std::memory_order_relaxed),
        logical_bytes_.load(std::memory_order_relaxed),
        unique_raw_bytes_.load(std::memory_order_relaxed),
        deduplicated_bytes_.load(std::memory_order_relaxed),
    };
}

void DedupCoordinator::reset_session_stats() noexcept {
    total_chunks_.store(0, std::memory_order_relaxed);
    unique_new_chunks_.store(0, std::memory_order_relaxed);
    deduplicated_chunks_.store(0, std::memory_order_relaxed);
    logical_bytes_.store(0, std::memory_order_relaxed);
    unique_raw_bytes_.store(0, std::memory_order_relaxed);
    deduplicated_bytes_.store(0, std::memory_order_relaxed);
}

}  // namespace chronovault
