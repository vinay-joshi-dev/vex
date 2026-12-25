# ChronoVault

<img width="1366" height="840" alt="chronovault_preview" src="https://github.com/user-attachments/assets/20b22303-0fa1-4512-a127-376fadfede1b" />


**ChronoVault** is a local-first, content-addressed, versioned backup and snapshot storage engine written in modern **C++23**. It combines FastCDC content-defined chunking, BLAKE3 cryptographic hashing, Zstandard compression, optional libsodium authenticated encryption, Merkle-tree integrity verification, SQLite WAL transactional metadata, and crash-safe operation journaling — exposed through both a deterministic CLI (`chronovault`) and a native Qt 6 Widgets desktop engineering workbench.

Everything runs **100% locally** with zero cloud accounts, subscriptions, or external services.

## Core Capabilities

- **Content-Defined Chunking (FastCDC):** Streaming Gear-hash rolling CDC with configurable min/avg/max bounds and normalized boundary masks; never loads entire large files into memory.
- **Cryptographic Content Addressing (BLAKE3):** Parallel streaming 256-bit BLAKE3 digests for deduplication, integrity verification, and Merkle trees.
- **Content-Addressable Storage & Deduplication:** Physical storage once per unique chunk, exact reference counting tied to committed snapshot chunk mappings, and safe mark/sweep garbage collection.
- **Immutable Snapshots & Diffing:** Full and incremental snapshots with directory hierarchy preservation, historical file version tracking, and structural snapshot comparison.
- **Merkle Integrity Engine:** Domain-separated BLAKE3 Merkle trees at chunk, file, directory, and snapshot root levels to localize corruption or bitrot.
- **Zstandard Compression:** Streaming/bounded per-chunk compression with automatic incompressible-data bypass and strict decompression-limit enforcement.
- **Optional Authenticated Encryption (libsodium):** Argon2id key derivation (`crypto_pwhash`) wrapping a 256-bit master key for `XChaCha20-Poly1305` chunk framing with header authentication (AEAD AD).
- **Crash Recovery & Operation Journaling:** SQLite WAL ACID transactions + `STAGING` -> `COMMITTED` two-phase snapshot commits + startup detection and rollback of interrupted operations and orphaned files.
- **Bounded Producer-Consumer Pipeline:** Multi-stage concurrent ingestion with bounded queues, byte-budget backpressure, cooperative cancellation (`std::stop_token`), and structured progress reporting.

## Documentation

- [Architecture Overview](docs/architecture.md)
- [Storage Format Specification](docs/storage-format.md)
- [Crash Recovery & Journaling Design](docs/recovery-design.md)
- [Security & Encryption Model](docs/security-model.md)
- [Concurrency & Performance](docs/performance.md)
- [Build, Test & Benchmark Guide](docs/build-and-test.md)
- [ADR 001: Qt 6 Widgets over Qt Quick](docs/decisions/001-qt-widgets-over-qml.md)

## Quick Build (Core + Tests)

```bash
cmake --preset windows-mingw-core
cmake --build --preset windows-mingw-core
ctest --preset windows-mingw-core
```

See [docs/build-and-test.md](docs/build-and-test.md) for Windows Desktop (Qt 6) and Linux (`ASan`/`UBSan`) presets.
