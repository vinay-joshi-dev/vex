#include "chronovault/filesystem/FileScanner.hpp"

#include "chronovault/platform/Platform.hpp"

#include <algorithm>
#include <chrono>
#include <unordered_set>
#include <vector>

namespace chronovault {
namespace {

std::uint32_t perms_to_u32(std::filesystem::perms p) noexcept {
    return static_cast<std::uint32_t>(p) & 0x0FFFU;
}

ChangeKind classify_change(
    const ScannedEntry& entry,
    const std::unordered_map<std::string, PriorFileState>& prior) {
    const auto it = prior.find(entry.relative_path);
    if (it == prior.end()) {
        return ChangeKind::New;
    }
    const auto& prev = it->second;
    if (prev.type == entry.type &&
        prev.size_bytes == entry.size_bytes &&
        prev.mtime_ns == entry.mtime_ns) {
        return ChangeKind::Unchanged;
    }
    return ChangeKind::Modified;
}

}  // namespace

FileScanner::FileScanner(std::shared_ptr<Logger> logger)
    : logger_(logger ? std::move(logger) : make_null_logger()) {}

Result<ScanResult> FileScanner::scan(
    const std::filesystem::path& root_path,
    const ScanOptions& options,
    std::stop_token stop_token,
    const ScanProgressCallback& progress_cb) const {
    const auto start_tp = std::chrono::steady_clock::now();

    std::error_code ec;
    const auto canonical_root = std::filesystem::weakly_canonical(root_path, ec);
    const std::filesystem::path effective_root = ec ? root_path : canonical_root;

    const auto root_status = std::filesystem::symlink_status(effective_root, ec);
    if (ec) {
        return fail(
            ec == std::errc::permission_denied ? ErrorCode::PermissionDenied : ErrorCode::NotFound,
            "Failed to access scan root: " + ec.message(),
            platform::path_to_utf8(effective_root));
    }
    if (!std::filesystem::is_directory(root_status)) {
        return fail(
            ErrorCode::InvalidArgument,
            "Scan root is not a directory",
            platform::path_to_utf8(effective_root));
    }

    ScanResult result;
    result.root_path = effective_root;

    std::vector<std::filesystem::path> dir_stack;
    dir_stack.push_back(effective_root);

    std::unordered_set<std::uint64_t> visited_dirs;
    if (const auto root_id = platform::file_unique_id(effective_root); root_id.has_value()) {
        visited_dirs.insert(*root_id);
    }

    std::unordered_set<std::string> seen_paths;

    while (!dir_stack.empty()) {
        if (stop_token.stop_requested()) {
            return fail(ErrorCode::Cancelled, "Filesystem scan cancelled");
        }

        const auto current_dir = std::move(dir_stack.back());
        dir_stack.pop_back();

        std::filesystem::directory_iterator it(current_dir, ec);
        if (ec) {
            const auto err_code = (ec == std::errc::permission_denied)
                                      ? ErrorCode::PermissionDenied
                                      : ErrorCode::IoError;
            result.warnings.push_back(ScanWarning{
                platform::path_to_utf8(current_dir),
                err_code,
                ec.message(),
            });
            ++result.stats.warnings_count;
            logger_->warn("FileScanner", "Failed to open directory",
                          {{"path", platform::path_to_utf8(current_dir)}, {"err", ec.message()}});
            ec.clear();
            continue;
        }

        for (const auto end_it = std::filesystem::directory_iterator{}; it != end_it; it.increment(ec)) {
            if (stop_token.stop_requested()) {
                return fail(ErrorCode::Cancelled, "Filesystem scan cancelled");
            }
            if (ec) {
                result.warnings.push_back(ScanWarning{
                    platform::path_to_utf8(current_dir),
                    ErrorCode::IoError,
                    ec.message(),
                });
                ++result.stats.warnings_count;
                ec.clear();
                continue;
            }

            const auto& dir_entry = *it;
            const auto& entry_path = dir_entry.path();
            const auto rel_path = entry_path.lexically_relative(effective_root);
            const std::string rel_utf8 = platform::path_to_utf8(rel_path);
            const std::string name_utf8 = platform::path_to_utf8(entry_path.filename());

            const auto lstat = std::filesystem::symlink_status(entry_path, ec);
            if (ec) {
                result.warnings.push_back(ScanWarning{
                    rel_utf8,
                    ec == std::errc::permission_denied ? ErrorCode::PermissionDenied : ErrorCode::IoError,
                    ec.message(),
                });
                ++result.stats.warnings_count;
                ec.clear();
                continue;
            }

            const bool is_symlink = std::filesystem::is_symlink(lstat);
            std::filesystem::file_status effective_stat = lstat;
            if (is_symlink && options.follow_symlinks) {
                effective_stat = std::filesystem::status(entry_path, ec);
                if (ec) {
                    result.warnings.push_back(ScanWarning{rel_utf8, ErrorCode::IoError, ec.message()});
                    ++result.stats.warnings_count;
                    ec.clear();
                    continue;
                }
            }

            const bool is_dir = std::filesystem::is_directory(effective_stat);
            if (options.exclusions.is_excluded(rel_utf8, name_utf8, is_dir)) {
                continue;
            }

            ScannedEntry entry;
            entry.relative_path = rel_utf8;
            entry.absolute_path = entry_path;
            entry.permissions = perms_to_u32(effective_stat.permissions());

            if (const auto fid = platform::file_unique_id(entry_path); fid.has_value()) {
                entry.file_id = *fid;
            }

            if (is_symlink && !options.follow_symlinks) {
                entry.type = EntryType::Symlink;
                const auto target = std::filesystem::read_symlink(entry_path, ec);
                if (ec) {
                    result.warnings.push_back(ScanWarning{rel_utf8, ErrorCode::IoError, ec.message()});
                    ++result.stats.warnings_count;
                    ec.clear();
                    continue;
                }
                entry.symlink_target = platform::path_to_utf8(target);
                entry.change_kind = classify_change(entry, options.prior_state);
                ++result.stats.symlinks_scanned;
                seen_paths.insert(entry.relative_path);
                result.entries.push_back(std::move(entry));
            } else if (is_dir) {
                if (is_symlink && entry.file_id != 0 && !visited_dirs.insert(entry.file_id).second) {
                    result.warnings.push_back(ScanWarning{
                        rel_utf8, ErrorCode::IoError, "Skipping symlink directory cycle"});
                    ++result.stats.warnings_count;
                    continue;
                }
                entry.type = EntryType::Directory;
                const auto mtime = std::filesystem::last_write_time(entry_path, ec);
                if (!ec) {
                    entry.mtime_ns = platform::file_time_to_utc_ns(mtime);
                }
                ec.clear();
                entry.change_kind = classify_change(entry, options.prior_state);
                ++result.stats.dirs_scanned;
                seen_paths.insert(entry.relative_path);
                result.entries.push_back(std::move(entry));
                dir_stack.push_back(entry_path);
            } else if (std::filesystem::is_regular_file(effective_stat)) {
                entry.type = EntryType::RegularFile;
                const auto fsize = std::filesystem::file_size(entry_path, ec);
                if (ec) {
                    result.warnings.push_back(ScanWarning{
                        rel_utf8,
                        ec == std::errc::permission_denied ? ErrorCode::PermissionDenied : ErrorCode::IoError,
                        ec.message(),
                    });
                    ++result.stats.warnings_count;
                    ec.clear();
                    continue;
                }
                const auto mtime = std::filesystem::last_write_time(entry_path, ec);
                if (ec) {
                    result.warnings.push_back(ScanWarning{rel_utf8, ErrorCode::IoError, ec.message()});
                    ++result.stats.warnings_count;
                    ec.clear();
                    continue;
                }
                entry.size_bytes = fsize;
                entry.mtime_ns = platform::file_time_to_utc_ns(mtime);
                entry.change_kind = classify_change(entry, options.prior_state);

                ++result.stats.files_scanned;
                result.stats.total_bytes += entry.size_bytes;
                if (entry.change_kind == ChangeKind::Unchanged) {
                    ++result.stats.unchanged_files;
                } else {
                    ++result.stats.changed_or_new_files;
                }
                seen_paths.insert(entry.relative_path);
                result.entries.push_back(std::move(entry));
            } else {
                result.warnings.push_back(ScanWarning{
                    rel_utf8, ErrorCode::IoError, "Skipping unsupported special filesystem entry"});
                ++result.stats.warnings_count;
                continue;
            }

            if (progress_cb && ((result.stats.files_scanned + result.stats.dirs_scanned) % 100U == 0U)) {
                progress_cb(result.stats, rel_utf8);
            }
        }
    }

    for (const auto& [prior_path, _] : options.prior_state) {
        if (!seen_paths.contains(prior_path)) {
            result.deleted_paths.push_back(prior_path);
        }
    }
    result.stats.deleted_files = result.deleted_paths.size();

    std::sort(result.entries.begin(), result.entries.end(),
              [](const ScannedEntry& a, const ScannedEntry& b) {
                  return a.relative_path < b.relative_path;
              });
    std::sort(result.deleted_paths.begin(), result.deleted_paths.end());

    const auto end_tp = std::chrono::steady_clock::now();
    result.stats.duration_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(end_tp - start_tp).count();

    return result;
}

}  // namespace chronovault
