#pragma once

#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace chronovault {

enum class LogLevel {
    Trace = 0,
    Debug = 1,
    Info = 2,
    Warn = 3,
    Error = 4,
    Critical = 5
};

[[nodiscard]] constexpr std::string_view log_level_name(LogLevel level) noexcept {
    switch (level) {
        case LogLevel::Trace: return "TRACE";
        case LogLevel::Debug: return "DEBUG";
        case LogLevel::Info: return "INFO";
        case LogLevel::Warn: return "WARN";
        case LogLevel::Error: return "ERROR";
        case LogLevel::Critical: return "CRITICAL";
    }
    return "INFO";
}

struct LogField {
    std::string_view key;
    std::string value;
};

struct LogEntry {
    LogLevel level{LogLevel::Info};
    std::string timestamp;
    std::string component;
    std::string message;
    std::vector<std::pair<std::string, std::string>> fields;
};

using LogCallback = std::function<void(const LogEntry&)>;

class Logger {
public:
    explicit Logger(LogLevel min_level = LogLevel::Info, bool log_to_stderr = false);
    ~Logger();

    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;
    Logger(Logger&&) = delete;
    Logger& operator=(Logger&&) = delete;

    void set_level(LogLevel level) noexcept;
    [[nodiscard]] LogLevel level() const noexcept;

    void set_stderr_enabled(bool enabled) noexcept;
    bool set_file_sink(const std::filesystem::path& log_file);
    void set_callback(LogCallback callback);

    void log(
        LogLevel level,
        std::string_view component,
        std::string_view message,
        std::initializer_list<LogField> fields = {});

    void trace(std::string_view component, std::string_view message, std::initializer_list<LogField> fields = {}) {
        log(LogLevel::Trace, component, message, fields);
    }
    void debug(std::string_view component, std::string_view message, std::initializer_list<LogField> fields = {}) {
        log(LogLevel::Debug, component, message, fields);
    }
    void info(std::string_view component, std::string_view message, std::initializer_list<LogField> fields = {}) {
        log(LogLevel::Info, component, message, fields);
    }
    void warn(std::string_view component, std::string_view message, std::initializer_list<LogField> fields = {}) {
        log(LogLevel::Warn, component, message, fields);
    }
    void error(std::string_view component, std::string_view message, std::initializer_list<LogField> fields = {}) {
        log(LogLevel::Error, component, message, fields);
    }
    void critical(std::string_view component, std::string_view message, std::initializer_list<LogField> fields = {}) {
        log(LogLevel::Critical, component, message, fields);
    }

private:
    mutable std::mutex mutex_;
    LogLevel min_level_;
    bool log_to_stderr_;
    std::ofstream file_stream_;
    LogCallback callback_;
};

[[nodiscard]] std::shared_ptr<Logger> make_null_logger();

}  // namespace chronovault
