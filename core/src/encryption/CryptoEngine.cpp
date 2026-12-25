#include "chronovault/encryption/CryptoEngine.hpp"

#include <sodium.h>

#include <algorithm>
#include <cstring>
#include <mutex>

namespace chronovault {
namespace {

struct SecureKeyArray {
    std::array<std::uint8_t, kMasterKeySize> data{};
    ~SecureKeyArray() { sodium_memzero(data.data(), data.size()); }
};

std::string bytes_to_hex(std::span<const std::uint8_t> b) {
    return to_hex(b);
}

bool hex_to_bytes(std::string_view hex, std::vector<std::uint8_t>& out) {
    if (hex.size() % 2 != 0) return false;
    auto nib = [](char c) noexcept -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    out.resize(hex.size() / 2);
    for (std::size_t i = 0; i < out.size(); ++i) {
        const int hi = nib(hex[2 * i]);
        const int lo = nib(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    return true;
}

VoidResult derive_kek(
    std::string_view passphrase,
    std::span<const std::uint8_t, kKdfSaltSize> salt,
    std::uint64_t opslimit,
    std::uint64_t memlimit,
    SecureKeyArray& kek_out) {
    if (passphrase.empty()) {
        return fail(ErrorCode::InvalidArgument, "Passphrase cannot be empty");
    }
    const int rc = crypto_pwhash(
        kek_out.data.data(),
        kek_out.data.size(),
        passphrase.data(),
        passphrase.size(),
        salt.data(),
        opslimit,
        static_cast<std::size_t>(memlimit),
        crypto_pwhash_ALG_ARGON2ID13);
    if (rc != 0) {
        return fail(ErrorCode::CryptoError, "Argon2id key derivation failed (insufficient memory or invalid parameters)");
    }
    return {};
}

Result<KeyEnvelope> wrap_key_with_passphrase(
    const MasterKey& master_key,
    std::string_view passphrase,
    bool interactive_kdf) {
    if (auto init = KeyManager::ensure_initialized(); !init.has_value()) {
        return std::unexpected(init.error());
    }

    KeyEnvelope env;
    env.version = 1;
    env.kdf = "argon2id";
    env.opslimit = interactive_kdf ? crypto_pwhash_OPSLIMIT_INTERACTIVE : crypto_pwhash_OPSLIMIT_MODERATE;
    env.memlimit = interactive_kdf ? crypto_pwhash_MEMLIMIT_INTERACTIVE : crypto_pwhash_MEMLIMIT_MODERATE;

    randombytes_buf(env.salt.data(), env.salt.size());
    randombytes_buf(env.nonce.data(), env.nonce.size());

    SecureKeyArray kek;
    if (auto r = derive_kek(passphrase, env.salt, env.opslimit, env.memlimit, kek); !r.has_value()) {
        return std::unexpected(r.error());
    }

    env.wrapped_master_key.resize(kMasterKeySize + crypto_aead_xchacha20poly1305_ietf_ABYTES);
    unsigned long long ct_len = 0;
    const std::string_view aad = "ChronoVault:MasterKeyWrap:v1";
    const int rc = crypto_aead_xchacha20poly1305_ietf_encrypt(
        env.wrapped_master_key.data(),
        &ct_len,
        master_key.bytes().data(),
        kMasterKeySize,
        reinterpret_cast<const unsigned char*>(aad.data()),
        aad.size(),
        nullptr,
        env.nonce.data(),
        kek.data.data());
    if (rc != 0) {
        return fail(ErrorCode::CryptoError, "Failed to wrap master key");
    }
    env.wrapped_master_key.resize(static_cast<std::size_t>(ct_len));
    return env;
}

}  // namespace

MasterKey::MasterKey(std::span<const std::uint8_t, kMasterKeySize> bytes) noexcept {
    std::copy(bytes.begin(), bytes.end(), key_.begin());
}

MasterKey::~MasterKey() {
    sodium_memzero(key_.data(), key_.size());
}

MasterKey::MasterKey(MasterKey&& other) noexcept : key_(other.key_) {
    sodium_memzero(other.key_.data(), other.key_.size());
}

MasterKey& MasterKey::operator=(MasterKey&& other) noexcept {
    if (this != &other) {
        sodium_memzero(key_.data(), key_.size());
        key_ = other.key_;
        sodium_memzero(other.key_.data(), other.key_.size());
    }
    return *this;
}

MasterKey MasterKey::clone() const noexcept {
    return MasterKey(std::span<const std::uint8_t, kMasterKeySize>{key_});
}

nlohmann::json KeyEnvelope::to_json() const {
    return nlohmann::json{
        {"version", version},
        {"kdf", kdf},
        {"salt", bytes_to_hex(salt)},
        {"opslimit", opslimit},
        {"memlimit", memlimit},
        {"nonce", bytes_to_hex(nonce)},
        {"wrapped_master_key", bytes_to_hex(wrapped_master_key)},
    };
}

Result<KeyEnvelope> KeyEnvelope::from_json(const nlohmann::json& j) {
    if (!j.is_object()) {
        return fail(ErrorCode::CorruptedData, "Key envelope is not a JSON object");
    }
    KeyEnvelope env;
    env.version = j.value("version", 0U);
    env.kdf = j.value("kdf", std::string{});
    env.opslimit = j.value("opslimit", 0ULL);
    env.memlimit = j.value("memlimit", 0ULL);

    if (env.version != 1 || env.kdf != "argon2id" || env.opslimit == 0 || env.memlimit == 0) {
        return fail(ErrorCode::CorruptedData, "Unsupported key envelope metadata");
    }

    std::vector<std::uint8_t> tmp;
    if (!hex_to_bytes(j.value("salt", std::string{}), tmp) || tmp.size() != kKdfSaltSize) {
        return fail(ErrorCode::CorruptedData, "Invalid key envelope salt");
    }
    std::copy(tmp.begin(), tmp.end(), env.salt.begin());

    if (!hex_to_bytes(j.value("nonce", std::string{}), tmp) || tmp.size() != kChunkNonceSize) {
        return fail(ErrorCode::CorruptedData, "Invalid key envelope nonce");
    }
    std::copy(tmp.begin(), tmp.end(), env.nonce.begin());

    if (!hex_to_bytes(j.value("wrapped_master_key", std::string{}), env.wrapped_master_key) ||
        env.wrapped_master_key.size() != kMasterKeySize + crypto_aead_xchacha20poly1305_ietf_ABYTES) {
        return fail(ErrorCode::CorruptedData, "Invalid wrapped master key length");
    }

    return env;
}

VoidResult KeyManager::ensure_initialized() {
    static std::once_flag once;
    static int init_rc = -1;
    std::call_once(once, []() { init_rc = sodium_init(); });
    if (init_rc < 0) {
        return fail(ErrorCode::CryptoError, "sodium_init() failed");
    }
    return {};
}

Result<std::pair<MasterKey, KeyEnvelope>> KeyManager::create_vault_key(
    std::string_view passphrase,
    bool interactive_kdf) {
    if (auto init = ensure_initialized(); !init.has_value()) {
        return std::unexpected(init.error());
    }
    std::array<std::uint8_t, kMasterKeySize> raw{};
    randombytes_buf(raw.data(), raw.size());
    MasterKey mk{std::span<const std::uint8_t, kMasterKeySize>{raw}};
    sodium_memzero(raw.data(), raw.size());

    auto env = wrap_key_with_passphrase(mk, passphrase, interactive_kdf);
    if (!env.has_value()) {
        return std::unexpected(env.error());
    }
    return std::make_pair(std::move(mk), std::move(*env));
}

Result<MasterKey> KeyManager::unlock_vault_key(
    std::string_view passphrase,
    const KeyEnvelope& envelope) {
    if (auto init = ensure_initialized(); !init.has_value()) {
        return std::unexpected(init.error());
    }
    if (envelope.kdf != "argon2id") {
        return fail(ErrorCode::CryptoError, "Unsupported KDF in key envelope");
    }

    SecureKeyArray kek;
    if (auto r = derive_kek(passphrase, envelope.salt, envelope.opslimit, envelope.memlimit, kek);
        !r.has_value()) {
        return std::unexpected(r.error());
    }

    std::array<std::uint8_t, kMasterKeySize> raw{};
    unsigned long long pt_len = 0;
    const std::string_view aad = "ChronoVault:MasterKeyWrap:v1";
    const int rc = crypto_aead_xchacha20poly1305_ietf_decrypt(
        raw.data(),
        &pt_len,
        nullptr,
        envelope.wrapped_master_key.data(),
        envelope.wrapped_master_key.size(),
        reinterpret_cast<const unsigned char*>(aad.data()),
        aad.size(),
        envelope.nonce.data(),
        kek.data.data());
    if (rc != 0 || pt_len != kMasterKeySize) {
        sodium_memzero(raw.data(), raw.size());
        return fail(ErrorCode::AuthenticationFailed, "Invalid vault passphrase or corrupted key envelope");
    }

    MasterKey mk{std::span<const std::uint8_t, kMasterKeySize>{raw}};
    sodium_memzero(raw.data(), raw.size());
    return mk;
}

Result<KeyEnvelope> KeyManager::rotate_passphrase(
    const MasterKey& master_key,
    std::string_view new_passphrase,
    bool interactive_kdf) {
    return wrap_key_with_passphrase(master_key, new_passphrase, interactive_kdf);
}

Result<SodiumAeadCipher> SodiumAeadCipher::create(MasterKey master_key) {
    if (auto init = KeyManager::ensure_initialized(); !init.has_value()) {
        return std::unexpected(init.error());
    }
    return SodiumAeadCipher(std::move(master_key));
}

SodiumAeadCipher::SodiumAeadCipher(MasterKey master_key) noexcept
    : master_key_(std::move(master_key)) {}

std::size_t SodiumAeadCipher::tag_bytes() const noexcept {
    return crypto_aead_xchacha20poly1305_ietf_ABYTES;
}

Result<std::vector<std::uint8_t>> SodiumAeadCipher::encrypt(
    std::span<const std::uint8_t> plaintext,
    std::span<const std::uint8_t> aad,
    std::span<std::uint8_t, kChunkNonceSize> nonce_out) const {
    randombytes_buf(nonce_out.data(), nonce_out.size());

    std::vector<std::uint8_t> out(plaintext.size() + crypto_aead_xchacha20poly1305_ietf_ABYTES);
    unsigned long long ct_len = 0;
    const int rc = crypto_aead_xchacha20poly1305_ietf_encrypt(
        out.data(),
        &ct_len,
        plaintext.data(),
        plaintext.size(),
        aad.data(),
        aad.size(),
        nullptr,
        nonce_out.data(),
        master_key_.bytes().data());
    if (rc != 0) {
        return fail(ErrorCode::CryptoError, "XChaCha20-Poly1305 encryption failed");
    }
    out.resize(static_cast<std::size_t>(ct_len));
    return out;
}

Result<std::vector<std::uint8_t>> SodiumAeadCipher::decrypt(
    std::span<const std::uint8_t> ciphertext,
    std::span<const std::uint8_t> aad,
    std::span<const std::uint8_t, kChunkNonceSize> nonce) const {
    if (ciphertext.size() < crypto_aead_xchacha20poly1305_ietf_ABYTES) {
        return fail(ErrorCode::AuthenticationFailed, "Encrypted chunk payload truncated");
    }

    std::vector<std::uint8_t> out(ciphertext.size() - crypto_aead_xchacha20poly1305_ietf_ABYTES);
    unsigned long long pt_len = 0;
    const int rc = crypto_aead_xchacha20poly1305_ietf_decrypt(
        out.data(),
        &pt_len,
        nullptr,
        ciphertext.data(),
        ciphertext.size(),
        aad.data(),
        aad.size(),
        nonce.data(),
        master_key_.bytes().data());
    if (rc != 0) {
        return fail(
            ErrorCode::AuthenticationFailed,
            "Chunk AEAD authentication failed (wrong key or tampered ciphertext/header)");
    }
    out.resize(static_cast<std::size_t>(pt_len));
    return out;
}

}  // namespace chronovault
