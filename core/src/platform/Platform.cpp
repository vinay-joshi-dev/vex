#include "chronovault/platform/Platform.hpp"

#include <atomic>
#include <chrono>
#include <fstream>
#include <random>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace chronovault::platform {
namespace {

std::atomic<std::uint64_t> g_temp_counter{1};

std::string unique_temp_filename() {
    static thread_local std::mt19937_64 rng{std::random_device{}()};
    const std::uint64_t seq = g_temp_counter.fetch_add(1, std::memory_order_relaxed);
    const std::uint64_t rnd = rng();
    return "cv_" + std::to_string(seq) + "_" + std::to_string(rnd) + ".tmp";
}

#if defined(_WIN32)
ErrorCode map_win32_error(DWORD err) noexcept {
    switch (err) {
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:
            return ErrorCode::NotFound;
        case ERROR_ACCESS_DENIED:
            return ErrorCode::PermissionDenied;
        case ERROR_DISK_FULL:
        case ERROR_HANDLE_DISK_FULL:
            return ErrorCode::DiskFull;
        case ERROR_SHARING_VIOLATION:
        case ERROR_LOCK_VIOLATION:
            return ErrorCode::VaultLocked;
        default:
            return ErrorCode::IoError;
    }
}

std::string format_win32_message(DWORD err) {
    LPWSTR buf = nullptr;
    const DWORD len = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,
        err,
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&buf),
        0,
        nullptr);
    std::string out;
    if (len > 0 && buf != nullptr) {
        const int utf8_len = WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(len), nullptr, 0, nullptr, nullptr);
        if (utf8_len > 0) {
            out.resize(static_cast<std::size_t>(utf8_len));
            WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(len), out.data(), utf8_len, nullptr, nullptr);
        }
        LocalFree(buf);
    }
    while (!out.empty() && (out.back() == '\r' || out.back() == '\n' || out.back() == ' ')) {
        out.pop_back();
    }
    if (out.empty()) {
        out = "Win32 error " + std::to_string(err);
    }
    return out;
}
#else
ErrorCode map_errno(int err) noexcept {
    switch (err) {
        case ENOENT:
            return ErrorCode::NotFound;
        case EACCES:
        case EPERM:
            return ErrorCode::PermissionDenied;
        case ENOSPC:
        case EDQUOT:
            return ErrorCode::DiskFull;
        case EWOULDBLOCK:
#if EAGAIN != EWOULDBLOCK
        case EAGAIN:
#endif
            return ErrorCode::VaultLocked;
        default:
            return ErrorCode::IoError;
    }
}
#endif

}  // namespace

