#include <gtest/gtest.h>

#include "chronovault/VaultService.hpp"
#include "chronovault/platform/Platform.hpp"

#include <filesystem>
#include <fstream>
#include <random>
#include <stop_token>
#include <vector>

namespace chronovault {
namespace {

class TempDirGuard {
public:
    explicit TempDirGuard(std::string_view name) {
        path_ = std::filesystem::temp_directory_path() /
                ("chronovault_stress_" + std::string(name) + "_" +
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

TEST(StressPipeline, ManySmallFilesAndLargeRepeatedFileWithWorkers) {
    TempDirGuard root("stress");
    const auto vault_dir = root.path() / "vault";
    const auto src_dir = root.path() / "dataset";
    const auto dst_dir = root.path() / "restored";
    std::filesystem::create_directories(src_dir);

    // 250 small files across 10 subdirectories
    for (int d = 0; d < 10; ++d) {
        const auto sub = src_dir / ("dir_" + std::to_string(d));
        std::filesystem::create_directories(sub);
        for (int f = 0; f < 25; ++f) {
            std::ofstream ofs(sub / ("file_" + std::to_string(f) + ".txt"), std::ios::binary);
            ofs << "Shared header payload for dedup stress test #" << (f % 5) << "\n";
        }
    }

    // 12 MiB file with repeated 64 KiB pseudo-random blocks (tests streaming CDC + dedup + Zstd)
    {
        std::mt19937_64 rng(42ULL);
        std::vector<std::uint8_t> block(64 * 1024);
        for (auto& b : block) {
            b = static_cast<std::uint8_t>(rng() & 0xFFU);
        }
        std::ofstream big(src_dir / "large_repeated.bin", std::ios::binary);
        for (int rep = 0; rep < 192; ++rep) {
            big.write(reinterpret_cast<const char*>(block.data()), static_cast<std::streamsize>(block.size()));
        }
    }

    VaultSettings settings;
    settings.worker_count = 4;
    auto vault_res = VaultService::init_vault(vault_dir, settings);
    ASSERT_TRUE(vault_res.has_value()) << vault_res.error().format();
    auto& vault = **vault_res;

    auto src = vault.add_source(src_dir);
    ASSERT_TRUE(src.has_value());

    const auto snap = vault.create_snapshot(src->id, "stress-1", false, 4);
    ASSERT_TRUE(snap.has_value()) << snap.error().format();
    EXPECT_EQ(snap->snapshot.total_files, 251U);
    EXPECT_GT(snap->dedup_stats.deduplicated_bytes, 8ULL * 1024ULL * 1024ULL);

    const auto verify = vault.verify_vault(true);
    ASSERT_TRUE(verify.has_value());
    EXPECT_TRUE(verify->passed);

    RestoreOptions ropts;
    ropts.snapshot_id = snap->snapshot.id;
    ropts.destination_dir = dst_dir;
    const auto restore = vault.restore(ropts);
    ASSERT_TRUE(restore.has_value()) << restore.error().format();
    EXPECT_EQ(restore->verified_files, 251U);
}

TEST(StressPipeline, CooperativeCancellationRollsBackCleanly) {
    TempDirGuard root("cancel");
    const auto vault_dir = root.path() / "vault";
    const auto src_dir = root.path() / "src";
    std::filesystem::create_directories(src_dir);

    for (int i = 0; i < 40; ++i) {
        std::ofstream(src_dir / ("f" + std::to_string(i) + ".bin"), std::ios::binary)
            << std::string(16384, static_cast<char>('A' + (i % 26)));
    }

    auto vault_res = VaultService::init_vault(vault_dir);
    ASSERT_TRUE(vault_res.has_value());
    auto& vault = **vault_res;
    auto src = vault.add_source(src_dir);
    ASSERT_TRUE(src.has_value());

    std::stop_source ss;
    const auto snap = vault.create_snapshot(
        src->id,
        "will-cancel",
        false,
        2,
        ss.get_token(),
        [&](const SnapshotProgress& p) {
            if (p.files_done >= 5) {
                ss.request_stop();
            }
        });

    if (!snap.has_value()) {
        EXPECT_EQ(snap.error().code, ErrorCode::Cancelled);
        const auto snaps = vault.list_snapshots();
        ASSERT_TRUE(snaps.has_value());
        EXPECT_TRUE(snaps->empty());
        const auto diag = vault.inspect_recovery();
        ASSERT_TRUE(diag.has_value());
        EXPECT_TRUE(diag->in_progress_operations.empty());
        EXPECT_TRUE(diag->staging_snapshots.empty());
    }
}

}  // namespace
}  // namespace chronovault
