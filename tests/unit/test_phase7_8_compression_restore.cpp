#include <gtest/gtest.h>

#include "chronovault/chunking/FastCdcChunker.hpp"
#include "chronovault/compression/ZstdCompressor.hpp"
#include "chronovault/db/MigrationRunner.hpp"
#include "chronovault/db/Repositories.hpp"
#include "chronovault/db/SqliteConnection.hpp"
#include "chronovault/deduplication/DedupCoordinator.hpp"
#include "chronovault/hashing/Blake3Hasher.hpp"
#include "chronovault/platform/Platform.hpp"
#include "chronovault/restoration/RestoreEngine.hpp"
#include "chronovault/snapshots/SnapshotEngine.hpp"
#include "chronovault/storage/ChunkStore.hpp"

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace chronovault {
namespace {

class TempDirGuard {
public:
    explicit TempDirGuard(std::string_view name) {
        path_ = std::filesystem::temp_directory_path() /
                ("chronovault_p78_" + std::string(name) + "_" +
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

TEST(Phase7Compression, ZstdRoundTripAndSafetyLimit) {
    auto zstd = ZstdCompressor::create(3, 1024 * 1024);
    ASSERT_TRUE(zstd.has_value());

    const std::string text(4096, 'Z');
    const std::span<const std::uint8_t> raw(
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size());

    const auto comp = zstd->compress(raw);
    ASSERT_TRUE(comp.has_value());
    EXPECT_LT(comp->size(), raw.size());

    const auto decomp = zstd->decompress(*comp, raw.size());
    ASSERT_TRUE(decomp.has_value());
    EXPECT_EQ(*decomp, std::vector<std::uint8_t>(raw.begin(), raw.end()));

    // Decompression bomb protection
    auto strict_zstd = ZstdCompressor::create(3, 100);
    ASSERT_TRUE(strict_zstd.has_value());
    const auto rejected = strict_zstd->decompress(*comp, raw.size());
    ASSERT_FALSE(rejected.has_value());
    EXPECT_EQ(rejected.error().code, ErrorCode::DecompressionLimitExceeded);
}

TEST(Phase8Restore, FullSingleFileConflictPoliciesAndVerification) {
    TempDirGuard root("restore");
    const auto vault_dir = root.path() / "vault";
    const auto src_dir = root.path() / "src";
    const auto dst_dir = root.path() / "dst";
    std::filesystem::create_directories(src_dir / "nested");

    const std::string doc_v1 = "Document version 1: " + std::string(16000, 'V');
    const std::string empty_content;
    {
        std::ofstream(src_dir / "nested" / "doc.txt", std::ios::binary) << doc_v1;
        std::ofstream(src_dir / "empty.bin", std::ios::binary) << empty_content;
    }

    auto conn = db::SqliteConnection::open(vault_dir / "vault.db");
    ASSERT_TRUE(conn.has_value());
    ASSERT_TRUE(db::MigrationRunner::migrate(*conn).has_value());

    db::SourceRepository src_repo(*conn);
    auto src = src_repo.add(platform::path_to_utf8(src_dir));
    ASSERT_TRUE(src.has_value());

    auto zstd = std::make_shared<ZstdCompressor>(*ZstdCompressor::create(3));
    ChunkStore store(vault_dir, nullptr, zstd);
    DedupCoordinator dedup;
    auto chunker = FastCdcChunker::create(ChunkingConfig{4096, 8192, 32768});
    ASSERT_TRUE(chunker.has_value());

    SnapshotEngine snap_engine;
    const auto s1 = snap_engine.create_snapshot(
        *conn, store, dedup, *chunker, SnapshotCreateOptions{src->id, "v1"});
    ASSERT_TRUE(s1.has_value()) << s1.error().format();
    EXPECT_LT(s1->snapshot.unique_bytes, s1->snapshot.logical_bytes);  // Zstd compressed!

    // Restore full snapshot to clean destination
    RestoreEngine restore_engine;
    const auto r_full = restore_engine.restore(
        *conn, store, RestoreOptions{s1->snapshot.id, dst_dir, "", ConflictPolicy::Abort, true});
    ASSERT_TRUE(r_full.has_value()) << r_full.error().format();
    EXPECT_EQ(r_full->files_restored, 2U);
    EXPECT_EQ(r_full->verified_files, 2U);
    EXPECT_EQ(r_full->verification_failures, 0U);

    const auto restored_doc = platform::read_file_bytes(dst_dir / "nested" / "doc.txt");
    ASSERT_TRUE(restored_doc.has_value());
    EXPECT_EQ(std::string(restored_doc->begin(), restored_doc->end()), doc_v1);

    // Abort policy detects conflict on second restore
    RestoreOptions conflict_opts;
    conflict_opts.snapshot_id = s1->snapshot.id;
    conflict_opts.destination_dir = dst_dir;
    const auto conflicts = restore_engine.inspect_conflicts(*conn, conflict_opts);
    ASSERT_TRUE(conflicts.has_value());
    EXPECT_EQ(conflicts->size(), 2U);

    const auto r_abort = restore_engine.restore(
        *conn, store, RestoreOptions{s1->snapshot.id, dst_dir, "", ConflictPolicy::Abort, true});
    ASSERT_FALSE(r_abort.has_value());
    EXPECT_EQ(r_abort.error().code, ErrorCode::AlreadyExists);

    // Single-file restore with strip_target_prefix = true places doc.txt at dst_dir/doc.txt
    const auto r_single = restore_engine.restore(
        *conn, store, RestoreOptions{s1->snapshot.id, dst_dir, "nested/doc.txt", ConflictPolicy::Abort, true, true});
    ASSERT_TRUE(r_single.has_value()) << r_single.error().format();
    EXPECT_TRUE(std::filesystem::exists(dst_dir / "doc.txt"));

    // Rename policy on conflicting path dst_dir/nested/doc.txt creates renamed copy alongside existing
    const auto r_rename = restore_engine.restore(
        *conn, store, RestoreOptions{s1->snapshot.id, dst_dir, "nested/doc.txt", ConflictPolicy::Rename, true, false});
    ASSERT_TRUE(r_rename.has_value()) << r_rename.error().format();
    EXPECT_EQ(r_rename->renamed_conflicts, 1U);
    EXPECT_EQ(r_rename->verified_files, 1U);
}

}  // namespace
}  // namespace chronovault
