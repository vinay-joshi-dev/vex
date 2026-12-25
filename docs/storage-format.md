# ChronoVault Storage Format

## Vault Directory Layout

```text
<vault_root>/
├── vault.json          # Vault metadata, chunking/compression config, wrapped key envelope
├── vault.db            # SQLite 3 database (WAL mode)
├── vault.db-wal        # SQLite Write-Ahead Log
├── vault.db-shm        # SQLite shared-memory index
├── vault.lock          # Advisory exclusive lock file during mutating operations
├── chunks/
│   └── <aa>/<bb>/<64-hex-blake3>.cvc
├── tmp/                # Staging area for atomic write-then-rename
└── logs/
    └── chronovault.log
```

## Chunk Frame Binary Format (`.cvc`)

Every physical chunk stored under `chunks/` uses a fixed 72-byte little-endian header followed by payload bytes (plus a 16-byte Poly1305 tag when encrypted).

| Offset | Size | Field | Description |
| --- | --- | --- | --- |
| `0` | 4 | `magic` | ASCII `"CVC1"` |
| `4` | 1 | `version` | Format version (`1`) |
| `5` | 1 | `flags` | Bit 0: Zstd compressed; Bit 1: XChaCha20-Poly1305 encrypted |
| `6` | 2 | `reserved` | Must be `0` |
| `8` | 8 | `plaintext_size` | Uncompressed plaintext byte length (`uint64_t` LE) |
| `16` | 8 | `stored_size` | Payload byte length after header (excluding AEAD tag if encrypted) |
| `24` | 32 | `plaintext_digest` | 256-bit BLAKE3 digest of original plaintext chunk |
| `56` | 24 | `nonce` | 24-byte XChaCha20-Poly1305 nonce (all zero if unencrypted) |
| `80` | `N` | `payload` | Raw or Zstd bytes; if encrypted, `ciphertext + 16-byte Poly1305 tag` |

*Note:* The entire 80-byte header is passed as **Associated Data (AD)** to `crypto_aead_xchacha20poly1305_ietf_encrypt`, preventing header tampering, size spoofing, or chunk-swapping attacks.

## Merkle Tree Representation

- **Empty File:** `BLAKE3("CV:EMPTY_FILE")`
- **Chunk Leaf:** `BLAKE3("CV:CHUNK_LEAF:" || index_le64 || chunk_digest_32 || size_le64)`
- **Internal File Node:** `BLAKE3("CV:NODE:" || left_32 || right_32)` (odd leaf promoted or paired cleanly)
- **Directory Node:** Sorted by normalized UTF-8 entry name; `BLAKE3("CV:DIR:" || entry_count_le64 || [type || name_len_le32 || name || meta_hash_32 || child_root_32]...)`
- **Snapshot Root:** `BLAKE3("CV:SNAPSHOT_ROOT:" || schema_ver_le32 || timestamp_le64 || root_dir_merkle_32)`
