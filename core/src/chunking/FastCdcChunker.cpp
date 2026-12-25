#include "chronovault/chunking/FastCdcChunker.hpp"

#include "chronovault/platform/Platform.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <fstream>
#include <vector>

namespace chronovault {
namespace {

constexpr std::uint64_t splitmix64(std::uint64_t x) noexcept {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27U)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31U);
}

constexpr std::array<std::uint64_t, 256> build_gear_table() noexcept {
    std::array<std::uint64_t, 256> table{};
    std::uint64_t state = 0x4348524F4E4F5654ULL;  // "CHRONOVT"
    for (std::size_t i = 0; i < 256; ++i) {
        state = splitmix64(state + i);
        table[i] = state;
    }
    return table;
}

inline constexpr std::array<std::uint64_t, 256> kGearTable = build_gear_table();

constexpr std::uint64_t upper_bit_mask(unsigned bits) noexcept {
    if (bits == 0U) {
        return 0ULL;
    }
    if (bits >= 64U) {
        return ~0ULL;
    }
    return (~0ULL) << (64U - bits);
}

}  // namespace

Result<FastCdcChunker> FastCdcChunker::create(ChunkingConfig config) {
    if (!config.is_valid()) {
        return fail(
            ErrorCode::InvalidArgument,
            "Invalid FastCDC chunking configuration (avg_size must be power of two and min <= avg <= max)");
    }
    const unsigned norm_bits = static_cast<unsigned>(std::countr_zero(config.avg_size));
    const unsigned s_bits = std::min(63U, norm_bits + 1U);
    const unsigned l_bits = norm_bits > 1U ? norm_bits - 1U : 1U;
    return FastCdcChunker(config, upper_bit_mask(s_bits), upper_bit_mask(l_bits));
}

FastCdcChunker::FastCdcChunker(
    ChunkingConfig config,
    std::uint64_t mask_s,
    std::uint64_t mask_l) noexcept
    : config_(config), mask_s_(mask_s), mask_l_(mask_l) {}

std::size_t FastCdcChunker::find_cut_point(std::span<const std::uint8_t> window) const noexcept {
    const std::size_t len = std::min<std::size_t>(window.size(), config_.max_size);
    if (len <= config_.min_size) {
        return len;
    }

    const std::size_t norm_point = std::min<std::size_t>(len, config_.avg_size);
    std::uint64_t fp = 0;

    std::size_t i = config_.min_size;
    for (; i < norm_point; ++i) {
        fp = (fp << 1U) + kGearTable[window[i]];
        if ((fp & mask_s_) == 0ULL) {
            return i + 1U;
        }
    }

    for (; i < len; ++i) {
        fp = (fp << 1U) + kGearTable[window[i]];
        if ((fp & mask_l_) == 0ULL) {
            return i + 1U;
        }
    }

    return len;
}

VoidResult FastCdcChunker::chunk_bytes(
    std::span<const std::uint8_t> data,
    const ChunkCallback& callback,
    std::stop_token stop_token) const {
    if (!callback) {
        return fail(ErrorCode::InvalidArgument, "Chunk callback cannot be empty");
    }

    std::size_t offset = 0;
    while (offset < data.size()) {
        if (stop_token.stop_requested()) {
            return fail(ErrorCode::Cancelled, "Chunking cancelled");
        }
        const auto remaining = data.subspan(offset);
        const std::size_t cut = find_cut_point(remaining);
        auto res = callback(ChunkView{
            static_cast<std::uint64_t>(offset),
            remaining.first(cut),
        });
        if (!res.has_value()) {
            return res;
        }
        offset += cut;
    }
    return {};
}

VoidResult FastCdcChunker::chunk_stream(
    std::istream& stream,
    const ChunkCallback& callback,
    std::stop_token stop_token) const {
    if (!callback) {
        return fail(ErrorCode::InvalidArgument, "Chunk callback cannot be empty");
    }

    const std::size_t buf_cap = std::max<std::size_t>(
        static_cast<std::size_t>(config_.max_size) * 2ULL,
        kDefaultReadBufferBytes);
    std::vector<std::uint8_t> buffer(buf_cap);

    std::size_t head = 0;
    std::size_t tail = 0;
    std::uint64_t file_offset = 0;
    bool eof = false;

    while (true) {
        if (stop_token.stop_requested()) {
            return fail(ErrorCode::Cancelled, "Chunking cancelled");
        }

        if (!eof && (tail - head) < config_.max_size) {
            const std::size_t avail = tail - head;
            if (head > 0 && avail > 0) {
                std::memmove(buffer.data(), buffer.data() + head, avail);
            }
            head = 0;
            tail = avail;

            while (tail < buf_cap) {
                const std::size_t to_read = buf_cap - tail;
                stream.read(
                    reinterpret_cast<char*>(buffer.data() + tail),
                    static_cast<std::streamsize>(to_read));
                const std::streamsize got = stream.gcount();
                if (got > 0) {
                    tail += static_cast<std::size_t>(got);
                }
                if (stream.eof()) {
                    eof = true;
                    break;
                }
                if (stream.fail()) {
                    return fail(ErrorCode::IoError, "Stream read error during FastCDC chunking");
                }
                if (got == 0) {
                    eof = true;
                    break;
                }
            }
        }

        const std::size_t avail = tail - head;
        if (avail == 0) {
            break;
        }

        const auto window = std::span<const std::uint8_t>(buffer.data() + head, avail);
        const std::size_t cut = find_cut_point(window);
        auto res = callback(ChunkView{file_offset, window.first(cut)});
        if (!res.has_value()) {
            return res;
        }

        head += cut;
        file_offset += cut;
    }

    return {};
}

Result<std::uint64_t> FastCdcChunker::chunk_file(
    const std::filesystem::path& file_path,
    const ChunkCallback& callback,
    std::stop_token stop_token) const {
    if (!callback) {
        return fail(ErrorCode::InvalidArgument, "Chunk callback cannot be empty");
    }

    std::ifstream ifs(file_path, std::ios::binary);
    if (!ifs.is_open()) {
        return fail(ErrorCode::IoError, "Failed to open file for chunking", platform::path_to_utf8(file_path));
    }

    std::uint64_t total_bytes = 0;
    auto res = chunk_stream(
        ifs,
        [&](const ChunkView& view) -> VoidResult {
            total_bytes += view.data.size();
            return callback(view);
        },
        stop_token);
    if (!res.has_value()) {
        return std::unexpected(res.error());
    }
    return total_bytes;
}

}  // namespace chronovault
