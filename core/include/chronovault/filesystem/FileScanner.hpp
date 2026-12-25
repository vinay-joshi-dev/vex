#pragma once

#include "chronovault/common/Error.hpp"
#include "chronovault/common/Logger.hpp"
#include "chronovault/common/Types.hpp"
#include "chronovault/filesystem/ExclusionRules.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <unordered_map>
#include <vector>

namespace chronovault {

enum class EntryType : std::uint8_t {
    RegularFile = 1,
    Directory = 2,
    Symlink = 3
};

enum class ChangeKind : std::uint8_t {
    New = 1,
    Modified = 2,
    Unchanged = 3
};

struct PriorFileState {
    std::uint64_t size_bytes{0};
    TimestampNs mtime_ns{0};
    std::uint32_t permissions{0};
    EntryType type{EntryType::RegularFile};
};

struct ScannedEntry {
    std::string relative_path;
    std::filesystem::path absolute_path;
    EntryType type{EntryType::RegularFile};
    ChangeKind change_kind{ChangeKind::New};
    std::uint64_t size_bytes{0};
    TimestampNs mtime_ns{0};
    std::uint32_t permissions{0};
    std::uint64_t file_id{0};
    std::string symlink_target;
};

struct ScanWarning {
    std::string path;
    ErrorCode code{ErrorCode::IoError};
    std::string message;
};

struct ScanStats {
    std::uint64_t files_scanned{0};
    std::uint64_t dirs_scanned{0};
    std::uint64_t symlinks_scanned{0};
    std::uint64_t unchanged_files{0};
    std::uint64_t changed_or_new_files{0};
    std::uint64_t deleted_files{0};
    std::uint64_t total_bytes{0};
    std::uint64_t warnings_count{0};
    std::int64_t duration_ms{0};
};

struct ScanOptions {
    ExclusionRules exclusions;
    bool follow_symlinks{false};
    std::unordered_map<std::string, PriorFileState> prior_state;
};

struct ScanResult {
    std::filesystem::path root_path;
    std::vector<ScannedEntry> entries;
    std::vector<std::string> deleted_paths;
    std::vector<ScanWarning> warnings;
    ScanStats stats{};
};

using ScanProgressCallback = std::function<void(const ScanStats&, std::string_view current_path)>;

class FileScanner {
public:
    explicit FileScanner(std::shared_ptr<Logger> logger = nullptr);

    [[nodiscard]] Result<ScanResult> scan(
        const std::filesystem::path& root_path,
        const ScanOptions& options = {},
        std::stop_token stop_token = {},
        const ScanProgressCallback& progress_cb = {}) const;

private:
    std::shared_ptr<Logger> logger_;
};

}  // namespace chronovault
