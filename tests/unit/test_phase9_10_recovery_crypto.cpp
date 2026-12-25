#include <gtest/gtest.h>

#include "chronovault/chunking/FastCdcChunker.hpp"
#include "chronovault/compression/ZstdCompressor.hpp"
#include "chronovault/db/MigrationRunner.hpp"
#include "chronovault/db/Repositories.hpp"
#include "chronovault/db/SqliteConnection.hpp"
#include "chronovault/deduplication/DedupCoordinator.hpp"
#include "chronovault/encryption/CryptoEngine.hpp"
#include "chronovault/hashing/Blake3Hasher.hpp"
#include "chronovault/merkle/IntegrityVerifier.hpp"
#include "chronovault/platform/Platform.hpp"
#include "chronovault/recovery/RecoveryEngine.hpp"
#include "chronovault/restoration/RestoreEngine.hpp"
#include "chronovault/snapshots/SnapshotEngine.hpp"
#include "chronovault/storage/ChunkStore.hpp"

#include <filesystem>
#include <fstream>
#include <memory>
#include <vector>

namespace chronovault {
namespace {

class TempDirGuard {
public:
    explicit TempDirGuard(std::string_view name) {
        path_ = std::filesystem::temp_directory_path() /
                ("chronovault_p910_" + std::string(name) + "_" +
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

TEST(Phase9Recovery, CrashMidBackupLeavesPriorSnapshotIntactAndRecovers) {
    TempDirGuard root("recovery");
    const auto vault_dir = root.path() / "vault";
    const auto src_dir = root.path() / "src";
    std::filesystem::create_directories(src_dir);
    {
        std::ofstream(src_dir / "stable.txt") << std::string(10000, 'S');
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

    SnapshotEngine snap_engine;
    const auto s1 = snap_engine.create_snapshot(
        *conn, store, dedup, *chunker, SnapshotCreateOptions{src->id, "healthy-s1"});
    ASSERT_TRUE(s1.has_value());

    // Simulate an interrupted operation:
    // 1) Journal entry stuck IN_PROGRESS
    // 2) Staging snapshot left behind
    // 3) Leftover .tmp file in vault/tmp
    // 4) Orphan .cvc chunk written to disk before DB commit
    db::JournalRepository j_repo(*conn);
    db::SnapshotRepository snap_repo(*conn);
    auto jid = j_repo.begin_operation("SNAPSHOT_CREATE", std::nullopt, "{}");
    ASSERT_TRUE(jid.has_value());
    auto staging = snap_repo.create_staging("crashed-s2", src->id, s1->snapshot.id, src->root_path);
    ASSERT_TRUE(staging.has_value());

    const std::vector<std::uint8_t> orphan_bytes{1, 2, 3, 4, 5, 6, 7};
    const Digest orphan_digest = Blake3Hasher::hash_bytes(orphan_bytes);
    ASSERT_TRUE(store.put_chunk(orphan_digest, orphan_bytes).has_value());
    ASSERT_TRUE(platform::atomic_write_file(
                    store.temp_dir() / "abandoned.tmp", orphan_bytes, store.temp_dir())
                    .has_value());

    RecoveryEngine recovery;
    const auto diag = recovery.inspect(*conn, store);
    ASSERT_TRUE(diag.has_value());
    EXPECT_TRUE(diag->needs_recovery());
    EXPECT_EQ(diag->in_progress_operations.size(), 1U);
    EXPECT_EQ(diag->staging_snapshots.size(), 1U);
    EXPECT_EQ(diag->stale_temp_files, 1U);
    EXPECT_EQ(diag->orphan_disk_chunks.size(), 1U);

    const auto rep = recovery.recover(*conn, store, true);
    ASSERT_TRUE(rep.has_value());
    EXPECT_EQ(rep->interrupted_operations_rolled_back, 1U);
    EXPECT_EQ(rep->staging_snapshots_rolled_back, 1U);
    EXPECT_EQ(rep->temp_files_purged, 1U);
    EXPECT_EQ(rep->orphan_disk_chunks_removed, 1U);
    EXPECT_TRUE(rep->missing_referenced_chunks.empty());

    // After recovery, diagnosis is clean and prior snapshot verifies 100%
    const auto post_diag = recovery.inspect(*conn, store);
    ASSERT_TRUE(post_diag.has_value());
    EXPECT_FALSE(post_diag->needs_recovery());

    IntegrityVerifier verifier;
    const auto vr = verifier.verify_snapshot(*conn, store, s1->snapshot.id, true);
    ASSERT_TRUE(vr.has_value());
    EXPECT_TRUE(vr->passed);
}

TEST(Phase10Encryption, KeyWrappingAeadChunkStoreAndWrongPasswordRejection) {
    auto created = KeyManager::create_vault_key("correct horse battery staple", true);
    ASSERT_TRUE(created.has_value()) << created.error().format();

    const auto env_json = created->second.to_json();
    const auto env_parsed = KeyEnvelope::from_json(env_json);
    ASSERT_TRUE(env_parsed.has_value());

    // Wrong passphrase rejected
    const auto bad_unlock = KeyManager::unlock_vault_key("wrong passphrase", *env_parsed);
    ASSERT_FALSE(bad_unlock.has_value());
    EXPECT_EQ(bad_unlock.error().code, ErrorCode::AuthenticationFailed);

    // Correct passphrase unlocks master key
    auto good_unlock = KeyManager::unlock_vault_key("correct horse battery staple", *env_parsed);
    ASSERT_TRUE(good_unlock.has_value());

    auto cipher = SodiumAeadCipher::create(std::move(*good_unlock));
    ASSERT_TRUE(cipher.has_value());

    TempDirGuard root("enc_vault");
    const auto vault_dir = root.path() / "vault";
    const auto src_dir = root.path() / "src";
    const auto dst_dir = root.path() / "dst";
    std::filesystem::create_directories(src_dir);
    const std::string secret_text = "Confidential engineering blueprint data " + std::string(8192, 'K');
    {
        std::ofstream(src_dir / "secret.txt", std::ios::binary) << secret_text;
    }

    auto conn = db::SqliteConnection::open(vault_dir / "vault.db");
    ASSERT_TRUE(conn.has_value());
    ASSERT_TRUE(db::MigrationRunner::migrate(*conn).has_value());

    db::SourceRepository src_repo(*conn);
    auto src = src_repo.add(platform::path_to_utf8(src_dir));
    ASSERT_TRUE(src.has_value());

    auto zstd = std::make_shared<ZstdCompressor>(*ZstdCompressor::create(3));
    auto cipher_ptr = std::make_shared<SodiumAeadCipher>(std::move(*cipher));
    ChunkStore encrypted_store(vault_dir, nullptr, zstd, cipher_ptr);
    DedupCoordinator dedup;
    auto chunker = FastCdcChunker::create(ChunkingConfig{4096, 8192, 32768});
    ASSERT_TRUE(chunker.has_value());

    SnapshotEngine snap_engine;
    const auto s1 = snap_engine.create_snapshot(
        *conn, encrypted_store, dedup, *chunker, SnapshotCreateOptions{src->id, "enc-v1"});
    ASSERT_TRUE(s1.has_value()) << s1.error().format();

    // Locked ChunkStore (no cipher) refuses to read encrypted chunks
    ChunkStore locked_store(vault_dir, nullptr, zstd, nullptr);
    db::SnapshotRepository snap_repo(*conn);
    auto entry = snap_repo.find_entry(s1->snapshot.id, "secret.txt");
    ASSERT_TRUE(entry.has_value() && entry->has_value());
    auto fchunks = snap_repo.list_file_chunks((*entry)->id);
    ASSERT_TRUE(fchunks.has_value() && !fchunks->empty());

    const auto locked_read = locked_store.get_chunk((*fchunks)[0].chunk_hash);
    ASSERT_FALSE(locked_read.has_value());
    EXPECT_EQ(locked_read.error().code, ErrorCode::PassphraseRequired);

    // Unlocked ChunkStore verifies and restores cleanly
    RestoreEngine restore_engine;
    RestoreOptions ropts;
    ropts.snapshot_id = s1->snapshot.id;
    ropts.destination_dir = dst_dir;
    const auto rr = restore_engine.restore(*conn, encrypted_store, ropts);
    ASSERT_TRUE(rr.has_value()) << rr.error().format();
    EXPECT_EQ(rr->verified_files, 1U);

    const auto restored = platform::read_file_bytes(dst_dir / "secret.txt");
    ASSERT_TRUE(restored.has_value());
    EXPECT_EQ(std::string(restored->begin(), restored->end()), secret_text);
}

}  // namespace
}  // namespace chronovault
