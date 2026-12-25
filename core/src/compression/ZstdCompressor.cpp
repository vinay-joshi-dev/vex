#include "chronovault/compression/ZstdCompressor.hpp"

#include <zstd.h>

#include <algorithm>
#include <array>

namespace chronovault {
namespace {

struct ThreadLocalZstdContexts {
    ZSTD_CCtx* cctx{nullptr};
    ZSTD_DCtx* dctx{nullptr};

    ~ThreadLocalZstdContexts() {
        if (cctx != nullptr) ZSTD_freeCCtx(cctx);
        if (dctx != nullptr) ZSTD_freeDCtx(dctx);
    }

    ZSTD_CCtx* get_cctx() {
        if (cctx == nullptr) {
            cctx = ZSTD_createCCtx();
        }
        return cctx;
    }

    ZSTD_DCtx* get_dctx() {
        if (dctx == nullptr) {
            dctx = ZSTD_createDCtx();
        }
        return dctx;
    }
};

thread_local ThreadLocalZstdContexts t_zstd;

}  // namespace

Result<ZstdCompressor> ZstdCompressor::create(int level, std::uint64_t max_decompressed_bytes) {
    if (level < ZSTD_minCLevel() || level > ZSTD_maxCLevel()) {
        return fail(
            ErrorCode::InvalidArgument,
            "Zstd compression level out of supported range (" +
                std::to_string(ZSTD_minCLevel()) + ".." + std::to_string(ZSTD_maxCLevel()) + ")");
    }
    if (max_decompressed_bytes == 0 || max_decompressed_bytes > kMaxSupportedChunkSize) {
        return fail(
            ErrorCode::InvalidArgument,
            "max_decompressed_bytes must be within [1, 16 MiB]");
    }
    return ZstdCompressor(level, max_decompressed_bytes);
}

ZstdCompressor::ZstdCompressor(int level, std::uint64_t max_decompressed_bytes) noexcept
    : level_(level), max_decompressed_bytes_(max_decompressed_bytes) {}

ZstdCompressor::ZstdCompressor(const ZstdCompressor& other)
    : level_(other.level_),
      max_decompressed_bytes_(other.max_decompressed_bytes_),
      chunks_compressed_(other.chunks_compressed_.load()),
      chunks_decompressed_(other.chunks_decompressed_.load()),
      raw_bytes_in_(other.raw_bytes_in_.load()),
      compressed_bytes_out_(other.compressed_bytes_out_.load()) {}

ZstdCompressor& ZstdCompressor::operator=(const ZstdCompressor& other) {
    if (this != &other) {
        level_ = other.level_;
        max_decompressed_bytes_ = other.max_decompressed_bytes_;
        chunks_compressed_.store(other.chunks_compressed_.load());
        chunks_decompressed_.store(other.chunks_decompressed_.load());
        raw_bytes_in_.store(other.raw_bytes_in_.load());
        compressed_bytes_out_.store(other.compressed_bytes_out_.load());
    }
    return *this;
}

ZstdCompressor::ZstdCompressor(ZstdCompressor&& other) noexcept
    : level_(other.level_),
      max_decompressed_bytes_(other.max_decompressed_bytes_),
      chunks_compressed_(other.chunks_compressed_.load()),
      chunks_decompressed_(other.chunks_decompressed_.load()),
      raw_bytes_in_(other.raw_bytes_in_.load()),
      compressed_bytes_out_(other.compressed_bytes_out_.load()) {}

ZstdCompressor& ZstdCompressor::operator=(ZstdCompressor&& other) noexcept {
    if (this != &other) {
        level_ = other.level_;
        max_decompressed_bytes_ = other.max_decompressed_bytes_;
        chunks_compressed_.store(other.chunks_compressed_.load());
        chunks_decompressed_.store(other.chunks_decompressed_.load());
        raw_bytes_in_.store(other.raw_bytes_in_.load());
        compressed_bytes_out_.store(other.compressed_bytes_out_.load());
    }
    return *this;
}

Result<std::vector<std::uint8_t>> ZstdCompressor::compress(
    std::span<const std::uint8_t> input) const {
    ZSTD_CCtx* cctx = t_zstd.get_cctx();
    if (cctx == nullptr) {
        return fail(ErrorCode::CompressionError, "Failed to allocate ZSTD_CCtx");
    }

    const std::size_t bound = ZSTD_compressBound(input.size());
    std::vector<std::uint8_t> out(bound);

    const std::size_t written = ZSTD_compressCCtx(
        cctx,
        out.data(),
        out.size(),
        input.data(),
        input.size(),
        level_);
    if (ZSTD_isError(written)) {
        return fail(ErrorCode::CompressionError, ZSTD_getErrorName(written));
    }

    out.resize(written);
    chunks_compressed_.fetch_add(1, std::memory_order_relaxed);
    raw_bytes_in_.fetch_add(input.size(), std::memory_order_relaxed);
    compressed_bytes_out_.fetch_add(written, std::memory_order_relaxed);
    return out;
}

Result<std::vector<std::uint8_t>> ZstdCompressor::decompress(
    std::span<const std::uint8_t> compressed,
    std::uint64_t expected_raw_size) const {
    if (expected_raw_size > max_decompressed_bytes_) {
        return fail(
            ErrorCode::DecompressionLimitExceeded,
            "Expected decompressed size exceeds configured safety limit");
    }

    const unsigned long long frame_size =
        ZSTD_getFrameContentSize(compressed.data(), compressed.size());
    if (frame_size == ZSTD_CONTENTSIZE_ERROR) {
        return fail(ErrorCode::CorruptedData, "Invalid Zstd frame header");
    }
    if (frame_size != ZSTD_CONTENTSIZE_UNKNOWN) {
        if (frame_size > max_decompressed_bytes_) {
            return fail(
                ErrorCode::DecompressionLimitExceeded,
                "Zstd frame content size exceeds safety limit");
        }
        if (frame_size != expected_raw_size) {
            return fail(
                ErrorCode::CorruptedData,
                "Zstd frame content size disagrees with chunk header");
        }
    }

    ZSTD_DCtx* dctx = t_zstd.get_dctx();
    if (dctx == nullptr) {
        return fail(ErrorCode::CompressionError, "Failed to allocate ZSTD_DCtx");
    }
    ZSTD_DCtx_reset(dctx, ZSTD_reset_session_only);

    std::vector<std::uint8_t> output;
    output.reserve(static_cast<std::size_t>(expected_raw_size));

    ZSTD_inBuffer in_buf{compressed.data(), compressed.size(), 0};
    std::array<std::uint8_t, 32 * 1024> scratch{};

    while (in_buf.pos < in_buf.size) {
        ZSTD_outBuffer out_buf{scratch.data(), scratch.size(), 0};
        const std::size_t ret = ZSTD_decompressStream(dctx, &out_buf, &in_buf);
        if (ZSTD_isError(ret)) {
            return fail(ErrorCode::CompressionError, ZSTD_getErrorName(ret));
        }

        if (output.size() + out_buf.pos > max_decompressed_bytes_ ||
            output.size() + out_buf.pos > expected_raw_size) {
            return fail(
                ErrorCode::DecompressionLimitExceeded,
                "Zstd decompression stream exceeded expected chunk boundary");
        }

        output.insert(output.end(), scratch.data(), scratch.data() + out_buf.pos);
    }

    if (output.size() != expected_raw_size) {
        return fail(
            ErrorCode::CorruptedData,
            "Decompressed output length does not match expected chunk size");
    }

    chunks_decompressed_.fetch_add(1, std::memory_order_relaxed);
    return output;
}

CompressionStats ZstdCompressor::stats() const noexcept {
    return CompressionStats{
        chunks_compressed_.load(std::memory_order_relaxed),
        chunks_decompressed_.load(std::memory_order_relaxed),
        raw_bytes_in_.load(std::memory_order_relaxed),
        compressed_bytes_out_.load(std::memory_order_relaxed),
    };
}

void ZstdCompressor::reset_stats() noexcept {
    chunks_compressed_.store(0, std::memory_order_relaxed);
    chunks_decompressed_.store(0, std::memory_order_relaxed);
    raw_bytes_in_.store(0, std::memory_order_relaxed);
    compressed_bytes_out_.store(0, std::memory_order_relaxed);
}

}  // namespace chronovault
