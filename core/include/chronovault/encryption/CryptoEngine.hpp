#pragma once

#include "chronovault/common/Error.hpp"
#include "chronovault/common/Types.hpp"
#include "chronovault/storage/ChunkStore.hpp"

#include <array>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace chronovault {

inline constexpr std::size_t kMasterKeySize = 32;
inline constexpr std::size_t kKdfSaltSize = 16;

class MasterKey {
public:
    MasterKey() = default;
    explicit MasterKey(std::span<const std::uint8_t, kMasterKeySize> bytes) noexcept;
    ~MasterKey();

    MasterKey(const MasterKey&) = delete;
    MasterKey& operator=(const MasterKey&) = delete;
    MasterKey(MasterKey&& other) noexcept;
    MasterKey& operator=(MasterKey&& other) noexcept;

    [[nodiscard]] MasterKey clone() const noexcept;
    [[nodiscard]] std::span<const std::uint8_t, kMasterKeySize> bytes() const noexcept {
        return key_;
    }

private:
    std::array<std::uint8_t, kMasterKeySize> key_{};
};

struct KeyEnvelope {
    std::uint32_t version{1};
    std::string kdf{"argon2id"};
    std::array<std::uint8_t, kKdfSaltSize> salt{};
    std::uint64_t opslimit{0};
    std::uint64_t memlimit{0};
    std::array<std::uint8_t, kChunkNonceSize> nonce{};
    std::vector<std::uint8_t> wrapped_master_key;

    [[nodiscard]] nlohmann::json to_json() const;
    [[nodiscard]] static Result<KeyEnvelope> from_json(const nlohmann::json& j);
};

class KeyManager {
public:
    [[nodiscard]] static VoidResult ensure_initialized();

    [[nodiscard]] static Result<std::pair<MasterKey, KeyEnvelope>> create_vault_key(
        std::string_view passphrase,
        bool interactive_kdf = false);

    [[nodiscard]] static Result<MasterKey> unlock_vault_key(
        std::string_view passphrase,
        const KeyEnvelope& envelope);

    [[nodiscard]] static Result<KeyEnvelope> rotate_passphrase(
        const MasterKey& master_key,
        std::string_view new_passphrase,
        bool interactive_kdf = false);
};

class SodiumAeadCipher final : public IAeadCipher {
public:
    [[nodiscard]] static Result<SodiumAeadCipher> create(MasterKey master_key);

    [[nodiscard]] std::size_t tag_bytes() const noexcept override;

    [[nodiscard]] Result<std::vector<std::uint8_t>> encrypt(
        std::span<const std::uint8_t> plaintext,
        std::span<const std::uint8_t> aad,
        std::span<std::uint8_t, kChunkNonceSize> nonce_out) const override;

    [[nodiscard]] Result<std::vector<std::uint8_t>> decrypt(
        std::span<const std::uint8_t> ciphertext,
        std::span<const std::uint8_t> aad,
        std::span<const std::uint8_t, kChunkNonceSize> nonce) const override;

private:
    explicit SodiumAeadCipher(MasterKey master_key) noexcept;
    MasterKey master_key_;
};

}  // namespace chronovault
