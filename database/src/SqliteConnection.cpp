#include "chronovault/db/SqliteConnection.hpp"

#include "chronovault/platform/Platform.hpp"

#include <sqlite3.h>

#include <cstring>
#include <utility>

namespace chronovault::db {
namespace {

ErrorCode map_sqlite_rc(int rc) noexcept {
    switch (rc & 0xFF) {
        case SQLITE_BUSY:
        case SQLITE_LOCKED:
            return ErrorCode::DatabaseLocked;
        case SQLITE_FULL:
            return ErrorCode::DiskFull;
        case SQLITE_PERM:
        case SQLITE_READONLY:
            return ErrorCode::PermissionDenied;
        case SQLITE_CORRUPT:
        case SQLITE_NOTADB:
            return ErrorCode::CorruptedData;
        case SQLITE_CONSTRAINT:
            return ErrorCode::AlreadyExists;
        default:
            return ErrorCode::DatabaseError;
    }
}

}  // namespace

Statement::Statement(sqlite3* db, sqlite3_stmt* stmt) noexcept : db_(db), stmt_(stmt) {}

Statement::~Statement() {
    if (stmt_ != nullptr) {
        sqlite3_finalize(stmt_);
        stmt_ = nullptr;
    }
}

Statement::Statement(Statement&& other) noexcept
    : db_(std::exchange(other.db_, nullptr)),
      stmt_(std::exchange(other.stmt_, nullptr)) {}

Statement& Statement::operator=(Statement&& other) noexcept {
    if (this != &other) {
        if (stmt_ != nullptr) {
            sqlite3_finalize(stmt_);
        }
        db_ = std::exchange(other.db_, nullptr);
        stmt_ = std::exchange(other.stmt_, nullptr);
    }
    return *this;
}

VoidResult Statement::bind_int64(int index, std::int64_t value) {
    const int rc = sqlite3_bind_int64(stmt_, index, value);
    if (rc != SQLITE_OK) {
        return fail(map_sqlite_rc(rc), sqlite3_errmsg(db_));
    }
    return {};
}

VoidResult Statement::bind_int(int index, int value) {
    const int rc = sqlite3_bind_int(stmt_, index, value);
    if (rc != SQLITE_OK) {
        return fail(map_sqlite_rc(rc), sqlite3_errmsg(db_));
    }
    return {};
}

VoidResult Statement::bind_text(int index, std::string_view value) {
    const int rc = sqlite3_bind_text(
        stmt_,
        index,
        value.data() != nullptr ? value.data() : "",
        static_cast<int>(value.size()),
        SQLITE_TRANSIENT);
    if (rc != SQLITE_OK) {
        return fail(map_sqlite_rc(rc), sqlite3_errmsg(db_));
    }
    return {};
}

VoidResult Statement::bind_blob(int index, std::span<const std::uint8_t> value) {
    const int rc = sqlite3_bind_blob(
        stmt_,
        index,
        value.empty() ? static_cast<const void*>("") : static_cast<const void*>(value.data()),
        static_cast<int>(value.size()),
        SQLITE_TRANSIENT);
    if (rc != SQLITE_OK) {
        return fail(map_sqlite_rc(rc), sqlite3_errmsg(db_));
    }
    return {};
}

VoidResult Statement::bind_null(int index) {
    const int rc = sqlite3_bind_null(stmt_, index);
    if (rc != SQLITE_OK) {
        return fail(map_sqlite_rc(rc), sqlite3_errmsg(db_));
    }
    return {};
}

Result<bool> Statement::step() {
    const int rc = sqlite3_step(stmt_);
    if (rc == SQLITE_ROW) {
        return true;
    }
    if (rc == SQLITE_DONE) {
        return false;
    }
    return fail(map_sqlite_rc(rc), sqlite3_errmsg(db_));
}

VoidResult Statement::exec() {
    const auto r = step();
    if (!r.has_value()) {
        return std::unexpected(r.error());
    }
    return {};
}

VoidResult Statement::reset() {
    sqlite3_clear_bindings(stmt_);
    const int rc = sqlite3_reset(stmt_);
    if (rc != SQLITE_OK) {
        return fail(map_sqlite_rc(rc), sqlite3_errmsg(db_));
    }
    return {};
}

std::int64_t Statement::column_int64(int col) const noexcept {
    return sqlite3_column_int64(stmt_, col);
}

int Statement::column_int(int col) const noexcept {
    return sqlite3_column_int(stmt_, col);
}

std::string Statement::column_text(int col) const {
    const auto* txt = reinterpret_cast<const char*>(sqlite3_column_text(stmt_, col));
    const int bytes = sqlite3_column_bytes(stmt_, col);
    if (txt == nullptr || bytes <= 0) {
        return {};
    }
    return std::string(txt, static_cast<std::size_t>(bytes));
}

std::vector<std::uint8_t> Statement::column_blob(int col) const {
    const auto* data = static_cast<const std::uint8_t*>(sqlite3_column_blob(stmt_, col));
    const int bytes = sqlite3_column_bytes(stmt_, col);
    if (data == nullptr || bytes <= 0) {
        return {};
    }
    return std::vector<std::uint8_t>(data, data + bytes);
}

bool Statement::column_is_null(int col) const noexcept {
    return sqlite3_column_type(stmt_, col) == SQLITE_NULL;
}

SqliteConnection::SqliteConnection(sqlite3* db) noexcept : db_(db) {}

SqliteConnection::~SqliteConnection() {
    if (db_ != nullptr) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }
}

