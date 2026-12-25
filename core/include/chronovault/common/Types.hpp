#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace chronovault {

inline constexpr std::size_t kDigestSize = 32;
using Digest = std::array<std::uint8_t, kDigestSize>;
using TimestampNs = std::int64_t;
using SnapshotId = std::int64_t;

inline constexpr std::uint32_t kDefaultMinChunkSize = 16U * 1024U;
inline constexpr std::uint32_t kDefaultAvgChunkSize = 64U * 1024U;
inline constexpr std::uint32_t kDefaultMaxChunkSize = 256U * 1024U;
inline constexpr std::uint64_t kMaxSupportedChunkSize = 16ULL * 1024ULL * 1024ULL;
inline constexpr int kDefaultCompressionLevel = 3;

struct ChunkingConfig {
    std::uint32_t min_size{kDefaultMinChunkSize};
    std::uint32_t avg_size{kDefaultAvgChunkSize};
    std::uint32_t max_size{kDefaultMaxChunkSize};

    [[nodiscard]] bool is_valid() const noexcept {
        return min_size >= 512U &&
               avg_size >= min_size &&
               max_size >= avg_size &&
               max_size <= kMaxSupportedChunkSize &&
               (avg_size & (avg_size - 1U)) == 0U;  // power of two for normalized Gear masks
    }
};

struct CompressionConfig {
    bool enabled{true};
    int level{kDefaultCompressionLevel};
    std::uint64_t max_decompressed_bytes{kMaxSupportedChunkSize};
};

struct VaultSettings {
    std::uint32_t schema_version{1};
    ChunkingConfig chunking{};
    CompressionConfig compression{};
    bool encrypted{false};
    std::uint32_t worker_count{0};  // 0 = auto hardware_concurrency
};

[[nodiscard]] inline std::string to_hex(std::span<const std::uint8_t> bytes) {
    static constexpr char kHexDigits[] = "0123456789abcdef";
    std::string out;
    out.resize(bytes.size() * 2);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        const auto b = bytes[i];
        out[2 * i] = kHexDigits[(b >> 4U) & 0x0FU];
        out[2 * i + 1] = kHexDigits[b & 0x0FU];
    }
    return out;
}

[[nodiscard]] inline std::string digest_to_hex(const Digest& d) {
    return to_hex(std::span<const std::uint8_t>{d.data(), d.size()});
}

[[nodiscard]] inline std::optional<Digest> hex_to_digest(std::string_view hex) noexcept {
    if (hex.size() != kDigestSize * 2) {
        return std::nullopt;
    }
    auto nibble = [](char c) noexcept -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    Digest out{};
    for (std::size_t i = 0; i < kDigestSize; ++i) {
        const int hi = nibble(hex[2 * i]);
        const int lo = nibble(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) {
            return std::nullopt;
        }
        out[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    return out;
}

}  // namespace chronovault
