#pragma once

#include "chronovault/common/Error.hpp"
#include "chronovault/common/Logger.hpp"
#include "chronovault/common/Types.hpp"
#include "chronovault/db/Repositories.hpp"
#include "chronovault/db/SqliteConnection.hpp"
#include "chronovault/storage/ChunkStore.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

namespace chronovault {

enum class ConflictPolicy {
    Abort,
    Skip,
    Overwrite,
    Rename
};

struct RestoreOptions {
    SnapshotId snapshot_id{0};
    std::filesystem::path destination_dir;
    std::string target_relative_path;  // empty = full snapshot; file or dir prefix otherwise
    ConflictPolicy conflict_policy{ConflictPolicy::Abort};
    bool verify_after_restore{true};
    bool strip_target_prefix{false};
};

struct RestoreConflict {
    std::string relative_path;
    std::filesystem::path destination_path;
    std::uint64_t existing_size{0};
};

struct RestoreReport {
    SnapshotId snapshot_id{0};
    std::uint64_t files_restored{0};
    std::uint64_t dirs_created{0};
    std::uint64_t symlinks_restored{0};
    std::uint64_t skipped_conflicts{0};
    std::uint64_t renamed_conflicts{0};
    std::uint64_t bytes_restored{0};
    std::uint64_t verified_files{0};
    std::uint64_t verification_failures{0};
    std::int64_t duration_ms{0};
    std::vector<std::string> warnings;
};

using RestoreProgressCallback = std::function<void(
    std::uint64_t done_files,
    std::uint64_t total_files,
    std::string_view current_path)>;

class RestoreEngine {
public:
    explicit RestoreEngine(std::shared_ptr<Logger> logger = nullptr);

    [[nodiscard]] Result<std::vector<RestoreConflict>> inspect_conflicts(
        db::SqliteConnection& conn,
        const RestoreOptions& options) const;

    [[nodiscard]] Result<RestoreReport> restore(
        db::SqliteConnection& conn,
        const ChunkStore& chunk_store,
        const RestoreOptions& options,
        std::stop_token stop_token = {},
        const RestoreProgressCallback& progress_cb = {}) const;

private:
    std::shared_ptr<Logger> logger_;
};

}  // namespace chronovault
