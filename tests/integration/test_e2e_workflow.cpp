#include <gtest/gtest.h>

#include "chronovault/VaultService.hpp"
#include "chronovault/cli/CliApp.hpp"
#include "chronovault/platform/Platform.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>
#include <vector>

namespace chronovault {
namespace {

class TempDirGuard {
public:
    explicit TempDirGuard(std::string_view name) {
        path_ = std::filesystem::temp_directory_path() /
                ("chronovault_e2e_" + std::string(name) + "_" +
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

int run_cli(const std::vector<std::string>& args_owned, std::string& stdout_str, std::string& stderr_str) {
    std::vector<std::string_view> views;
    views.reserve(args_owned.size());
    for (const auto& s : args_owned) {
        views.emplace_back(s);
    }
    std::ostringstream out;
    std::ostringstream err;
    const int rc = cli::CliApp::run(views, out, err);
    stdout_str = out.str();
    stderr_str = err.str();
    return rc;
}

TEST(IntegrationE2E, CompleteCliAndVaultWorkflow) {
    TempDirGuard root("cli_e2e");
    const std::string vault_str = platform::path_to_utf8(root.path() / "vault");
    const auto src_dir = root.path() / "docs";
    const auto restore_dir = root.path() / "restored";
    std::filesystem::create_directories(src_dir / "notes");

    {
        std::ofstream(src_dir / "notes" / "plan.txt") << "Version 1 plan: " << std::string(12000, 'P');
        std::ofstream(src_dir / "readme.md") << "# ChronoVault E2E";
    }

    std::string out, err;
    ASSERT_EQ(run_cli({"chronovault", "init", vault_str, "--json"}, out, err), 0) << err;
    EXPECT_TRUE(nlohmann::json::parse(out)["ok"].get<bool>());

    ASSERT_EQ(run_cli({"chronovault", "add-source", platform::path_to_utf8(src_dir),
                       "--vault", vault_str, "--json"}, out, err), 0) << err;

    ASSERT_EQ(run_cli({"chronovault", "scan", "--vault", vault_str, "--json"}, out, err), 0) << err;
    EXPECT_EQ(nlohmann::json::parse(out)["files"].get<int>(), 2);

    ASSERT_EQ(run_cli({"chronovault", "snapshot", "--vault", vault_str, "--name", "Before upgrade", "--json"},
                      out, err), 0) << err;
    const auto s1_id = nlohmann::json::parse(out)["snapshot_id"].get<std::int64_t>();

    // Modify plan.txt and add extra.txt
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    {
        std::ofstream(src_dir / "notes" / "plan.txt") << "Version 2 plan updated: " << std::string(15000, 'Q');
        std::ofstream(src_dir / "extra.txt") << "Extra file";
    }

    ASSERT_EQ(run_cli({"chronovault", "snapshot", "--vault", vault_str, "--name", "After upgrade", "--json"},
                      out, err), 0) << err;
    const auto s2_id = nlohmann::json::parse(out)["snapshot_id"].get<std::int64_t>();

    // Compare snapshots
    ASSERT_EQ(run_cli({"chronovault", "diff", std::to_string(s1_id), std::to_string(s2_id),
                       "--vault", vault_str, "--json"}, out, err), 0) << err;
    const auto diff_j = nlohmann::json::parse(out);
    EXPECT_EQ(diff_j["added"].size(), 1U);
    EXPECT_EQ(diff_j["modified"].size(), 1U);

    // Restore older version (s1) to a different destination
    ASSERT_EQ(run_cli({"chronovault", "restore", std::to_string(s1_id),
                       "--destination", platform::path_to_utf8(restore_dir),
                       "--vault", vault_str, "--json"}, out, err), 0) << err;
    const auto rest_j = nlohmann::json::parse(out);
    EXPECT_EQ(rest_j["verified_files"].get<int>(), 2);
    EXPECT_FALSE(std::filesystem::exists(restore_dir / "extra.txt"));

    // Verify full vault
    ASSERT_EQ(run_cli({"chronovault", "verify", "--vault", vault_str, "--json"}, out, err), 0) << err;
    EXPECT_TRUE(nlohmann::json::parse(out)["ok"].get<bool>());

    // Status & stats
    ASSERT_EQ(run_cli({"chronovault", "status", "--vault", vault_str, "--json"}, out, err), 0) << err;
    EXPECT_EQ(nlohmann::json::parse(out)["snapshots"].get<int>(), 2);
}

}  // namespace
}  // namespace chronovault
