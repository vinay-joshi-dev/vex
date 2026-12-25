#pragma once

#include "chronovault/common/Error.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct sqlite3;
struct sqlite3_stmt;

namespace chronovault::db {

class Statement {
public:
    ~Statement();

    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;
    Statement(Statement&& other) noexcept;
    Statement& operator=(Statement&& other) noexcept;

    [[nodiscard]] VoidResult bind_int64(int index, std::int64_t value);
    [[nodiscard]] VoidResult bind_int(int index, int value);
    [[nodiscard]] VoidResult bind_text(int index, std::string_view value);
    [[nodiscard]] VoidResult bind_blob(int index, std::span<const std::uint8_t> value);
    [[nodiscard]] VoidResult bind_null(int index);

    // Returns true if a row is available, false on SQLITE_DONE.
    [[nodiscard]] Result<bool> step();
    [[nodiscard]] VoidResult exec();
    [[nodiscard]] VoidResult reset();

    [[nodiscard]] std::int64_t column_int64(int col) const noexcept;
    [[nodiscard]] int column_int(int col) const noexcept;
    [[nodiscard]] std::string column_text(int col) const;
    [[nodiscard]] std::vector<std::uint8_t> column_blob(int col) const;
    [[nodiscard]] bool column_is_null(int col) const noexcept;

private:
    friend class SqliteConnection;
    Statement(sqlite3* db, sqlite3_stmt* stmt) noexcept;

    sqlite3* db_{nullptr};
    sqlite3_stmt* stmt_{nullptr};
};

class SqliteConnection {
public:
    ~SqliteConnection();

    SqliteConnection(const SqliteConnection&) = delete;
    SqliteConnection& operator=(const SqliteConnection&) = delete;
    SqliteConnection(SqliteConnection&& other) noexcept;
    SqliteConnection& operator=(SqliteConnection&& other) noexcept;

    [[nodiscard]] static Result<SqliteConnection> open(const std::filesystem::path& db_path);

    [[nodiscard]] VoidResult execute(std::string_view sql);
    [[nodiscard]] Result<Statement> prepare(std::string_view sql);

    [[nodiscard]] std::int64_t last_insert_rowid() const noexcept;
    [[nodiscard]] int changes() const noexcept;

    [[nodiscard]] ErrorCode last_mapped_error(int rc) const noexcept;
    [[nodiscard]] std::string last_error_message() const;

private:
    explicit SqliteConnection(sqlite3* db) noexcept;
    sqlite3* db_{nullptr};
};

}  // namespace chronovault::db
