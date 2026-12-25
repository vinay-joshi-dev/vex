#pragma once

#include "chronovault/common/Error.hpp"
#include "chronovault/common/Types.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace chronovault::platform {

[[nodiscard]] std::string path_to_utf8(const std::filesystem::path& path);
[[nodiscard]] std::filesystem::path utf8_to_path(std::string_view utf8);

[[nodiscard]] TimestampNs now_utc_ns() noexcept;
[[nodiscard]] TimestampNs file_time_to_utc_ns(std::filesystem::file_time_type ft) noexcept;
[[nodiscard]] std::filesystem::file_time_type utc_ns_to_file_time(TimestampNs ns) noexcept;

[[nodiscard]] Result<std::uint64_t> file_unique_id(const std::filesystem::path& path);

[[nodiscard]] VoidResult atomic_write_file(
    const std::filesystem::path& target_path,
    std::span<const std::uint8_t> data,
    const std::filesystem::path& temp_dir);

[[nodiscard]] VoidResult sync_directory(const std::filesystem::path& dir_path);

[[nodiscard]] Result<std::vector<std::uint8_t>> read_file_bytes(const std::filesystem::path& path);

class AdvisoryFileLock {
public:
    ~AdvisoryFileLock();

    AdvisoryFileLock(const AdvisoryFileLock&) = delete;
    AdvisoryFileLock& operator=(const AdvisoryFileLock&) = delete;
    AdvisoryFileLock(AdvisoryFileLock&& other) noexcept;
    AdvisoryFileLock& operator=(AdvisoryFileLock&& other) noexcept;

    [[nodiscard]] static Result<AdvisoryFileLock> try_acquire(const std::filesystem::path& lock_file);

    void release() noexcept;
    [[nodiscard]] bool is_locked() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    explicit AdvisoryFileLock(std::unique_ptr<Impl> impl) noexcept;
};

}  // namespace chronovault::platform
