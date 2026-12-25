# Crash Recovery & Journaling Design

ChronoVault guarantees that unexpected termination (`SIGKILL`, power failure, OS crash) during a backup, delete, or garbage-collection run **never corrupts previously committed snapshots**.

## Durability Invariants

1. **Immutable Chunk Files:** Physical `.cvc` chunks are always written to `<vault>/tmp/<unique>.tmp`, flushed to disk (`FlushFileBuffers` / `fsync`), and atomically moved into `<vault>/chunks/<aa>/<bb>/<hash>.cvc`. Existing valid chunks are never modified in place.
2. **Two-Phase Snapshot Commit:**
   - Phase A: Journal row created (`status = 'IN_PROGRESS'`), snapshot row created (`status = 'STAGING'`).
   - Phase B: Chunks are ingested and staged. Previously committed snapshots and `chunks.ref_count` remain untouched during streaming.
   - Phase C: Inside one SQLite `IMMEDIATE` transaction (`PRAGMA journal_mode = WAL`, `PRAGMA synchronous = FULL`), file entries and `file_chunks` rows are finalized, `chunks.ref_count` is updated atomically, `snapshots.status` flips to `'COMMITTED'`, and `operations_journal.status` flips to `'COMMITTED'`.
3. **Startup Recovery (`RecoveryEngine`):**
   - Purges leftover `.tmp` files in `<vault>/tmp/`.
   - Detects any `operations_journal` rows still `'IN_PROGRESS'` or `snapshots` still `'STAGING'`.
   - Rolls back incomplete staging snapshot metadata and marks journal entries `'ROLLED_BACK'`.
   - Recomputes and verifies `chunks.ref_count == COUNT(file_chunks for COMMITTED snapshots)`.
   - Identifies orphaned `.cvc` files on disk with zero committed references so they can be safely reclaimed.
