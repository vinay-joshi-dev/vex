#pragma once

#include "chronovault/common/Error.hpp"
#include "chronovault/common/Logger.hpp"
#include "chronovault/common/Types.hpp"
#include "chronovault/storage/ChunkFrame.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

namespace chronovault {

class ICompressor {
public:
    virtual ~ICompressor() = default;
    [[nodiscard]] virtual Result<std::vector<std::uint8_t>> compress(
        std::span<const std::uint8_t> input) const = 0;
    [[nodiscard]] virtual Result<std::vector<std::uint8_t>> decompress(
        std::span<const std::uint8_t> compressed,
        std::uint64_t expected_raw_size) const = 0;
};

class IAeadCipher {
public:
    virtual ~IAeadCipher() = default;
    [[nodiscard]] virtual std::size_t tag_bytes() const noexcept = 0;
    [[nodiscard]] virtual Result<std::vector<std::uint8_t>> encrypt(
        std::span<const std::uint8_t> plaintext,
        std::span<const std::uint8_t> aad,
        std::span<std::uint8_t, kChunkNonceSize> nonce_out) const = 0;
    [[nodiscard]] virtual Result<std::vector<std::uint8_t>> decrypt(
        std::span<const std::uint8_t> ciphertext,
        std::span<const std::uint8_t> aad,
        std::span<const std::uint8_t, kChunkNonceSize> nonce) const = 0;
};

struct StoredChunkInfo {
    Digest digest{};
    std::uint64_t raw_size{0};
    std::uint64_t stored_size{0};  // total file size on disk
    std::uint8_t flags{0};
    bool already_existed{false};
};

class ChunkStore {
public:
    ChunkStore(
        std::filesystem::path vault_root,
        std::shared_ptr<Logger> logger = nullptr,
        std::shared_ptr<ICompressor> compressor = nullptr,
        std::shared_ptr<IAeadCipher> cipher = nullptr);

    void set_compressor(std::shared_ptr<ICompressor> compressor);
    void set_cipher(std::shared_ptr<IAeadCipher> cipher);

    [[nodiscard]] std::filesystem::path chunk_path(const Digest& digest) const;
    [[nodiscard]] const std::filesystem::path& chunks_dir() const noexcept { return chunks_dir_; }
    [[nodiscard]] const std::filesystem::path& temp_dir() const noexcept { return temp_dir_; }

    [[nodiscard]] bool exists(const Digest& digest) const noexcept;

    [[nodiscard]] Result<StoredChunkInfo> put_chunk(
        const Digest& digest,
        std::span<const std::uint8_t> plaintext);

    // Encodes (compress + encrypt) without writing to disk yet (for parallel worker stage).
    [[nodiscard]] Result<std::vector<std::uint8_t>> encode_chunk_frame(
        const Digest& digest,
        std::span<const std::uint8_t> plaintext,
        std::uint8_t& flags_out) const;

    // Writes a pre-encoded chunk frame atomically to CAS.
    [[nodiscard]] Result<StoredChunkInfo> put_encoded_frame(
        const Digest& digest,
        std::uint64_t raw_size,
        std::uint8_t flags,
        std::span<const std::uint8_t> encoded_frame);

    [[nodiscard]] Result<std::vector<std::uint8_t>> get_chunk(
        const Digest& digest,
        bool verify_hash = true) const;

    [[nodiscard]] VoidResult verify_chunk(const Digest& digest) const;
    [[nodiscard]] VoidResult remove_chunk(const Digest& digest) const;

    [[nodiscard]] Result<std::vector<Digest>> list_physical_chunks() const;
    [[nodiscard]] Result<std::uint64_t> purge_temp_files() const;

private:
    std::filesystem::path vault_root_;
    std::filesystem::path chunks_dir_;
    std::filesystem::path temp_dir_;
    std::shared_ptr<Logger> logger_;
    std::shared_ptr<ICompressor> compressor_;
    std::shared_ptr<IAeadCipher> cipher_;
};

}  // namespace chronovault
