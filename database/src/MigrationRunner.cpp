#include "chronovault/db/MigrationRunner.hpp"

#include "chronovault/db/Transaction.hpp"
#include "chronovault/platform/Platform.hpp"

namespace chronovault::db {
namespace {

constexpr std::string_view kMigration001 = R"SQL(
CREATE TABLE IF NOT EXISTS schema_migrations (
    version INTEGER PRIMARY KEY,
    applied_at INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS vault_meta (
    key TEXT PRIMARY KEY,
    value TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS sources (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    root_path TEXT NOT NULL UNIQUE,
    exclusions_json TEXT NOT NULL DEFAULT '[]',
    ignore_hidden INTEGER NOT NULL DEFAULT 0,
    follow_symlinks INTEGER NOT NULL DEFAULT 0,
    added_at INTEGER NOT NULL,
    last_scan_at INTEGER
);

CREATE TABLE IF NOT EXISTS chunks (
    hash BLOB PRIMARY KEY,
    raw_size INTEGER NOT NULL,
    stored_size INTEGER NOT NULL,
    flags INTEGER NOT NULL DEFAULT 0,
    ref_count INTEGER NOT NULL DEFAULT 0,
    created_at INTEGER NOT NULL
);

CREATE INDEX IF NOT EXISTS idx_chunks_ref_count ON chunks(ref_count);

CREATE TABLE IF NOT EXISTS snapshots (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    name TEXT NOT NULL,
    source_id INTEGER NOT NULL REFERENCES sources(id) ON DELETE CASCADE,
    parent_id INTEGER REFERENCES snapshots(id) ON DELETE SET NULL,
    root_path TEXT NOT NULL,
    status TEXT NOT NULL CHECK(status IN ('STAGING', 'COMMITTED', 'ROLLED_BACK')),
    merkle_root BLOB,
    total_files INTEGER NOT NULL DEFAULT 0,
    total_dirs INTEGER NOT NULL DEFAULT 0,
    total_symlinks INTEGER NOT NULL DEFAULT 0,
    logical_bytes INTEGER NOT NULL DEFAULT 0,
    unique_bytes INTEGER NOT NULL DEFAULT 0,
    created_at INTEGER NOT NULL,
    completed_at INTEGER
);

CREATE INDEX IF NOT EXISTS idx_snapshots_source_status
    ON snapshots(source_id, status, created_at);

CREATE TABLE IF NOT EXISTS snapshot_entries (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    snapshot_id INTEGER NOT NULL REFERENCES snapshots(id) ON DELETE CASCADE,
    relative_path TEXT NOT NULL,
    entry_type INTEGER NOT NULL,
    size_bytes INTEGER NOT NULL,
    mtime_ns INTEGER NOT NULL,
    permissions INTEGER NOT NULL,
    file_id INTEGER NOT NULL DEFAULT 0,
    symlink_target TEXT NOT NULL DEFAULT '',
    file_merkle BLOB,
    UNIQUE(snapshot_id, relative_path)
);

CREATE INDEX IF NOT EXISTS idx_snapshot_entries_path
    ON snapshot_entries(relative_path, snapshot_id);

CREATE TABLE IF NOT EXISTS file_chunks (
    entry_id INTEGER NOT NULL REFERENCES snapshot_entries(id) ON DELETE CASCADE,
    chunk_seq INTEGER NOT NULL,
    chunk_hash BLOB NOT NULL REFERENCES chunks(hash),
    offset_in_file INTEGER NOT NULL,
    chunk_size INTEGER NOT NULL,
    PRIMARY KEY(entry_id, chunk_seq)
);

CREATE INDEX IF NOT EXISTS idx_file_chunks_hash
    ON file_chunks(chunk_hash);

CREATE TABLE IF NOT EXISTS operations_journal (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    op_type TEXT NOT NULL,
    status TEXT NOT NULL CHECK(status IN ('IN_PROGRESS', 'COMMITTED', 'ROLLED_BACK')),
    target_snapshot_id INTEGER,
    details_json TEXT NOT NULL DEFAULT '{}',
    started_at INTEGER NOT NULL,
    finished_at INTEGER
);

CREATE INDEX IF NOT EXISTS idx_journal_status ON operations_journal(status);
)SQL";

}  // namespace

Result<int> MigrationRunner::current_version(SqliteConnection& conn) {
    auto check = conn.prepare(
        "SELECT name FROM sqlite_master WHERE type='table' AND name='schema_migrations';");
    if (!check.has_value()) {
        return std::unexpected(check.error());
    }
    auto has_table = check->step();
    if (!has_table.has_value()) {
        return std::unexpected(has_table.error());
    }
    if (!*has_table) {
        return 0;
    }

    auto stmt = conn.prepare("SELECT COALESCE(MAX(version), 0) FROM schema_migrations;");
    if (!stmt.has_value()) {
        return std::unexpected(stmt.error());
    }
    auto row = stmt->step();
    if (!row.has_value()) {
        return std::unexpected(row.error());
    }
    return *row ? stmt->column_int(0) : 0;
}

VoidResult MigrationRunner::migrate(SqliteConnection& conn) {
    auto ver = current_version(conn);
    if (!ver.has_value()) {
        return std::unexpected(ver.error());
    }
    if (*ver >= kLatestVersion) {
        return {};
    }

    auto tx = Transaction::begin(conn, TransactionMode::Immediate);
    if (!tx.has_value()) {
        return std::unexpected(tx.error());
    }

    if (*ver < 1) {
        if (auto r = conn.execute(kMigration001); !r.has_value()) {
            return r;
        }
        auto ins = conn.prepare(
            "INSERT OR IGNORE INTO schema_migrations(version, applied_at) VALUES(1, ?);");
        if (!ins.has_value()) {
            return std::unexpected(ins.error());
        }
        if (auto r = ins->bind_int64(1, platform::now_utc_ns()); !r.has_value()) {
            return r;
        }
        if (auto r = ins->exec(); !r.has_value()) {
            return r;
        }
    }

    return tx->commit();
}

}  // namespace chronovault::db
