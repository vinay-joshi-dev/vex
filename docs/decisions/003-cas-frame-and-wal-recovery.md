# ADR 003: Authenticated Chunk Frames & WAL Two-Phase Snapshot Commits

- **Status:** Accepted
- **Date:** 2026-12-25

## Context

Content-addressable storage must detect silent bitrot or partial writes on disk and ensure that a crash mid-backup never corrupts reference counts or previously committed snapshots.

## Decision

1. Wrap every physical chunk file in an 80-byte `"CVC1"` binary frame containing plaintext length, stored length, BLAKE3 digest, flags, and AEAD nonce, written exclusively via temp-file + OS flush + atomic rename.
2. Back metadata in SQLite 3 WAL mode (`synchronous = FULL`, `foreign_keys = ON`) with a two-phase `STAGING` -> `COMMITTED` snapshot lifecycle and an `operations_journal` table.

## Rationale

- Chunk frame validation detects truncation, bitrot, and decompression-bomb headers before allocating decompression buffers.
- Reference counts in `chunks` are incremented only when a snapshot commits inside an atomic SQLite transaction, leaving prior snapshots untouched on crash.