SqliteConnection::SqliteConnection(SqliteConnection&& other) noexcept
    : db_(std::exchange(other.db_, nullptr)) {}

SqliteConnection& SqliteConnection::operator=(SqliteConnection&& other) noexcept {
    if (this != &other) {
        if (db_ != nullptr) {
            sqlite3_close_v2(db_);
        }
        db_ = std::exchange(other.db_, nullptr);
    }
    return *this;
}

Result<SqliteConnection> SqliteConnection::open(const std::filesystem::path& db_path) {
    std::error_code ec;
    if (db_path.has_parent_path()) {
        std::filesystem::create_directories(db_path.parent_path(), ec);
        if (ec) {
            return fail(ErrorCode::IoError, ec.message(), platform::path_to_utf8(db_path.parent_path()));
        }
    }

    const std::string utf8_path = platform::path_to_utf8(db_path);
    sqlite3* db = nullptr;
    const int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX;
    const int rc = sqlite3_open_v2(utf8_path.c_str(), &db, flags, nullptr);
    if (rc != SQLITE_OK) {
        std::string msg = db != nullptr ? sqlite3_errmsg(db) : "sqlite3_open_v2 failed";
        if (db != nullptr) {
            sqlite3_close_v2(db);
        }
        return fail(map_sqlite_rc(rc), std::move(msg), utf8_path);
    }

    SqliteConnection conn(db);
    sqlite3_busy_timeout(db, 5000);

    if (auto r = conn.execute("PRAGMA foreign_keys = ON;"); !r.has_value()) {
        return std::unexpected(r.error());
    }
    if (auto r = conn.execute("PRAGMA journal_mode = WAL;"); !r.has_value()) {
        return std::unexpected(r.error());
    }
    if (auto r = conn.execute("PRAGMA synchronous = FULL;"); !r.has_value()) {
        return std::unexpected(r.error());
    }
    if (auto r = conn.execute("PRAGMA temp_store = MEMORY;"); !r.has_value()) {
        return std::unexpected(r.error());
    }
    return conn;
}

VoidResult SqliteConnection::execute(std::string_view sql) {
    char* err_msg = nullptr;
    std::string sql_str(sql);
    const int rc = sqlite3_exec(db_, sql_str.c_str(), nullptr, nullptr, &err_msg);
    if (rc != SQLITE_OK) {
        std::string msg = err_msg != nullptr ? err_msg : sqlite3_errmsg(db_);
        if (err_msg != nullptr) {
            sqlite3_free(err_msg);
        }
        return fail(map_sqlite_rc(rc), std::move(msg));
    }
    return {};
}

Result<Statement> SqliteConnection::prepare(std::string_view sql) {
    sqlite3_stmt* stmt = nullptr;
    const int rc = sqlite3_prepare_v2(db_, sql.data(), static_cast<int>(sql.size()), &stmt, nullptr);
    if (rc != SQLITE_OK) {
        return fail(map_sqlite_rc(rc), sqlite3_errmsg(db_), std::string(sql));
    }
    return Statement(db_, stmt);
}

std::int64_t SqliteConnection::last_insert_rowid() const noexcept {
    return sqlite3_last_insert_rowid(db_);
}

int SqliteConnection::changes() const noexcept {
    return sqlite3_changes(db_);
}

ErrorCode SqliteConnection::last_mapped_error(int rc) const noexcept {
    return map_sqlite_rc(rc);
}

std::string SqliteConnection::last_error_message() const {
    return db_ != nullptr ? sqlite3_errmsg(db_) : std::string{};
}

}  // namespace chronovault::db
