# Concurrency & Performance Architecture

## Producer-Consumer Backup Pipeline

```mermaid
flowchart LR
    S["FileScanner"] -->|BoundedQueue| C["Chunker + BLAKE3 Workers"]
    C -->|DedupCoordinator| P["Zstd + AEAD Workers"]
    P -->|BoundedQueue| W["StorageWriter (CAS Atomic Write)"]
    W -->|Single WAL Tx| DB["SQLite Repository Commit"]
```

## Backpressure & Memory Bounds

- Every inter-stage `BoundedQueue<T>` enforces both a maximum item count (`256`) and a **maximum byte budget** (`32 MiB`) so scanning multi-gigabyte files cannot exhaust RAM.
- File chunking streams files in `1 MiB` read windows through FastCDC (`min=16 KiB`, `avg=64 KiB`, `max=256 KiB` by default).
- Deduplication maintains a 16-way sharded `DedupCoordinator` hash index seeded from `chunks`, preventing duplicate chunks from entering Zstd/AEAD/disk I/O stages.

## Measured Benchmark Results

Measured on Windows x86_64 (`4 x 2304 MHz`, Release `-O3`, MinGW GCC 13.1.0, `chronovault_benchmarks.exe`):

| Benchmark | Workload | Mean Wall Time | CPU Time | Throughput |
| --- | --- | --- | --- | --- |
| `BM_FastCdcChunking/4194304` | 4 MiB pseudo-random stream | `5.88 ms` | `4.63 ms` | **864.6 MiB/s** |
| `BM_Blake3Hashing/4194304` | 4 MiB AMD64 SIMD BLAKE3 | `2.44 ms` | `1.63 ms` | **2.39 GiB/s** |
| `BM_ZstdCompression/1` | 64 KiB structured chunk (lvl 1) | `18.95 us` | `16.04 us` | **3.80 GiB/s** |
| `BM_ZstdCompression/3` | 64 KiB structured chunk (lvl 3) | `12.57 us` | `11.16 us` | **5.47 GiB/s** |
| `BM_ZstdCompression/6` | 64 KiB structured chunk (lvl 6) | `22.59 us` | `19.67 us` | **3.10 GiB/s** |
| `BM_SnapshotAndRestoreEndToEnd` | 16 files / 4 MiB full init + snapshot + WAL commit + restore + verify | `292.0 ms` | `83.3 ms` | **48.0 MiB/s** |
