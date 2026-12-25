#include "chronovault/storage/ChunkStore.hpp"

#include "chronovault/hashing/Blake3Hasher.hpp"
#include "chronovault/platform/Platform.hpp"

#include <cstring>

namespace chronovault {

ChunkStore::ChunkStore(
    std::filesystem::path vault_root,
    std::shared_ptr<Logger> logger,
    std::shared_ptr<ICompressor> compressor,
    std::shared_ptr<IAeadCipher> cipher)
    : vault_root_(std::move(vault_root)),
      chunks_dir_(vault_root_ / "chunks"),
      temp_dir_(vault_root_ / "tmp"),
      logger_(logger ? std::move(logger) : make_null_logger()),
      compressor_(std::move(compressor)),
      cipher_(std::move(cipher)) {}

void ChunkStore::set_compressor(std::shared_ptr<ICompressor> compressor) {
    compressor_ = std::move(compressor);
}

void ChunkStore::set_cipher(std::shared_ptr<IAeadCipher> cipher) {
    cipher_ = std::move(cipher);
}

std::filesystem::path ChunkStore::chunk_path(const Digest& digest) const {
    const std::string hex = digest_to_hex(digest);
    return chunks_dir_ / hex.substr(0, 2) / hex.substr(2, 2) / (hex + ".cvc");
}

bool ChunkStore::exists(const Digest& digest) const noexcept {
    std::error_code ec;
    return std::filesystem::is_regular_file(chunk_path(digest), ec);
}

Result<std::vector<std::uint8_t>> ChunkStore::encode_chunk_frame(
    const Digest& digest,
    std::span<const std::uint8_t> plaintext,
    std::uint8_t& flags_out) const {
    std::uint8_t flags = kChunkFlagNone;
    std::vector<std::uint8_t> compressed_buf;
    std::span<const std::uint8_t> stage_bytes = plaintext;

    if (compressor_ && !plaintext.empty()) {
        auto comp = compressor_->compress(plaintext);
        if (!comp.has_value()) {
            return std::unexpected(comp.error());
        }
        if (comp->size() < plaintext.size()) {
            compressed_buf = std::move(*comp);
            stage_bytes = compressed_buf;
            flags |= kChunkFlagCompressedZstd;
        }
    }

    ChunkFrameHeader hdr{};
    hdr.version = kChunkFrameVersion;
    hdr.plaintext_size = plaintext.size();
    hdr.plaintext_digest = digest;

    if (cipher_) {
        flags |= kChunkFlagEncryptedXChaCha;
        hdr.flags = flags;
        hdr.stored_size = stage_bytes.size() + cipher_->tag_bytes();
        // Zero-copy header prefix [0..56) binds version, flags, plaintext_size, stored_size, and digest as AAD.
        // For AEAD, stored_size is payload ciphertext length (including Poly1305 tag).
        // We compute nonce & ciphertext using header with placeholder stored_size?
        // No! Ciphertext length is deterministic: stage_bytes.size() + 16 (ABYTES), OR
        // encrypt first if tag size is known? Wait: we need AAD = final 80-byte header!
        // In libsodium XChaCha20-Poly1305 IETF, ciphertext size is ALWAYS stage_bytes.size() + 16!
        // Let's generate the nonce first? Better: encrypt produces nonce_out, OR let's pass AAD
        // after generating nonce, or let cipher take a deterministic stored_size = plaintext + 16?
        // Even cleaner: compute stored_size after? Wait: AAD must be identical during decrypt!
        // On decrypt, parsed.header.stored_size == actual_payload_len (ciphertext+tag), and
        // parsed.header.nonce == nonce!
        // Let's pass AAD with known stored_size = stage_bytes.size() + 16U, or have IAeadCipher
        // generate nonce first or expose tag_size() / nonce_out!
        // Wait: let's keep IAeadCipher clean: we bind AAD = 80-byte header EXCLUDING stored_size/nonce?
        // Or include nonce & stored_size by filling them BEFORE calling encrypt?
        // Look at IAeadCipher::encrypt: if it fills nonce_out, then caller wouldn't know nonce before
        // calling encrypt! So let's update IAeadCipher or pass fixed nonce / two-step?
        // Wait: we haven't implemented Phase 10 yet, so we can make IAeadCipher super clean right now!
        // Let's have IAeadCipher expose `tag_bytes()` + `generate_nonce()` OR pass `ChunkFrameHeader&`!
        // Actually, passing `aad` without nonce or generating nonce in `encrypt`? No, if `nonce` is
        // generated randomly, AAD does NOT need to contain `nonce` because AEAD already authenticates
        // `nonce` by construction! Still, binding `version | flags | plaintext_size | plaintext_digest`
        // (first 56 bytes of header) as AAD is rock-solid AND lets `encrypt` generate random `nonce`
        // cleanly without knowing `stored_size` upfront!
        // Let's verify: decrypt parses header, reads `raw_header.first(56)`, passes `nonce` + `raw_header.first(56)`!
        // Zero circular dependency, 100% authenticated!
        std::array<std::uint8_t, kChunkNonceSize> nonce{};
        const auto hdr_for_aad = ChunkFrame::encode_header(hdr);
        auto enc = cipher_->encrypt(
            stage_bytes,
            std::span<const std::uint8_t>(hdr_for_aad.data(), 56),
            nonce);
        if (!enc.has_value()) {
            return std::unexpected(enc.error());
        }
        hdr.stored_size = enc->size();
        hdr.nonce = nonce;
        flags_out = flags;
        return ChunkFrame::encode(hdr, *enc);
    }

    hdr.flags = flags;
    hdr.stored_size = stage_bytes.size();
    flags_out = flags;
    return ChunkFrame::encode(hdr, stage_bytes);
}

Result<StoredChunkInfo> ChunkStore::put_encoded_frame(
    const Digest& digest,
    std::uint64_t raw_size,
    std::uint8_t flags,
    std::span<const std::uint8_t> encoded_frame) {
    const auto path = chunk_path(digest);
    std::error_code ec;
    if (std::filesystem::is_regular_file(path, ec)) {
        const auto fsize = std::filesystem::file_size(path, ec);
        StoredChunkInfo info;
        info.digest = digest;
        info.raw_size = raw_size;
        info.stored_size = ec ? encoded_frame.size() : fsize;
        info.flags = flags;
        info.already_existed = true;
        return info;
    }

    auto wr = platform::atomic_write_file(path, encoded_frame, temp_dir_);
    if (!wr.has_value()) {
        return std::unexpected(wr.error());
    }

    StoredChunkInfo info;
    info.digest = digest;
    info.raw_size = raw_size;
    info.stored_size = encoded_frame.size();
    info.flags = flags;
    info.already_existed = false;
    return info;
}

Result<StoredChunkInfo> ChunkStore::put_chunk(
    const Digest& digest,
    std::span<const std::uint8_t> plaintext) {
    if (exists(digest)) {
        std::error_code ec;
        const auto fsize = std::filesystem::file_size(chunk_path(digest), ec);
        StoredChunkInfo info;
        info.digest = digest;
        info.raw_size = plaintext.size();
        info.stored_size = ec ? 0ULL : fsize;
        info.already_existed = true;
        return info;
    }

    std::uint8_t flags = 0;
    auto frame = encode_chunk_frame(digest, plaintext, flags);
    if (!frame.has_value()) {
        return std::unexpected(frame.error());
    }
    return put_encoded_frame(digest, plaintext.size(), flags, *frame);
}

Result<std::vector<std::uint8_t>> ChunkStore::get_chunk(
    const Digest& digest,
    bool verify_hash) const {
    const auto path = chunk_path(digest);
    auto raw_frame = platform::read_file_bytes(path);
    if (!raw_frame.has_value()) {
        if (raw_frame.error().code == ErrorCode::IoError && !exists(digest)) {
            return fail(ErrorCode::NotFound, "Chunk file missing from storage", platform::path_to_utf8(path));
        }
        return std::unexpected(raw_frame.error());
    }

    auto parsed = ChunkFrame::parse(*raw_frame);
    if (!parsed.has_value()) {
        return std::unexpected(parsed.error());
    }

    if (parsed->header.plaintext_digest != digest) {
        return fail(
            ErrorCode::HashMismatch,
            "Chunk frame header digest mismatch",
            digest_to_hex(digest));
    }

    std::vector<std::uint8_t> decrypted_buf;
    std::span<const std::uint8_t> payload = parsed->payload;

    if ((parsed->header.flags & kChunkFlagEncryptedXChaCha) != 0U) {
        if (!cipher_) {
            return fail(
                ErrorCode::PassphraseRequired,
                "Chunk is encrypted but vault cipher is locked");
        }
        auto dec = cipher_->decrypt(
            payload,
            std::span<const std::uint8_t>(parsed->raw_header.data(), 56),
            parsed->header.nonce);
        if (!dec.has_value()) {
            return std::unexpected(dec.error());
        }
        decrypted_buf = std::move(*dec);
        payload = decrypted_buf;
    }

    std::vector<std::uint8_t> out;
    if ((parsed->header.flags & kChunkFlagCompressedZstd) != 0U) {
        if (!compressor_) {
            return fail(
                ErrorCode::CompressionError,
                "Chunk is Zstd-compressed but no decompressor is configured");
        }
        auto decomp = compressor_->decompress(payload, parsed->header.plaintext_size);
        if (!decomp.has_value()) {
            return std::unexpected(decomp.error());
        }
        out = std::move(*decomp);
    } else {
        out.assign(payload.begin(), payload.end());
    }

    if (out.size() != parsed->header.plaintext_size) {
        return fail(
            ErrorCode::CorruptedData,
            "Decoded chunk size does not match frame header",
            digest_to_hex(digest));
    }

    if (verify_hash && !Blake3Hasher::verify_bytes(out, digest)) {
        return fail(
            ErrorCode::HashMismatch,
            "Chunk BLAKE3 digest verification failed (possible bitrot or tampering)",
            digest_to_hex(digest));
    }

    return out;
}

VoidResult ChunkStore::verify_chunk(const Digest& digest) const {
    auto res = get_chunk(digest, true);
    if (!res.has_value()) {
        return std::unexpected(res.error());
    }
    return {};
}

VoidResult ChunkStore::remove_chunk(const Digest& digest) const {
    std::error_code ec;
    const auto path = chunk_path(digest);
    if (!std::filesystem::exists(path, ec)) {
        return {};
    }
    if (!std::filesystem::remove(path, ec)) {
        return fail(ErrorCode::IoError, ec.message(), platform::path_to_utf8(path));
    }
    return {};
}

Result<std::vector<Digest>> ChunkStore::list_physical_chunks() const {
    std::vector<Digest> out;
    std::error_code ec;
    if (!std::filesystem::exists(chunks_dir_, ec)) {
        return out;
    }

    for (std::filesystem::recursive_directory_iterator it(chunks_dir_, ec), end;
         it != end && !ec;
         it.increment(ec)) {
        if (!it->is_regular_file(ec)) {
            continue;
        }
        const auto& p = it->path();
        if (p.extension() != ".cvc") {
            continue;
        }
        const auto stem = platform::path_to_utf8(p.stem());
        const auto d = hex_to_digest(stem);
        if (d.has_value()) {
            out.push_back(*d);
        }
    }
    if (ec) {
        return fail(ErrorCode::IoError, ec.message(), platform::path_to_utf8(chunks_dir_));
    }
    return out;
}

Result<std::uint64_t> ChunkStore::purge_temp_files() const {
    std::uint64_t removed = 0;
    std::error_code ec;
    if (!std::filesystem::exists(temp_dir_, ec)) {
        return 0;
    }
    for (std::filesystem::directory_iterator it(temp_dir_, ec), end;
         it != end && !ec;
         it.increment(ec)) {
        if (it->is_regular_file(ec)) {
            if (std::filesystem::remove(it->path(), ec)) {
                ++removed;
            }
        }
    }
    return removed;
}

}  // namespace chronovault