std::string path_to_utf8(const std::filesystem::path& path) {
    const auto u8 = path.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::filesystem::path utf8_to_path(std::string_view utf8) {
    std::u8string u8(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size());
    return std::filesystem::path(std::move(u8));
}

TimestampNs now_utc_ns() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

TimestampNs file_time_to_utc_ns(std::filesystem::file_time_type ft) noexcept {
    const auto sys_tp = std::chrono::clock_cast<std::chrono::system_clock>(ft);
    return std::chrono::duration_cast<std::chrono::nanoseconds>(sys_tp.time_since_epoch()).count();
}

std::filesystem::file_time_type utc_ns_to_file_time(TimestampNs ns) noexcept {
    const auto sys_tp = std::chrono::system_clock::time_point(
        std::chrono::duration_cast<std::chrono::system_clock::duration>(std::chrono::nanoseconds(ns)));
    return std::chrono::clock_cast<std::filesystem::file_time_type::clock>(sys_tp);
}

Result<std::uint64_t> file_unique_id(const std::filesystem::path& path) {
#if defined(_WIN32)
    HANDLE h = CreateFileW(
        path.c_str(),
        0,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        return fail(map_win32_error(err), format_win32_message(err), path_to_utf8(path));
    }
    BY_HANDLE_FILE_INFORMATION info{};
    const BOOL ok = GetFileInformationByHandle(h, &info);
    const DWORD err = GetLastError();
    CloseHandle(h);
    if (!ok) {
        return fail(map_win32_error(err), format_win32_message(err), path_to_utf8(path));
    }
    const std::uint64_t combined =
        (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32U) |
        static_cast<std::uint64_t>(info.nFileIndexLow);
    return combined ^ (static_cast<std::uint64_t>(info.dwVolumeSerialNumber) << 48U);
#else
    struct stat st{};
    if (::lstat(path.c_str(), &st) != 0) {
        const int err = errno;
        return fail(map_errno(err), std::strerror(err), path_to_utf8(path));
    }
    return static_cast<std::uint64_t>(st.st_ino) ^
           (static_cast<std::uint64_t>(st.st_dev) << 48U);
#endif
}

VoidResult atomic_write_file(
    const std::filesystem::path& target_path,
    std::span<const std::uint8_t> data,
    const std::filesystem::path& temp_dir) {
    std::error_code ec;
    if (target_path.has_parent_path()) {
        std::filesystem::create_directories(target_path.parent_path(), ec);
        if (ec) {
            return fail(ErrorCode::IoError, ec.message(), path_to_utf8(target_path.parent_path()));
        }
    }
    std::filesystem::create_directories(temp_dir, ec);
    if (ec) {
        return fail(ErrorCode::IoError, ec.message(), path_to_utf8(temp_dir));
    }

    const std::filesystem::path tmp_path = temp_dir / unique_temp_filename();

#if defined(_WIN32)
    HANDLE h = CreateFileW(
        tmp_path.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        return fail(map_win32_error(err), format_win32_message(err), path_to_utf8(tmp_path));
    }

    std::size_t offset = 0;
    while (offset < data.size()) {
        const std::size_t remaining = data.size() - offset;
        const DWORD chunk = static_cast<DWORD>(remaining > 0x40000000ULL ? 0x40000000ULL : remaining);
        DWORD written = 0;
        if (!WriteFile(h, data.data() + offset, chunk, &written, nullptr)) {
            const DWORD err = GetLastError();
            CloseHandle(h);
            std::filesystem::remove(tmp_path, ec);
            return fail(map_win32_error(err), format_win32_message(err), path_to_utf8(tmp_path));
        }
        offset += written;
    }

    if (!FlushFileBuffers(h)) {
        const DWORD err = GetLastError();
        CloseHandle(h);
        std::filesystem::remove(tmp_path, ec);
        return fail(map_win32_error(err), format_win32_message(err), path_to_utf8(tmp_path));
    }
    CloseHandle(h);

    if (!MoveFileExW(
            tmp_path.c_str(),
            target_path.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD err = GetLastError();
        std::filesystem::remove(tmp_path, ec);
        return fail(map_win32_error(err), format_win32_message(err), path_to_utf8(target_path));
    }
    return {};
#else
    const int fd = ::open(tmp_path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) {
        const int err = errno;
        return fail(map_errno(err), std::strerror(err), path_to_utf8(tmp_path));
    }

    std::size_t offset = 0;
    while (offset < data.size()) {
        const ssize_t n = ::write(fd, data.data() + offset, data.size() - offset);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            const int err = errno;
            ::close(fd);
            std::filesystem::remove(tmp_path, ec);
            return fail(map_errno(err), std::strerror(err), path_to_utf8(tmp_path));
        }
        offset += static_cast<std::size_t>(n);
    }

    if (::fsync(fd) != 0) {
        const int err = errno;
        ::close(fd);
        std::filesystem::remove(tmp_path, ec);
        return fail(map_errno(err), std::strerror(err), path_to_utf8(tmp_path));
    }
    ::close(fd);

    if (::rename(tmp_path.c_str(), target_path.c_str()) != 0) {
        const int err = errno;
        std::filesystem::remove(tmp_path, ec);
        return fail(map_errno(err), std::strerror(err), path_to_utf8(target_path));
    }

    if (target_path.has_parent_path()) {
        return sync_directory(target_path.parent_path());
    }
    return {};
#endif
}

VoidResult sync_directory(const std::filesystem::path& dir_path) {
#if defined(_WIN32)
    (void)dir_path;
    return {};
#else
    const int fd = ::open(dir_path.c_str(), O_RDONLY | O_DIRECTORY);
    if (fd < 0) {
        const int err = errno;
        return fail(map_errno(err), std::strerror(err), path_to_utf8(dir_path));
    }
    const int rc = ::fsync(fd);
    const int err = errno;
    ::close(fd);
    if (rc != 0 && err != EINVAL) {
        return fail(map_errno(err), std::strerror(err), path_to_utf8(dir_path));
    }
    return {};
#endif
}

Result<std::vector<std::uint8_t>> read_file_bytes(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) {
        return fail(ErrorCode::IoError, "Unable to open file for reading", path_to_utf8(path));
    }
    const auto end_pos = ifs.tellg();
    if (end_pos < 0) {
        return fail(ErrorCode::IoError, "Failed to determine file size", path_to_utf8(path));
    }
    const auto size = static_cast<std::size_t>(end_pos);
    ifs.seekg(0, std::ios::beg);
    std::vector<std::uint8_t> buf(size);
    if (size > 0 && !ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(size))) {
        return fail(ErrorCode::IoError, "Failed to read file contents", path_to_utf8(path));
    }
    return buf;
}

