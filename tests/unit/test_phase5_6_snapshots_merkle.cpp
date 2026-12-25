#include <gtest/gtest.h>

#include "chronovault/chunking/FastCdcChunker.hpp"
#include "chronovault/db/MigrationRunner.hpp"
#include "chronovault/db/Repositories.hpp"
#include "chronovault/db/SqliteConnection.hpp"
#include "chronovault/deduplication/DedupCoordinator.hpp"
#include "chronovault/merkle/IntegrityVerifier.hpp"
#include "chronovault/merkle/MerkleTree.hpp"
#include "chronovault/platform/Platform.hpp"
#include "chronovault/snapshots/SnapshotEngine.hpp"
#include "chronovault/storage/ChunkStore.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

namespace chronovault {
namespace {

class TempDirGuard {
public:
    explicit TempDirGuard(std::string_view name) {
        path_ = std::filesystem::temp_directory_path() /
                ("chronovault_p56_" + std::string(name) + "_" +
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

TEST(Phase56Snapshots, FullIncrementalDiffHistoryVerifyAndGc) {
    TempDirGuard root("engine");
    const auto vault_dir = root.path() / "vault";
    const auto src_dir = root.path() / "src";
    std::filesystem::create_directories(src_dir / "sub");

    {
        std::ofstream(src_dir / "alpha.txt") << std::string(30000, 'A');
        std::ofstream(src_dir / "sub" / "beta.txt") << std::string(20000, 'B');
        std::ofstream(src_dir / "remove_me.txt") << "temporary file content 12345";
    }

    auto conn = db::SqliteConnection::open(vault_dir / "vault.db");
    ASSERT_TRUE(conn.has_value());
    ASSERT_TRUE(db::MigrationRunner::migrate(*conn).has_value());

    db::SourceRepository src_repo(*conn);
    auto src = src_repo.add(platform::path_to_utf8(src_dir));
    ASSERT_TRUE(src.has_value());

    ChunkStore store(vault_dir);
    DedupCoordinator dedup;
    auto chunker = FastCdcChunker::create(ChunkingConfig{4096, 8192, 32768});
    ASSERT_TRUE(chunker.has_value());

    SnapshotEngine engine;
    const auto snap1 = engine.create_snapshot(
        *conn, store, dedup, *chunker, SnapshotCreateOptions{src->id, "v1"});
    ASSERT_TRUE(snap1.has_value()) << snap1.error().format();
    EXPECT_EQ(snap1->snapshot.total_files, 3U);
    EXPECT_EQ(snap1->snapshot.total_dirs, 1U);

    // Modify alpha.txt (different size + updated mtime), keep sub/beta.txt untouched, delete remove_me.txt, add gamma.txt
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    {
        std::ofstream(src_dir / "alpha.txt") << std::string(30500, 'X');
        std::filesystem::remove(src_dir / "remove_me.txt");
        std::ofstream(src_dir / "gamma.txt") << "new file gamma";
    }

    const auto snap2 = engine.create_snapshot(
        *conn, store, dedup, *chunker, SnapshotCreateOptions{src->id, "v2"});
    ASSERT_TRUE(snap2.has_value()) << snap2.error().format();
    EXPECT_EQ(snap2->snapshot.parent_id, snap1->snapshot.id);
    EXPECT_EQ(snap2->reused_unchanged_files, 1U);

    // Snapshot comparison
    const auto diff = engine.compare_snapshots(*conn, snap1->snapshot.id, snap2->snapshot.id);
    ASSERT_TRUE(diff.has_value());
    ASSERT_EQ(diff->added.size(), 1U);
    EXPECT_EQ(diff->added[0].relative_path, "gamma.txt");
    ASSERT_EQ(diff->removed.size(), 1U);
    EXPECT_EQ(diff->removed[0].relative_path, "remove_me.txt");
    ASSERT_EQ(diff->modified.size(), 1U);
    EXPECT_EQ(diff->modified[0].relative_path, "alpha.txt");

    // File history
    db::SnapshotRepository snap_repo(*conn);
    const auto history = snap_repo.list_file_history("alpha.txt");
    ASSERT_TRUE(history.has_value());
    ASSERT_EQ(history->size(), 2U);
    EXPECT_EQ((*history)[0].snapshot_name, "v2");
    EXPECT_EQ((*history)[1].snapshot_name, "v1");

    // Merkle & payload integrity verification passes
    IntegrityVerifier verifier;
    const auto v_report = verifier.verify_vault(*conn, store, true);
    ASSERT_TRUE(v_report.has_value());
    EXPECT_TRUE(v_report->passed);
    EXPECT_EQ(v_report->snapshots_checked, 2U);
    EXPECT_EQ(v_report->total_issues, 0U);

    // Delete v1 and run garbage collection; shared sub/beta.txt chunk must survive!
    ASSERT_TRUE(engine.delete_snapshot(*conn, snap1->snapshot.id).has_value());
    const auto gc = engine.collect_garbage(*conn, store);
    ASSERT_TRUE(gc.has_value());
    EXPECT_GT(gc->unreferenced_db_chunks_removed, 0U);
    EXPECT_GT(gc->bytes_reclaimed, 0U);

    const auto v2_check = verifier.verify_snapshot(*conn, store, snap2->snapshot.id, true);
    ASSERT_TRUE(v2_check.has_value());
    EXPECT_TRUE(v2_check->passed);

    // Corrupt a chunk file and confirm IntegrityVerifier detects exact corruption
    auto beta_entry = snap_repo.find_entry(snap2->snapshot.id, "sub/beta.txt");
    ASSERT_TRUE(beta_entry.has_value() && beta_entry->has_value());
    auto beta_chunks = snap_repo.list_file_chunks((*beta_entry)->id);
    ASSERT_TRUE(beta_chunks.has_value() && !beta_chunks->empty());

    const auto target_chunk_path = store.chunk_path((*beta_chunks)[0].chunk_hash);
    auto raw = platform::read_file_bytes(target_chunk_path);
    ASSERT_TRUE(raw.has_value());
    raw->back() ^= 0x42U;
    ASSERT_TRUE(platform::atomic_write_file(target_chunk_path, *raw, store.temp_dir()).has_value());

    const auto broken = verifier.verify_snapshot(*conn, store, snap2->snapshot.id, true);
    ASSERT_TRUE(broken.has_value());
    EXPECT_FALSE(broken->passed);
    EXPECT_EQ(broken->corrupted_chunks, 1U);
    ASSERT_FALSE(broken->issues.empty());
    EXPECT_EQ(broken->issues[0].relative_path, "sub/beta.txt");
}

}  // namespace
}  // namespace chronovault
