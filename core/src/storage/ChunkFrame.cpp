#include "chronovault/storage/ChunkFrame.hpp"

#include <cstring>

namespace chronovault {
namespace {

void write_u16_le(std::uint8_t* dst, std::uint16_t v) noexcept {
    dst[0] = static_cast<std::uint8_t>(v & 0xFFU);
    dst[1] = static_cast<std::uint8_t>((v >> 8U) & 0xFFU);
}

void write_u64_le(std::uint8_t* dst, std::uint64_t v) noexcept {
    for (std::size_t i = 0; i < 8; ++i) {
        dst[i] = static_cast<std::uint8_t>((v >> (i * 8U)) & 0xFFU);
    }
}

std::uint16_t read_u16_le(const std::uint8_t* src) noexcept {
    return static_cast<std::uint16_t>(src[0]) |
           static_cast<std::uint16_t>(static_cast<std::uint16_t>(src[1]) << 8U);
}

std::uint64_t read_u64_le(const std::uint8_t* src) noexcept {
    std::uint64_t v = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        v |= (static_cast<std::uint64_t>(src[i]) << (i * 8U));
    }
    return v;
}

}  // namespace

std::array<std::uint8_t, kChunkHeaderSize> ChunkFrame::encode_header(
    const ChunkFrameHeader& header) noexcept {
    std::array<std::uint8_t, kChunkHeaderSize> out{};
    std::memcpy(out.data(), kChunkFrameMagic.data(), 4);
    out[4] = header.version;
    out[5] = header.flags;
    write_u16_le(out.data() + 6, 0U);
    write_u64_le(out.data() + 8, header.plaintext_size);
    write_u64_le(out.data() + 16, header.stored_size);
    std::memcpy(out.data() + 24, header.plaintext_digest.data(), kDigestSize);
    std::memcpy(out.data() + 56, header.nonce.data(), kChunkNonceSize);
    return out;
}

std::vector<std::uint8_t> ChunkFrame::encode(
    const ChunkFrameHeader& header,
    std::span<const std::uint8_t> payload) {
    const auto hdr = encode_header(header);
    std::vector<std::uint8_t> frame;
    frame.reserve(kChunkHeaderSize + payload.size());
    frame.insert(frame.end(), hdr.begin(), hdr.end());
    frame.insert(frame.end(), payload.begin(), payload.end());
    return frame;
}

Result<ParsedChunkFrame> ChunkFrame::parse(
    std::span<const std::uint8_t> frame_bytes,
    std::uint64_t max_plaintext_size) {
    if (frame_bytes.size() < kChunkHeaderSize) {
        return fail(ErrorCode::CorruptedData, "Chunk frame smaller than header");
    }
    if (std::memcmp(frame_bytes.data(), kChunkFrameMagic.data(), 4) != 0) {
        return fail(ErrorCode::CorruptedData, "Invalid chunk frame magic");
    }
    if (frame_bytes[4] != kChunkFrameVersion) {
        return fail(ErrorCode::CorruptedData, "Unsupported chunk frame version");
    }
    if (read_u16_le(frame_bytes.data() + 6) != 0U) {
        return fail(ErrorCode::CorruptedData, "Non-zero reserved field in chunk frame header");
    }

    ParsedChunkFrame parsed;
    std::memcpy(parsed.raw_header.data(), frame_bytes.data(), kChunkHeaderSize);
    parsed.header.version = frame_bytes[4];
    parsed.header.flags = frame_bytes[5];
    parsed.header.plaintext_size = read_u64_le(frame_bytes.data() + 8);
    parsed.header.stored_size = read_u64_le(frame_bytes.data() + 16);
    std::memcpy(parsed.header.plaintext_digest.data(), frame_bytes.data() + 24, kDigestSize);
    std::memcpy(parsed.header.nonce.data(), frame_bytes.data() + 56, kChunkNonceSize);

    if (parsed.header.plaintext_size > max_plaintext_size) {
        return fail(
            ErrorCode::DecompressionLimitExceeded,
            "Chunk plaintext size exceeds safety limit");
    }

    const std::size_t actual_payload_len = frame_bytes.size() - kChunkHeaderSize;
    if (actual_payload_len != parsed.header.stored_size) {
        return fail(
            ErrorCode::CorruptedData,
            "Chunk frame payload length does not match header stored_size");
    }

    parsed.payload = frame_bytes.subspan(kChunkHeaderSize);
    return parsed;
}

}  // namespace chronovault
