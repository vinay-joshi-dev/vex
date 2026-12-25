# Security & Encryption Model

ChronoVault provides optional local vault encryption using **libsodium**. No proprietary cryptography is implemented.

## Cryptographic Primitives

- **Key Derivation:** `crypto_pwhash` (`Argon2id` v1.3, interactive/moderate cost parameters persisted in `vault.json` alongside a 16-byte random salt).
- **Chunk AEAD:** `crypto_aead_xchacha20poly1305_ietf_encrypt` / `decrypt` with a 256-bit Master Key and fresh 192-bit random nonce per chunk.
- **Content Hashing:** `BLAKE3` (256-bit) over plaintext chunk content.

## Key Wrapping & Lifecycle

1. At vault initialization with encryption enabled, ChronoVault generates a random 256-bit **Master Key** (`randombytes_buf`) and a random 128-bit **Argon2id Salt**.
2. The user's passphrase derives a Key Encryption Key (**KEK**) via Argon2id.
3. The Master Key is encrypted with the KEK using `XChaCha20-Poly1305` and stored as a wrapped envelope in `vault.json`.
4. The plaintext passphrase is **never** written to disk, SQLite, or logs, and temporary key buffers are wiped via `sodium_memzero` on destruction.

## Documented Limitations

- **No Password Recovery:** If the passphrase is forgotten or lost, there is no backdoor, escrow, or recovery key unless the user backs up the passphrase externally. Encrypted chunks cannot be recovered.
- **Metadata Leakage:** In the current architecture, chunk hashes and file/directory metadata inside `vault.db` allow deduplication and instant structural browsing without decrypting chunk bodies; filenames and directory structure in `vault.db` are not encrypted unless full-DB encryption (e.g. SQLCipher) is added in a future release.
- **Same-Content Confirmation:** Because deduplication keys on `BLAKE3(plaintext)`, an attacker with read access to `vault.db` and knowledge of a known plaintext file can test whether that exact chunk hash exists in the vault.
