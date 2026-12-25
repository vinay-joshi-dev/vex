#include <gtest/gtest.h>

#include "chronovault/common/Error.hpp"
#include "chronovault/common/Logger.hpp"
#include "chronovault/common/Types.hpp"
#include "chronovault/platform/Platform.hpp"

#include <atomic>
#include <filesystem>
#include <vector>

namespace chronovault {
namespace {

class TempDirGuard {
public:
    explicit TempDirGuard(std::string_view name) {
        path_ = std::filesystem::temp_directory_path() /
                ("chronovault_test_" + std::string(name) + "_" +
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

TEST(Phase1Foundation, HexRoundTripAndValidation) {
    Digest d{};
    for (std::size_t i = 0; i < d.size(); ++i) {
        d[i] = static_cast<std::uint8_t>(i * 7U + 3U);
    }
    const auto hex = digest_to_hex(d);
    EXPECT_EQ(hex.size(), kDigestSize * 2);

    const auto decoded = hex_to_digest(hex);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(*decoded, d);

    EXPECT_FALSE(hex_to_digest("too_short").has_value());
    EXPECT_FALSE(hex_to_digest(std::string(64, 'z')).has_value());
}

TEST(Phase1Foundation, ChunkingConfigValidation) {
    ChunkingConfig valid;
    EXPECT_TRUE(valid.is_valid());

    ChunkingConfig non_pow2 = valid;
    non_pow2.avg_size = 50000;
    EXPECT_FALSE(non_pow2.is_valid());

    ChunkingConfig inverted = valid;
    inverted.min_size = valid.avg_size + 1;
    EXPECT_FALSE(inverted.is_valid());
}

TEST(Phase1Foundation, StructuredLoggerFiltersAndWritesSink) {
    TempDirGuard dir("logger");
    const auto log_path = dir.path() / "vault.log";

    Logger logger(LogLevel::Warn, false);
    ASSERT_TRUE(logger.set_file_sink(log_path));

    std::atomic<int> seen{0};
    logger.set_callback([&](const LogEntry& entry) {
        if (entry.level == LogLevel::Error && entry.component == "TestComp") {
            seen.fetch_add(1);
        }
    });

    logger.info("TestComp", "Should be filtered");
    logger.error("TestComp", "Visible error", {{"key", "val"}});

    EXPECT_EQ(seen.load(), 1);
    const auto bytes = platform::read_file_bytes(log_path);
    ASSERT_TRUE(bytes.has_value());
    const std::string content(bytes->begin(), bytes->end());
    EXPECT_EQ(content.find("Should be filtered"), std::string::npos);
    EXPECT_NE(content.find("Visible error"), std::string::npos);
    EXPECT_NE(content.find("key=\"val\""), std::string::npos);
}

TEST(Phase1Foundation, AtomicWriteCreatesAndReplacesSafely) {
    TempDirGuard dir("atomic");
    const auto target = dir.path() / "chunks" / "aa" / "sample.cvc";
    const auto tmp = dir.path() / "tmp";

    const std::vector<std::uint8_t> v1{1, 2, 3, 4, 5};
    ASSERT_TRUE(platform::atomic_write_file(target, v1, tmp).has_value());
    const auto r1 = platform::read_file_bytes(target);
    ASSERT_TRUE(r1.has_value());
    EXPECT_EQ(*r1, v1);

    const std::vector<std::uint8_t> v2{9, 8, 7, 6};
    ASSERT_TRUE(platform::atomic_write_file(target, v2, tmp).has_value());
    const auto r2 = platform::read_file_bytes(target);
    ASSERT_TRUE(r2.has_value());
    EXPECT_EQ(*r2, v2);
    EXPECT_TRUE(std::filesystem::is_empty(tmp));
}

TEST(Phase1Foundation, AdvisoryFileLockPreventsDoubleAcquisition) {
    TempDirGuard dir("lock");
    const auto lock_path = dir.path() / "vault.lock";

    auto first = platform::AdvisoryFileLock::try_acquire(lock_path);
    ASSERT_TRUE(first.has_value());
    EXPECT_TRUE(first->is_locked());

    auto second = platform::AdvisoryFileLock::try_acquire(lock_path);
    ASSERT_FALSE(second.has_value());
    EXPECT_EQ(second.error().code, ErrorCode::VaultLocked);

    first->release();
    EXPECT_FALSE(first->is_locked());

    auto third = platform::AdvisoryFileLock::try_acquire(lock_path);
    ASSERT_TRUE(third.has_value());
}

TEST(Phase1Foundation, Utf8PathRoundTrip) {
    const std::string utf8 = "vault/docs/résumé_2026.txt";
    const auto p = platform::utf8_to_path(utf8);
    EXPECT_EQ(platform::path_to_utf8(p), utf8);
}

}  // namespace
}  // namespace chronovault