struct AdvisoryFileLock::Impl {
    std::filesystem::path lock_path;
#if defined(_WIN32)
    HANDLE handle{INVALID_HANDLE_VALUE};
#else
    int fd{-1};
#endif

    void unlock() noexcept {
#if defined(_WIN32)
        if (handle != INVALID_HANDLE_VALUE) {
            OVERLAPPED ov{};
            UnlockFileEx(handle, 0, 1, 0, &ov);
            CloseHandle(handle);
            handle = INVALID_HANDLE_VALUE;
        }
#else
        if (fd >= 0) {
            ::flock(fd, LOCK_UN);
            ::close(fd);
            fd = -1;
        }
#endif
    }

    ~Impl() { unlock(); }
};

AdvisoryFileLock::AdvisoryFileLock(std::unique_ptr<Impl> impl) noexcept
    : impl_(std::move(impl)) {}

AdvisoryFileLock::~AdvisoryFileLock() = default;
AdvisoryFileLock::AdvisoryFileLock(AdvisoryFileLock&& other) noexcept = default;
AdvisoryFileLock& AdvisoryFileLock::operator=(AdvisoryFileLock&& other) noexcept = default;

Result<AdvisoryFileLock> AdvisoryFileLock::try_acquire(const std::filesystem::path& lock_file) {
    std::error_code ec;
    if (lock_file.has_parent_path()) {
        std::filesystem::create_directories(lock_file.parent_path(), ec);
        if (ec) {
            return fail(ErrorCode::IoError, ec.message(), path_to_utf8(lock_file.parent_path()));
        }
    }

    auto impl = std::make_unique<Impl>();
    impl->lock_path = lock_file;

#if defined(_WIN32)
    impl->handle = CreateFileW(
        lock_file.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (impl->handle == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        return fail(map_win32_error(err), format_win32_message(err), path_to_utf8(lock_file));
    }

    OVERLAPPED ov{};
    if (!LockFileEx(
            impl->handle,
            LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY,
            0,
            1,
            0,
            &ov)) {
        const DWORD err = GetLastError();
        CloseHandle(impl->handle);
        impl->handle = INVALID_HANDLE_VALUE;
        return fail(
            ErrorCode::VaultLocked,
            "Vault is currently locked by another ChronoVault process (" + format_win32_message(err) + ")",
            path_to_utf8(lock_file));
    }
#else
    impl->fd = ::open(lock_file.c_str(), O_RDWR | O_CREAT, 0644);
    if (impl->fd < 0) {
        const int err = errno;
        return fail(map_errno(err), std::strerror(err), path_to_utf8(lock_file));
    }
    if (::flock(impl->fd, LOCK_EX | LOCK_NB) != 0) {
        const int err = errno;
        ::close(impl->fd);
        impl->fd = -1;
        return fail(
            ErrorCode::VaultLocked,
            std::string("Vault is currently locked by another ChronoVault process (") + std::strerror(err) + ")",
            path_to_utf8(lock_file));
    }
#endif

    return AdvisoryFileLock(std::move(impl));
}

void AdvisoryFileLock::release() noexcept {
    if (impl_) {
        impl_->unlock();
    }
}

bool AdvisoryFileLock::is_locked() const noexcept {
#if defined(_WIN32)
    return impl_ && impl_->handle != INVALID_HANDLE_VALUE;
#else
    return impl_ && impl_->fd >= 0;
#endif
}

}  // namespace chronovault::platform
