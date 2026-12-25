#include "chronovault/common/Logger.hpp"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <iomanip>
#include <sstream>

namespace chronovault {
namespace {

std::string format_utc_timestamp() {
    const auto now = std::chrono::system_clock::now();
    const auto secs = std::chrono::time_point_cast<std::chrono::seconds>(now);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - secs).count();
    const std::time_t tt = std::chrono::system_clock::to_time_t(secs);
    std::tm utc_tm{};
#if defined(_WIN32)
    gmtime_s(&utc_tm, &tt);
#else
    gmtime_r(&tt, &utc_tm);
#endif
    std::ostringstream oss;
    oss << std::put_time(&utc_tm, "%Y-%m-%dT%H:%M:%S")
        << '.' << std::setw(3) << std::setfill('0') << ms << 'Z';
    return oss.str();
}

std::string format_line(const LogEntry& entry) {
    std::string line;
    line.reserve(128);
    line += entry.timestamp;
    line += " [";
    line += log_level_name(entry.level);
    line += "] ";
    line += entry.component;
    line += ": ";
    line += entry.message;
    for (const auto& [k, v] : entry.fields) {
        line += ' ';
        line += k;
        line += '=';
        line += '"';
        for (char c : v) {
            if (c == '"' || c == '\\') {
                line += '\\';
            }
            line += c;
        }
        line += '"';
    }
    line += '\n';
    return line;
}

}  // namespace

Logger::Logger(LogLevel min_level, bool log_to_stderr)
    : min_level_(min_level), log_to_stderr_(log_to_stderr) {}

Logger::~Logger() {
    std::lock_guard lock(mutex_);
    if (file_stream_.is_open()) {
        file_stream_.flush();
    }
}

void Logger::set_level(LogLevel level) noexcept {
    std::lock_guard lock(mutex_);
    min_level_ = level;
}

LogLevel Logger::level() const noexcept {
    std::lock_guard lock(mutex_);
    return min_level_;
}

void Logger::set_stderr_enabled(bool enabled) noexcept {
    std::lock_guard lock(mutex_);
    log_to_stderr_ = enabled;
}

bool Logger::set_file_sink(const std::filesystem::path& log_file) {
    std::lock_guard lock(mutex_);
    std::error_code ec;
    if (log_file.has_parent_path()) {
        std::filesystem::create_directories(log_file.parent_path(), ec);
    }
    file_stream_.close();
    file_stream_.open(log_file, std::ios::out | std::ios::app);
    return file_stream_.is_open();
}

void Logger::set_callback(LogCallback callback) {
    std::lock_guard lock(mutex_);
    callback_ = std::move(callback);
}

void Logger::log(
    LogLevel level,
    std::string_view component,
    std::string_view message,
    std::initializer_list<LogField> fields) {
    LogCallback cb_copy;
    LogEntry entry;
    {
        std::lock_guard lock(mutex_);
        if (static_cast<int>(level) < static_cast<int>(min_level_)) {
            return;
        }
        entry.level = level;
        entry.timestamp = format_utc_timestamp();
        entry.component = std::string(component);
        entry.message = std::string(message);
        entry.fields.reserve(fields.size());
        for (const auto& f : fields) {
            entry.fields.emplace_back(std::string(f.key), f.value);
        }

        const std::string line = format_line(entry);
        if (log_to_stderr_) {
            std::fwrite(line.data(), 1, line.size(), stderr);
        }
        if (file_stream_.is_open()) {
            file_stream_.write(line.data(), static_cast<std::streamsize>(line.size()));
            if (static_cast<int>(level) >= static_cast<int>(LogLevel::Warn)) {
                file_stream_.flush();
            }
        }
        cb_copy = callback_;
    }

    if (cb_copy) {
        cb_copy(entry);
    }
}

std::shared_ptr<Logger> make_null_logger() {
    return std::make_shared<Logger>(LogLevel::Critical, false);
}

}  // namespace chronovault
