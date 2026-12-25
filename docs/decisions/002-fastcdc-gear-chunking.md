# ADR 002: FastCDC Gear-Hash Content-Defined Chunking

- **Status:** Accepted
- **Date:** 2026-12-25

## Context

Fixed-size chunking suffers from the boundary-shift problem: inserting a single byte near the beginning of a file invalidates every downstream chunk, destroying deduplication on edited binaries, archives, and logs.

## Decision

Implement **FastCDC** (Gear rolling hash with normalized two-threshold masks `mask_s` and `mask_l`) using a deterministic compile-time 256-entry 64-bit SplitMix64 table and a bounded streaming ring buffer.

## Rationale

- Gear hashing requires only one shift, table lookup, and addition per byte (several GB/s per core), far faster than polynomial Rabin fingerprinting.
- Normalized chunking tightens the distribution around `avg_size` (default 64 KiB, bounded by `[16 KiB, 256 KiB]`).
- Streaming in ~1 MiB windows guarantees bounded memory usage even on multi-gigabyte files while producing identical boundaries to in-memory chunking.
