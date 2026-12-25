#include <gtest/gtest.h>

#include "chronovault/deduplication/DedupCoordinator.hpp"
#include "chronovault/hashing/Blake3Hasher.hpp"
#include "chronovault/platform/Platform.hpp"
#include "chronovault/storage/ChunkFrame.hpp"
#include "chronovault/storage/ChunkStore.hpp"

#include "chronovault/db/MigrationRunner.hpp"
#include "chronovault/db/Repositories.hpp"
#include "chronovault/db/SqliteConnection.hpp"
#include "chronovault/db/Transaction.hpp"

#include <filesystem>
#include <fstream>
#include <vector>

namespace chronovault {
namespace {

class TempDirGuard {
public:
    explicit TempDirGuard(std::string_view name) {
        path_ = std::filesystem::temp_directory_path() /
                ("chronovault_p4_" + std::string(name) + "_" +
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

TEST(Phase4Storage, ChunkFrameEncodeDecodeAndTamperDetection) {
    const std::vector<std::uint8_t> payload{10, 20, 30, 40, 50};
    const Digest digest = Blake3Hasher::hash_bytes(payload);

    ChunkFrameHeader hdr{};
    hdr.flags = kChunkFlagNone;
    hdr.plaintext_size = payload.size();
    hdr.stored_size = payload.size();
    hdr.plaintext_digest = digest;

    auto encoded = ChunkFrame::encode(hdr, payload);
    auto parsed = ChunkFrame::parse(encoded);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->header.plaintext_size, payload.size());
    EXPECT_EQ(parsed->header.plaintext_digest, digest);
    EXPECT_EQ(std::vector<std::uint8_t>(parsed->payload.begin(), parsed->payload.end()), payload);

    // Corrupt magic
    auto bad_magic = encoded;
    bad_magic[0] = 'X';
    EXPECT_EQ(ChunkFrame::parse(bad_magic).error().code, ErrorCode::CorruptedData);

    // Oversized plaintext limit rejection (decompression-bomb protection)
    EXPECT_EQ(ChunkFrame::parse(encoded, 3).error().code, ErrorCode::DecompressionLimitExceeded);
}

TEST(Phase4Storage, ChunkStorePutGetVerifyAndBitrotDetection) {
    TempDirGuard dir("cas");
    ChunkStore store(dir.path());

    const std::string text = "ChronoVault content-addressed chunk data";
    const std::span<const std::uint8_t> data(
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
    const Digest digest = Blake3Hasher::hash_bytes(data);

    const auto put1 = store.put_chunk(digest, data);
    ASSERT_TRUE(put1.has_value());
    EXPECT_FALSE(put1->already_existed);
    EXPECT_TRUE(store.exists(digest));

    // Second put deduplicates at storage layer
    const auto put2 = store.put_chunk(digest, data);
    ASSERT_TRUE(put2.has_value());
    EXPECT_TRUE(put2->already_existed);

    const auto got = store.get_chunk(digest);
    ASSERT_TRUE(got.has_value());
    EXPECT_EQ(*got, std::vector<std::uint8_t>(data.begin(), data.end()));

    // Flip 1 bit in payload on disk to simulate bitrot
    const auto p = store.chunk_path(digest);
    auto raw = platform::read_file_bytes(p);
    ASSERT_TRUE(raw.has_value());
    raw->back() ^= 0x01U;
    ASSERT_TRUE(platform::atomic_write_file(p, *raw, store.temp_dir()).has_value());

    const auto corrupted = store.get_chunk(digest, true);
    ASSERT_FALSE(corrupted.has_value());
    EXPECT_EQ(corrupted.error().code, ErrorCode::HashMismatch);
}

TEST(Phase4Dedup, ConcurrentSafeClaimAndStats) {
    DedupCoordinator dedup;
    const std::vector<std::uint8_t> a(1024, 0x11);
    const std::vector<std::uint8_t> b(2048, 0x22);
    const auto da = Blake3Hasher::hash_bytes(a);
    const auto db = Blake3Hasher::hash_bytes(b);

    dedup.seed(std::span<const Digest>(&da, 1));
    EXPECT_TRUE(dedup.contains(da));
    EXPECT_FALSE(dedup.contains(db));

    EXPECT_FALSE(dedup.claim_if_absent(da, a.size()));  // duplicate of seeded
    EXPECT_TRUE(dedup.claim_if_absent(db, b.size()));   // newly claimed
    EXPECT_FALSE(dedup.claim_if_absent(db, b.size()));  // duplicate of in-flight claim

    const auto st = dedup.stats();
    EXPECT_EQ(st.total_chunks, 3U);
    EXPECT_EQ(st.unique_new_chunks, 1U);
    EXPECT_EQ(st.deduplicated_chunks, 2U);
    EXPECT_EQ(st.logical_bytes, 5120U);
    EXPECT_EQ(st.unique_raw_bytes, 2048U);
    EXPECT_EQ(st.deduplicated_bytes, 3072U);
}

TEST(Phase4Database, MigrationsTransactionsRefCountsAndRollback) {
    TempDirGuard dir("db");
    auto conn = db::SqliteConnection::open(dir.path() / "vault.db");
    ASSERT_TRUE(conn.has_value());
    ASSERT_TRUE(db::MigrationRunner::migrate(*conn).has_value());

    auto ver = db::MigrationRunner::current_version(*conn);
    ASSERT_TRUE(ver.has_value());
    EXPECT_EQ(*ver, 1);

    db::SourceRepository src_repo(*conn);
    db::ChunkRepository chunk_repo(*conn);
    db::SnapshotRepository snap_repo(*conn);

    auto src = src_repo.add("/data/docs", {"*.tmp"});
    ASSERT_TRUE(src.has_value());

    const Digest d1 = Blake3Hasher::hash_bytes({});
    {
        auto tx = db::Transaction::begin(*conn);
        ASSERT_TRUE(tx.has_value());
        ASSERT_TRUE(chunk_repo.insert_if_absent(db::ChunkRecord{d1, 100, 180, 0, 0, 1}).has_value());
        auto snap = snap_repo.create_staging("snap-1", src->id, std::nullopt, src->root_path);
        ASSERT_TRUE(snap.has_value());

        db::SnapshotEntryRecord entry;
        entry.snapshot_id = snap->id;
        entry.relative_path = "a.txt";
        entry.entry_type = 1;
        entry.size_bytes = 100;
        entry.file_merkle = d1;
        auto entry_id = snap_repo.insert_entry(entry);
        ASSERT_TRUE(entry_id.has_value());

        const db::FileChunkRecord fc{*entry_id, 0, d1, 0, 100};
        ASSERT_TRUE(snap_repo.insert_file_chunks(std::span<const db::FileChunkRecord>(&fc, 1)).has_value());
        ASSERT_TRUE(snap_repo.commit_snapshot(snap->id, d1, 1, 0, 0, 100, 100).has_value());
        ASSERT_TRUE(tx->commit().has_value());
    }

    auto chunk = chunk_repo.find_by_hash(d1);
    ASSERT_TRUE(chunk.has_value());
    ASSERT_TRUE(chunk->has_value());
    EXPECT_EQ((*chunk)->ref_count, 1);

    // Uncommitted transaction rolls back automatically on RAII destruction
    {
        auto tx = db::Transaction::begin(*conn);
        ASSERT_TRUE(tx.has_value());
        auto snap2 = snap_repo.create_staging("snap-aborted", src->id, std::nullopt, src->root_path);
        ASSERT_TRUE(snap2.has_value());
        // Drop without commit()
    }

    auto committed = snap_repo.list_committed();
    ASSERT_TRUE(committed.has_value());
    EXPECT_EQ(committed->size(), 1U);

    // Deleting committed snapshot decrements ref_count to 0
    {
        auto tx = db::Transaction::begin(*conn);
        ASSERT_TRUE(tx.has_value());
        ASSERT_TRUE(snap_repo.delete_committed_snapshot((*committed)[0].id).has_value());
        ASSERT_TRUE(tx->commit().has_value());
    }
    auto unref = chunk_repo.list_unreferenced_hashes();
    ASSERT_TRUE(unref.has_value());
    EXPECT_EQ(unref->size(), 1U);
}

}  // namespace
}  // namespace chronovault
