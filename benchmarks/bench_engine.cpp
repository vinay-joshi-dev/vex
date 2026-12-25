#include <benchmark/benchmark.h>

#include "chronovault/VaultService.hpp"
#include "chronovault/chunking/FastCdcChunker.hpp"
#include "chronovault/compression/ZstdCompressor.hpp"
#include "chronovault/hashing/Blake3Hasher.hpp"
#include "chronovault/platform/Platform.hpp"

#include <filesystem>
#include <fstream>
#include <random>
#include <vector>

namespace {

std::vector<std::uint8_t> make_buffer(std::size_t size, std::uint64_t seed) {
    std::mt19937_64 rng(seed);
    std::vector<std::uint8_t> buf(size);
    for (std::size_t i = 0; i < size; i += 8) {
        const std::uint64_t v = rng();
        for (std::size_t b = 0; b < 8 && (i + b) < size; ++b) {
            buf[i + b] = static_cast<std::uint8_t>((v >> (b * 8U)) & 0xFFU);
        }
    }
    return buf;
}

void BM_FastCdcChunking(benchmark::State& state) {
    const auto size = static_cast<std::size_t>(state.range(0));
    const auto data = make_buffer(size, 101ULL);
    auto chunker = *chronovault::FastCdcChunker::create();

    for (auto _ : state) {
        std::size_t chunks = 0;
        (void)chunker.chunk_bytes(data, [&](const chronovault::ChunkView&) -> chronovault::VoidResult {
            ++chunks;
            return {};
        });
        benchmark::DoNotOptimize(chunks);
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * static_cast<std::int64_t>(size));
}
BENCHMARK(BM_FastCdcChunking)->Arg(4 * 1024 * 1024);

void BM_Blake3Hashing(benchmark::State& state) {
    const auto size = static_cast<std::size_t>(state.range(0));
    const auto data = make_buffer(size, 202ULL);

    for (auto _ : state) {
        auto d = chronovault::Blake3Hasher::hash_bytes(data);
        benchmark::DoNotOptimize(d);
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * static_cast<std::int64_t>(size));
}
BENCHMARK(BM_Blake3Hashing)->Arg(4 * 1024 * 1024);

void BM_ZstdCompression(benchmark::State& state) {
    const int level = static_cast<int>(state.range(0));
    auto zstd = *chronovault::ZstdCompressor::create(level);
    std::vector<std::uint8_t> data(64 * 1024);
    for (std::size_t i = 0; i < data.size(); ++i) {
        data[i] = static_cast<std::uint8_t>((i * 13U) % 97U);
    }

    for (auto _ : state) {
        auto out = zstd.compress(data);
        benchmark::DoNotOptimize(out);
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * static_cast<std::int64_t>(data.size()));
}
BENCHMARK(BM_ZstdCompression)->Arg(1)->Arg(3)->Arg(6);

void BM_SnapshotAndRestoreEndToEnd(benchmark::State& state) {
    const auto base = std::filesystem::temp_directory_path() /
                      ("chronovault_bench_" + std::to_string(chronovault::platform::now_utc_ns()));
    const auto vault_dir = base / "vault";
    const auto src_dir = base / "src";
    const auto dst_dir = base / "dst";
    std::filesystem::create_directories(src_dir);

    const auto payload = make_buffer(256 * 1024, 303ULL);
    for (int i = 0; i < 16; ++i) {
        std::ofstream ofs(src_dir / ("file_" + std::to_string(i) + ".bin"), std::ios::binary);
        ofs.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
    }

    for (auto _ : state) {
        std::error_code ec;
        std::filesystem::remove_all(vault_dir, ec);
        std::filesystem::remove_all(dst_dir, ec);

        auto vault = chronovault::VaultService::init_vault(vault_dir);
        auto src = (*vault)->add_source(src_dir);
        auto snap = (*vault)->create_snapshot(src->id, "bench", false, 4);
        chronovault::RestoreOptions ropts;
        ropts.snapshot_id = snap->snapshot.id;
        ropts.destination_dir = dst_dir;
        auto rest = (*vault)->restore(ropts);
        benchmark::DoNotOptimize(rest);
    }

    state.SetBytesProcessed(
        static_cast<std::int64_t>(state.iterations()) * static_cast<std::int64_t>(16 * payload.size()));

    std::error_code ec;
    std::filesystem::remove_all(base, ec);
}
BENCHMARK(BM_SnapshotAndRestoreEndToEnd)->Iterations(3);

}  // namespace
