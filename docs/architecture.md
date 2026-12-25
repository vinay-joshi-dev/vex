# ChronoVault Architecture

ChronoVault is structured as a strict layered systems architecture with acyclic dependencies and explicit ownership boundaries.

## Layer Dependency Diagram

```mermaid
flowchart TD
    APP["app / desktop (Qt 6 Widgets UI)"] --> CTRL["desktop/controllers (VaultController)"]
    CLI["cli (chronovault CLI)"] --> CORE
    CTRL --> CORE["core (Storage, CDC, Hashing, Merkle, Recovery, Restore, Pipeline)"]
    CORE --> DB["database (SQLite Repositories, Migrations, Transactions)"]
    CORE --> PLAT["core/platform (Win32 / POSIX Atomic I/O, Locks, UTF-8)"]
```

## Architectural Rules

1. **Zero Qt dependency in engine/DB:** `core/` and `database/` compile and pass full unit, integration, recovery, stress, and benchmark suites without Qt installed.
2. **UI isolation:** `desktop/` views and `QAbstractItemModel` adapters communicate exclusively through `VaultController` and never touch SQLite connections or chunk files directly.
3. **Repository-gated persistence:** All SQLite queries go through typed repository classes (`VaultRepository`, `SourceRepository`, `ChunkRepository`, `SnapshotRepository`, `JournalRepository`) inside explicit RAII `Transaction` objects.
4. **Explicit error values:** Expected operational failures (disk full, permission denied, corrupted chunk, locked vault, cancelled job) propagate via `chronovault::Result<T>` (`std::expected<T, Error>`).
5. **No hidden global state:** Logging (`Logger`), configuration, key material (`KeyManager`), and cancellation (`std::stop_token`) are injected explicitly.

## Module Breakdown

| Module | Responsibility |
| --- | --- |
| `core/common` | `Error`/`Result`, `Digest`, `VaultSettings`, thread-safe structured `Logger` |
| `core/platform` | UTF-8 <-> UTF-16 path mapping, `atomic_write_file`, `AdvisoryFileLock`, OS timestamps |
| `core/filesystem` | Recursive directory traversal, glob/path exclusions, symlink policy, stat metadata |
| `core/chunking` | Streaming FastCDC Gear-hash chunker |
| `core/hashing` | Streaming BLAKE3 hasher and domain-separated hashing helpers |
| `core/compression` | Zstandard compression/decompression with bounded decompression guard |
| `core/encryption` | libsodium Argon2id key wrapping + XChaCha20-Poly1305 AEAD framing |
| `core/storage` | Content-addressed chunk store (`<vault>/chunks/aa/bb/<hex>.cvc`) |
| `core/deduplication` | Duplicate chunk elimination, batch existence checks, dedup accounting |
| `core/merkle` | File, directory, and snapshot BLAKE3 Merkle trees & verification reports |
| `core/snapshots` | Immutable snapshots, incremental parent diffing, snapshot comparison, GC |
| `core/recovery` | Operation journal verification, staging rollback, orphan & refcount repair |
| `core/restoration` | File, directory, and full snapshot restore with conflict policies & verification |
| `core/concurrency` | Bounded byte-budget queues, worker stages, backpressure, `BackupPipeline` |
| `database` | SQLite 3 WAL engine, versioned SQL migrations, RAII transactions, repositories |
