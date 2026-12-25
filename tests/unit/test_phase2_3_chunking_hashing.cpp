#include <gtest/gtest.h>

#include "chronovault/chunking/FastCdcChunker.hpp"
#include "chronovault/filesystem/ExclusionRules.hpp"
#include "chronovault/filesystem/FileScanner.hpp"
#include "chronovault/hashing/Blake3Hasher.hpp"
#include "chronovault/platform/Platform.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <thread>
#include <unordered_set>
#include <vector>

namespace chronovault {
namespace {

class TempDirGuard {
public:
    explicit TempDirGuard(std::string_view name) {
        path_ = std::filesystem::temp_directory_path() /
                ("chronovault_p23_" + std::string(name) + "_" +
                 std::to_string(platform::now_utc_ns()));
        std::filesystem::create_directories(path_);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

std::vector<std::uint8_t> make_pseudo_random(std::size_t bytes, std::uint64_t seed) {
    std::mt19937_64 rng(seed);
    std::vector<std::uint8_t> out(bytes);
    for (std::size_t i = 0; i < bytes; i += 8) {
        const std::uint64_t v = rng();
        for (std::size_t b = 0; b < 8 && (i + b) < bytes; ++b) {
            out[i + b] = static_cast<std::uint8_t>((v >> (b * 8U)) & 0xFFU);
        }
    }
    return out;
}

TEST(Phase2Scanner, ExclusionRulesMatchPatterns) {
    ExclusionRules rules({"*.tmp", "build/", "*.log", "docs/*.bak"});
    rules.set_ignore_hidden(true);

    EXPECT_TRUE(rules.is_excluded("app.tmp", "app.tmp", false));
    EXPECT_TRUE(rules.is_excluded("build", "build", true));
    EXPECT_TRUE(rules.is_excluded("docs/old.bak", "old.bak", false));
    EXPECT_TRUE(rules.is_excluded(".git", ".git", true));
    EXPECT_FALSE(rules.is_excluded("src/main.cpp", "main.cpp", false));
}

TEST(Phase2Scanner, RecursiveAndIncrementalScanDetectsChanges) {
    TempDirGuard dir("scan");
    const auto src = dir.path() / "src";
    const auto ignored = dir.path() / "node_modules";
    std::filesystem::create_directories(src);
    std::filesystem::create_directories(ignored);

    {
        std::ofstream(src / "a.txt") << "hello";
        std::ofstream(src / "b.txt") << "world123";
        std::ofstream(src / "debug.log") << "ignored";
        std::ofstream(ignored / "pkg.json") << "{}";
    }

    FileScanner scanner;
    ScanOptions opts;
    opts.exclusions.add_pattern("*.log");
    opts.exclusions.add_pattern("node_modules/");

    const auto r1 = scanner.scan(dir.path(), opts);
    ASSERT_TRUE(r1.has_value());
    EXPECT_EQ(r1->stats.files_scanned, 2U);
    EXPECT_EQ(r1->stats.dirs_scanned, 1U);

    // Build prior state from first scan
    for (const auto& e : r1->entries) {
        opts.prior_state[e.relative_path] = PriorFileState{
            e.size_bytes,
            e.mtime_ns,
            e.permissions,
            e.type,
        };
    }

    // Modify a.txt, delete b.txt, add c.txt
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    {
        std::ofstream(src / "a.txt") << "hello modified content";
        std::filesystem::remove(src / "b.txt");
        std::ofstream(src / "c.txt") << "brand new";
    }

    const auto r2 = scanner.scan(dir.path(), opts);
    ASSERT_TRUE(r2.has_value());
    ASSERT_EQ(r2->deleted_paths.size(), 1U);
    EXPECT_EQ(r2->deleted_paths[0], "src/b.txt");

    bool saw_modified = false;
    bool saw_new = false;
    for (const auto& e : r2->entries) {
        if (e.relative_path == "src/a.txt") {
            EXPECT_EQ(e.change_kind, ChangeKind::Modified);
            saw_modified = true;
        } else if (e.relative_path == "src/c.txt") {
            EXPECT_EQ(e.change_kind, ChangeKind::New);
            saw_new = true;
        }
    }
    EXPECT_TRUE(saw_modified);
    EXPECT_TRUE(saw_new);
}

TEST(Phase2Chunking, EmptyAndSmallBuffers) {
    auto chunker = FastCdcChunker::create(ChunkingConfig{4096, 16384, 65536});
    ASSERT_TRUE(chunker.has_value());

    std::size_t empty_count = 0;
    ASSERT_TRUE(chunker->chunk_bytes({}, [&](const ChunkView&) -> VoidResult {
        ++empty_count;
        return {};
    }).has_value());
    EXPECT_EQ(empty_count, 0U);

    const std::vector<std::uint8_t> small(512, 0xAB);
    std::vector<std::size_t> sizes;
    ASSERT_TRUE(chunker->chunk_bytes(small, [&](const ChunkView& c) -> VoidResult {
        sizes.push_back(c.data.size());
        return {};
    }).has_value());
    ASSERT_EQ(sizes.size(), 1U);
    EXPECT_EQ(sizes[0], 512U);
}

TEST(Phase2Chunking, StreamingMatchesInMemoryAndRespectsBounds) {
    const ChunkingConfig cfg{4096, 16384, 65536};
    auto chunker = FastCdcChunker::create(cfg);
    ASSERT_TRUE(chunker.has_value());

    const auto payload = make_pseudo_random(3 * 1024 * 1024 + 317, 1337ULL);

    std::vector<Digest> mem_hashes;
    std::vector<std::size_t> mem_sizes;
    std::uint64_t total_mem = 0;
    ASSERT_TRUE(chunker->chunk_bytes(payload, [&](const ChunkView& c) -> VoidResult {
        EXPECT_EQ(c.offset, total_mem);
        total_mem += c.data.size();
        mem_sizes.push_back(c.data.size());
        mem_hashes.push_back(Blake3Hasher::hash_bytes(c.data));
        return {};
    }).has_value());
    EXPECT_EQ(total_mem, payload.size());

    for (std::size_t i = 0; i + 1 < mem_sizes.size(); ++i) {
        EXPECT_GE(mem_sizes[i], cfg.min_size);
        EXPECT_LE(mem_sizes[i], cfg.max_size);
    }
    EXPECT_LE(mem_sizes.back(), cfg.max_size);

    std::string raw_str(reinterpret_cast<const char*>(payload.data()), payload.size());
    std::istringstream iss(raw_str, std::ios::binary);

    std::vector<Digest> stream_hashes;
    std::vector<std::size_t> stream_sizes;
    ASSERT_TRUE(chunker->chunk_stream(iss, [&](const ChunkView& c) -> VoidResult {
        stream_sizes.push_back(c.data.size());
        stream_hashes.push_back(Blake3Hasher::hash_bytes(c.data));
        return {};
    }).has_value());

    EXPECT_EQ(stream_sizes, mem_sizes);
    EXPECT_EQ(stream_hashes, mem_hashes);
}

TEST(Phase2Chunking, ContentDefinedShiftResilience) {
    const ChunkingConfig cfg{4096, 16384, 65536};
    auto chunker = FastCdcChunker::create(cfg);
    ASSERT_TRUE(chunker.has_value());

    const auto original = make_pseudo_random(2 * 1024 * 1024, 9999ULL);

    // Prepend 177 bytes at offset 0 (worst-case shift for fixed-size chunking)
    std::vector<std::uint8_t> shifted(177, 0x5A);
    shifted.insert(shifted.end(), original.begin(), original.end());

    std::unordered_set<std::string> orig_set;
    ASSERT_TRUE(chunker->chunk_bytes(original, [&](const ChunkView& c) -> VoidResult {
        orig_set.insert(digest_to_hex(Blake3Hasher::hash_bytes(c.data)));
        return {};
    }).has_value());

    std::size_t reused = 0;
    std::size_t shifted_count = 0;
    ASSERT_TRUE(chunker->chunk_bytes(shifted, [&](const ChunkView& c) -> VoidResult {
        ++shifted_count;
        if (orig_set.contains(digest_to_hex(Blake3Hasher::hash_bytes(c.data)))) {
            ++reused;
        }
        return {};
    }).has_value());

    // Fixed-size chunking would reuse 0 chunks; FastCDC should reuse >85% of chunks.
    const double reuse_ratio = static_cast<double>(reused) / static_cast<double>(shifted_count);
    EXPECT_GT(reuse_ratio, 0.85);
}

TEST(Phase3Hashing, KnownBlake3VectorsAndParallelBatch) {
    // Official BLAKE3 test vectors
    const auto empty_digest = Blake3Hasher::hash_bytes({});
    EXPECT_EQ(
        digest_to_hex(empty_digest),
        "af1349b9f5f9a1a6a0404dea36dcc9499bcb25c9adc112b7cc9a93cae41f3262");

    const std::string abc = "abc";
    const auto abc_digest = Blake3Hasher::hash_bytes(
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(abc.data()), abc.size()));
    EXPECT_EQ(
        digest_to_hex(abc_digest),
        "6437b3ac38465133ffb63b75273a8db548c558465d79db03fd359c6cd5bd9d85");

    // Streaming matches one-shot
    Blake3Hasher stream_hasher;
    stream_hasher.update_str("a");
    stream_hasher.update_str("bc");
    EXPECT_EQ(stream_hasher.finalize(), abc_digest);

    // Parallel batch verification
    std::vector<std::vector<std::uint8_t>> buffers;
    std::vector<std::span<const std::uint8_t>> spans;
    for (int i = 0; i < 16; ++i) {
        buffers.push_back(make_pseudo_random(4096, static_cast<std::uint64_t>(i + 1)));
    }
    for (const auto& b : buffers) {
        spans.emplace_back(b.data(), b.size());
    }
    const auto parallel = Blake3Hasher::hash_batch_parallel(spans, 4);
    ASSERT_EQ(parallel.size(), buffers.size());
    for (std::size_t i = 0; i < buffers.size(); ++i) {
        EXPECT_EQ(parallel[i], Blake3Hasher::hash_bytes(spans[i]));
        EXPECT_TRUE(Blake3Hasher::verify_bytes(spans[i], parallel[i]));
    }
}

}  // namespace
}  // namespace chronovault
