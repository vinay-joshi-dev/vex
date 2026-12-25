#pragma once

#include "chronovault/common/Error.hpp"
#include "chronovault/common/Types.hpp"
#include "chronovault/storage/ChunkStore.hpp"

#include <atomic>
#include <cstdint>
#include <span>
#include <vector>

namespace chronovault {

struct CompressionStats {
    std::uint64_t chunks_compressed{0};
    std::uint64_t chunks_decompressed{0};
    std::uint64_t raw_bytes_in{0};
    std::uint64_t compressed_bytes_out{0};

    [[nodiscard]] double ratio() const noexcept {
        if (compressed_bytes_out == 0) return 1.0;
        return static_cast<double>(raw_bytes_in) / static_cast<double>(compressed_bytes_out);
    }
};

class ZstdCompressor final : public ICompressor {
public:
    [[nodiscard]] static Result<ZstdCompressor> create(
        int level = kDefaultCompressionLevel,
        std::uint64_t max_decompressed_bytes = kMaxSupportedChunkSize);

    ZstdCompressor(const ZstdCompressor& other);
    ZstdCompressor& operator=(const ZstdCompressor& other);
    ZstdCompressor(ZstdCompressor&& other) noexcept;
    ZstdCompressor& operator=(ZstdCompressor&& other) noexcept;
    ~ZstdCompressor() override = default;

    [[nodiscard]] int level() const noexcept { return level_; }
    [[nodiscard]] std::uint64_t max_decompressed_bytes() const noexcept {
        return max_decompressed_bytes_;
    }

    [[nodiscard]] Result<std::vector<std::uint8_t>> compress(
        std::span<const std::uint8_t> input) const override;

    [[nodiscard]] Result<std::vector<std::uint8_t>> decompress(
        std::span<const std::uint8_t> compressed,
        std::uint64_t expected_raw_size) const override;

    [[nodiscard]] CompressionStats stats() const noexcept;
    void reset_stats() noexcept;

private:
    ZstdCompressor(int level, std::uint64_t max_decompressed_bytes) noexcept;

    int level_{kDefaultCompressionLevel};
    std::uint64_t max_decompressed_bytes_{kMaxSupportedChunkSize};
    mutable std::atomic<std::uint64_t> chunks_compressed_{0};
    mutable std::atomic<std::uint64_t> chunks_decompressed_{0};
    mutable std::atomic<std::uint64_t> raw_bytes_in_{0};
    mutable std::atomic<std::uint64_t> compressed_bytes_out_{0};
};

}  // namespace chronovault
