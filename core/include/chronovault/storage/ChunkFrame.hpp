#pragma once

#include "chronovault/common/Error.hpp"
#include "chronovault/common/Types.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace chronovault {

inline constexpr std::array<std::uint8_t, 4> kChunkFrameMagic{'C', 'V', 'C', '1'};
inline constexpr std::uint8_t kChunkFrameVersion = 1;
inline constexpr std::size_t kChunkNonceSize = 24;
inline constexpr std::size_t kChunkHeaderSize = 80;

enum ChunkFlags : std::uint8_t {
    kChunkFlagNone = 0,
    kChunkFlagCompressedZstd = 1U << 0U,
    kChunkFlagEncryptedXChaCha = 1U << 1U,
};

struct ChunkFrameHeader {
    std::uint8_t version{kChunkFrameVersion};
    std::uint8_t flags{kChunkFlagNone};
    std::uint64_t plaintext_size{0};
    std::uint64_t stored_size{0};
    Digest plaintext_digest{};
    std::array<std::uint8_t, kChunkNonceSize> nonce{};
};

struct ParsedChunkFrame {
    ChunkFrameHeader header;
    std::array<std::uint8_t, kChunkHeaderSize> raw_header{};
    std::span<const std::uint8_t> payload;
};

class ChunkFrame {
public:
    [[nodiscard]] static std::array<std::uint8_t, kChunkHeaderSize> encode_header(
        const ChunkFrameHeader& header) noexcept;

    [[nodiscard]] static std::vector<std::uint8_t> encode(
        const ChunkFrameHeader& header,
        std::span<const std::uint8_t> payload);

    [[nodiscard]] static Result<ParsedChunkFrame> parse(
        std::span<const std::uint8_t> frame_bytes,
        std::uint64_t max_plaintext_size = kMaxSupportedChunkSize);
};

}  // namespace chronovault
