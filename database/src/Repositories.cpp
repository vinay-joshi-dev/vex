#include "chronovault/db/Repositories.hpp"

#include "chronovault/platform/Platform.hpp"

#include <nlohmann/json.hpp>

#include <cstring>

namespace chronovault::db {
namespace {

std::span<const std::uint8_t> as_span(const Digest& d) noexcept {
    return std::span<const std::uint8_t>{d.data(), d.size()};
}

Digest blob_to_digest(const std::vector<std::uint8_t>& blob) noexcept {
    Digest d{};
    if (blob.size() == kDigestSize) {
        std::memcpy(d.data(), blob.data(), kDigestSize);
    }
    return d;
}

std::string_view status_to_str(SnapshotStatus s) noexcept {
    switch (s) {
        case SnapshotStatus::Staging: return "STAGING";
        case SnapshotStatus::Committed: return "COMMITTED";
        case SnapshotStatus::RolledBack: return "ROLLED_BACK";
    }
    return "STAGING";
}

SnapshotStatus str_to_snapshot_status(std::string_view s) noexcept {
    if (s == "COMMITTED") return SnapshotStatus::Committed;
    if (s == "ROLLED_BACK") return SnapshotStatus::RolledBack;
    return SnapshotStatus::Staging;
}

std::string_view journal_status_to_str(JournalStatus s) noexcept {
    switch (s) {
        case JournalStatus::InProgress: return "IN_PROGRESS";
        case JournalStatus::Committed: return "COMMITTED";
        case JournalStatus::RolledBack: return "ROLLED_BACK";
    }
    return "IN_PROGRESS";
}

JournalStatus str_to_journal_status(std::string_view s) noexcept {
    if (s == "COMMITTED") return JournalStatus::Committed;
    if (s == "ROLLED_BACK") return JournalStatus::RolledBack;
    return JournalStatus::InProgress;
}

SourceRecord read_source_row(const Statement& s) {
    SourceRecord rec;
    rec.id = s.column_int64(0);
    rec.root_path = s.column_text(1);
    const auto ex_json = s.column_text(2);
    if (!ex_json.empty()) {
        const auto parsed = nlohmann::json::parse(ex_json, nullptr, false);
        if (parsed.is_array()) {
            for (const auto& item : parsed) {
                if (item.is_string()) {
                    rec.exclusions.push_back(item.get<std::string>());
                }
            }
        }
    }
    rec.ignore_hidden = s.column_int(3) != 0;
    rec.follow_symlinks = s.column_int(4) != 0;
    rec.added_at = s.column_int64(5);
    if (!s.column_is_null(6)) {
        rec.last_scan_at = s.column_int64(6);
    }
    return rec;
}

SnapshotRecord read_snapshot_row(const Statement& s) {
    SnapshotRecord rec;
    rec.id = s.column_int64(0);
    rec.name = s.column_text(1);
    rec.source_id = s.column_int64(2);
    if (!s.column_is_null(3)) {
        rec.parent_id = s.column_int64(3);
    }
    rec.root_path = s.column_text(4);
    rec.status = str_to_snapshot_status(s.column_text(5));
    if (!s.column_is_null(6)) {
        const auto blob = s.column_blob(6);
        if (blob.size() == kDigestSize) {
            rec.merkle_root = blob_to_digest(blob);
        }
    }
    rec.total_files = static_cast<std::uint64_t>(s.column_int64(7));
    rec.total_dirs = static_cast<std::uint64_t>(s.column_int64(8));
    rec.total_symlinks = static_cast<std::uint64_t>(s.column_int64(9));
    rec.logical_bytes = static_cast<std::uint64_t>(s.column_int64(10));
    rec.unique_bytes = static_cast<std::uint64_t>(s.column_int64(11));
    rec.created_at = s.column_int64(12);
    if (!s.column_is_null(13)) {
        rec.completed_at = s.column_int64(13);
    }
    return rec;
}

}  // namespace

VoidResult VaultMetaRepository::set(std::string_view key, std::string_view value) {
    auto stmt = conn_.prepare(
        "INSERT INTO vault_meta(key, value) VALUES(?, ?) "
        "ON CONFLICT(key) DO UPDATE SET value = excluded.value;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_text(1, key); !r.has_value()) return r;
    if (auto r = stmt->bind_text(2, value); !r.has_value()) return r;
    return stmt->exec();
}

Result<std::optional<std::string>> VaultMetaRepository::get(std::string_view key) {
    auto stmt = conn_.prepare("SELECT value FROM vault_meta WHERE key = ?;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_text(1, key); !r.has_value()) return std::unexpected(r.error());
    auto row = stmt->step();
    if (!row.has_value()) return std::unexpected(row.error());
    if (!*row) return std::nullopt;
    return stmt->column_text(0);
}

Result<SourceRecord> SourceRepository::add(
    std::string_view root_path,
    const std::vector<std::string>& exclusions,
    bool ignore_hidden,
    bool follow_symlinks) {
    const std::string ex_str = nlohmann::json(exclusions).dump();
    const TimestampNs now = platform::now_utc_ns();

    auto stmt = conn_.prepare(
        "INSERT INTO sources(root_path, exclusions_json, ignore_hidden, follow_symlinks, added_at) "
        "VALUES(?, ?, ?, ?, ?);");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_text(1, root_path); !r.has_value()) return std::unexpected(r.error());
    if (auto r = stmt->bind_text(2, ex_str); !r.has_value()) return std::unexpected(r.error());
    if (auto r = stmt->bind_int(3, ignore_hidden ? 1 : 0); !r.has_value()) return std::unexpected(r.error());
    if (auto r = stmt->bind_int(4, follow_symlinks ? 1 : 0); !r.has_value()) return std::unexpected(r.error());
    if (auto r = stmt->bind_int64(5, now); !r.has_value()) return std::unexpected(r.error());
    if (auto r = stmt->exec(); !r.has_value()) return std::unexpected(r.error());

    SourceRecord rec;
    rec.id = conn_.last_insert_rowid();
    rec.root_path = std::string(root_path);
    rec.exclusions = exclusions;
    rec.ignore_hidden = ignore_hidden;
    rec.follow_symlinks = follow_symlinks;
    rec.added_at = now;
    return rec;
}

VoidResult SourceRepository::update_exclusions(
    std::int64_t source_id,
    const std::vector<std::string>& exclusions,
    bool ignore_hidden) {
    auto stmt = conn_.prepare(
        "UPDATE sources SET exclusions_json = ?, ignore_hidden = ? WHERE id = ?;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_text(1, nlohmann::json(exclusions).dump()); !r.has_value()) return r;
    if (auto r = stmt->bind_int(2, ignore_hidden ? 1 : 0); !r.has_value()) return r;
    if (auto r = stmt->bind_int64(3, source_id); !r.has_value()) return r;
    return stmt->exec();
}

VoidResult SourceRepository::update_last_scan(std::int64_t source_id, TimestampNs ts) {
    auto stmt = conn_.prepare("UPDATE sources SET last_scan_at = ? WHERE id = ?;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_int64(1, ts); !r.has_value()) return r;
    if (auto r = stmt->bind_int64(2, source_id); !r.has_value()) return r;
    return stmt->exec();
}

VoidResult SourceRepository::remove(std::int64_t source_id) {
    auto stmt = conn_.prepare("DELETE FROM sources WHERE id = ?;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_int64(1, source_id); !r.has_value()) return r;
    if (auto r = stmt->exec(); !r.has_value()) return r;
    if (conn_.changes() == 0) {
        return fail(ErrorCode::NotFound, "Source not found");
    }
    return {};
}

Result<std::optional<SourceRecord>> SourceRepository::find_by_id(std::int64_t source_id) {
    auto stmt = conn_.prepare(
        "SELECT id, root_path, exclusions_json, ignore_hidden, follow_symlinks, added_at, last_scan_at "
        "FROM sources WHERE id = ?;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_int64(1, source_id); !r.has_value()) return std::unexpected(r.error());
    auto row = stmt->step();
    if (!row.has_value()) return std::unexpected(row.error());
    if (!*row) return std::nullopt;
    return read_source_row(*stmt);
}

Result<std::optional<SourceRecord>> SourceRepository::find_by_path(std::string_view root_path) {
    auto stmt = conn_.prepare(
        "SELECT id, root_path, exclusions_json, ignore_hidden, follow_symlinks, added_at, last_scan_at "
        "FROM sources WHERE root_path = ?;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_text(1, root_path); !r.has_value()) return std::unexpected(r.error());
    auto row = stmt->step();
    if (!row.has_value()) return std::unexpected(row.error());
    if (!*row) return std::nullopt;
    return read_source_row(*stmt);
}

Result<std::vector<SourceRecord>> SourceRepository::list_all() {
    auto stmt = conn_.prepare(
        "SELECT id, root_path, exclusions_json, ignore_hidden, follow_symlinks, added_at, last_scan_at "
        "FROM sources ORDER BY id ASC;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    std::vector<SourceRecord> out;
    while (true) {
        auto row = stmt->step();
        if (!row.has_value()) return std::unexpected(row.error());
        if (!*row) break;
        out.push_back(read_source_row(*stmt));
    }
    return out;
}

Result<bool> ChunkRepository::exists(const Digest& hash) {
    auto stmt = conn_.prepare("SELECT 1 FROM chunks WHERE hash = ? LIMIT 1;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_blob(1, as_span(hash)); !r.has_value()) return std::unexpected(r.error());
    return stmt->step();
}

VoidResult ChunkRepository::insert_if_absent(const ChunkRecord& chunk) {
    auto stmt = conn_.prepare(
        "INSERT OR IGNORE INTO chunks(hash, raw_size, stored_size, flags, ref_count, created_at) "
        "VALUES(?, ?, ?, ?, 0, ?);");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_blob(1, as_span(chunk.hash)); !r.has_value()) return r;
    if (auto r = stmt->bind_int64(2, static_cast<std::int64_t>(chunk.raw_size)); !r.has_value()) return r;
    if (auto r = stmt->bind_int64(3, static_cast<std::int64_t>(chunk.stored_size)); !r.has_value()) return r;
    if (auto r = stmt->bind_int(4, chunk.flags); !r.has_value()) return r;
    if (auto r = stmt->bind_int64(5, chunk.created_at > 0 ? chunk.created_at : platform::now_utc_ns()); !r.has_value()) return r;
    return stmt->exec();
}

Result<std::optional<ChunkRecord>> ChunkRepository::find_by_hash(const Digest& hash) {
    auto stmt = conn_.prepare(
        "SELECT hash, raw_size, stored_size, flags, ref_count, created_at FROM chunks WHERE hash = ?;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_blob(1, as_span(hash)); !r.has_value()) return std::unexpected(r.error());
    auto row = stmt->step();
    if (!row.has_value()) return std::unexpected(row.error());
    if (!*row) return std::nullopt;
    ChunkRecord rec;
    rec.hash = blob_to_digest(stmt->column_blob(0));
    rec.raw_size = static_cast<std::uint64_t>(stmt->column_int64(1));
    rec.stored_size = static_cast<std::uint64_t>(stmt->column_int64(2));
    rec.flags = static_cast<std::uint8_t>(stmt->column_int(3));
    rec.ref_count = stmt->column_int64(4);
    rec.created_at = stmt->column_int64(5);
    return rec;
}

Result<std::vector<Digest>> ChunkRepository::list_all_hashes() {
    auto stmt = conn_.prepare("SELECT hash FROM chunks;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    std::vector<Digest> out;
    while (true) {
        auto row = stmt->step();
        if (!row.has_value()) return std::unexpected(row.error());
        if (!*row) break;
        const auto blob = stmt->column_blob(0);
        if (blob.size() == kDigestSize) {
            out.push_back(blob_to_digest(blob));
        }
    }
    return out;
}

Result<std::vector<ChunkRecord>> ChunkRepository::list_all() {
    auto stmt = conn_.prepare(
        "SELECT hash, raw_size, stored_size, flags, ref_count, created_at FROM chunks;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    std::vector<ChunkRecord> out;
    while (true) {
        auto row = stmt->step();
        if (!row.has_value()) return std::unexpected(row.error());
        if (!*row) break;
        ChunkRecord rec;
        rec.hash = blob_to_digest(stmt->column_blob(0));
        rec.raw_size = static_cast<std::uint64_t>(stmt->column_int64(1));
        rec.stored_size = static_cast<std::uint64_t>(stmt->column_int64(2));
        rec.flags = static_cast<std::uint8_t>(stmt->column_int(3));
        rec.ref_count = stmt->column_int64(4);
        rec.created_at = stmt->column_int64(5);
        out.push_back(rec);
    }
    return out;
}

Result<std::vector<Digest>> ChunkRepository::list_unreferenced_hashes() {
    auto stmt = conn_.prepare("SELECT hash FROM chunks WHERE ref_count <= 0;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    std::vector<Digest> out;
    while (true) {
        auto row = stmt->step();
        if (!row.has_value()) return std::unexpected(row.error());
        if (!*row) break;
        const auto blob = stmt->column_blob(0);
        if (blob.size() == kDigestSize) {
            out.push_back(blob_to_digest(blob));
        }
    }
    return out;
}

VoidResult ChunkRepository::delete_chunk(const Digest& hash) {
    auto stmt = conn_.prepare("DELETE FROM chunks WHERE hash = ? AND ref_count <= 0;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_blob(1, as_span(hash)); !r.has_value()) return r;
    return stmt->exec();
}

Result<std::uint64_t> ChunkRepository::recompute_ref_counts() {
    auto mismatch_stmt = conn_.prepare(
        "SELECT COUNT(*) FROM chunks c WHERE c.ref_count != ("
        "  SELECT COUNT(*) FROM file_chunks fc "
        "  JOIN snapshot_entries se ON se.id = fc.entry_id "
        "  JOIN snapshots s ON s.id = se.snapshot_id "
        "  WHERE fc.chunk_hash = c.hash AND s.status = 'COMMITTED'"
        ");");
    if (!mismatch_stmt.has_value()) return std::unexpected(mismatch_stmt.error());
    auto row = mismatch_stmt->step();
    if (!row.has_value()) return std::unexpected(row.error());
    const auto mismatches = static_cast<std::uint64_t>(*row ? mismatch_stmt->column_int64(0) : 0);

    if (mismatches > 0) {
        if (auto r = conn_.execute(
                "UPDATE chunks SET ref_count = ("
                "  SELECT COUNT(*) FROM file_chunks fc "
                "  JOIN snapshot_entries se ON se.id = fc.entry_id "
                "  JOIN snapshots s ON s.id = se.snapshot_id "
                "  WHERE fc.chunk_hash = chunks.hash AND s.status = 'COMMITTED'"
                ");");
            !r.has_value()) {
            return std::unexpected(r.error());
        }
    }
    return mismatches;
}

Result<StorageStatsRecord> ChunkRepository::get_storage_stats() {
    StorageStatsRecord stats;
    {
        auto stmt = conn_.prepare(
            "SELECT COUNT(*), COALESCE(SUM(stored_size), 0), COALESCE(SUM(raw_size), 0), "
            "COALESCE(SUM(CASE WHEN ref_count <= 0 THEN 1 ELSE 0 END), 0) FROM chunks;");
        if (!stmt.has_value()) return std::unexpected(stmt.error());
        auto row = stmt->step();
        if (!row.has_value()) return std::unexpected(row.error());
        if (*row) {
            stats.unique_chunks = static_cast<std::uint64_t>(stmt->column_int64(0));
            stats.physical_bytes = static_cast<std::uint64_t>(stmt->column_int64(1));
            stats.chunk_raw_bytes = static_cast<std::uint64_t>(stmt->column_int64(2));
            stats.unreferenced_chunks = static_cast<std::uint64_t>(stmt->column_int64(3));
        }
    }
    {
        auto stmt = conn_.prepare(
            "SELECT COUNT(*), COALESCE(SUM(logical_bytes), 0) FROM snapshots WHERE status = 'COMMITTED';");
        if (!stmt.has_value()) return std::unexpected(stmt.error());
        auto row = stmt->step();
        if (!row.has_value()) return std::unexpected(row.error());
        if (*row) {
            stats.total_snapshots = static_cast<std::uint64_t>(stmt->column_int64(0));
            stats.total_logical_bytes = static_cast<std::uint64_t>(stmt->column_int64(1));
        }
    }
    return stats;
}

Result<SnapshotRecord> SnapshotRepository::create_staging(
    std::string_view name,
    std::int64_t source_id,
    std::optional<SnapshotId> parent_id,
    std::string_view root_path) {
    const TimestampNs now = platform::now_utc_ns();
    auto stmt = conn_.prepare(
        "INSERT INTO snapshots(name, source_id, parent_id, root_path, status, created_at) "
        "VALUES(?, ?, ?, ?, 'STAGING', ?);");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_text(1, name); !r.has_value()) return std::unexpected(r.error());
    if (auto r = stmt->bind_int64(2, source_id); !r.has_value()) return std::unexpected(r.error());
    if (parent_id.has_value()) {
        if (auto r = stmt->bind_int64(3, *parent_id); !r.has_value()) return std::unexpected(r.error());
    } else {
        if (auto r = stmt->bind_null(3); !r.has_value()) return std::unexpected(r.error());
    }
    if (auto r = stmt->bind_text(4, root_path); !r.has_value()) return std::unexpected(r.error());
    if (auto r = stmt->bind_int64(5, now); !r.has_value()) return std::unexpected(r.error());
    if (auto r = stmt->exec(); !r.has_value()) return std::unexpected(r.error());

    SnapshotRecord rec;
    rec.id = conn_.last_insert_rowid();
    rec.name = std::string(name);
    rec.source_id = source_id;
    rec.parent_id = parent_id;
    rec.root_path = std::string(root_path);
    rec.status = SnapshotStatus::Staging;
    rec.created_at = now;
    return rec;
}

Result<std::int64_t> SnapshotRepository::insert_entry(const SnapshotEntryRecord& entry) {
    auto stmt = conn_.prepare(
        "INSERT INTO snapshot_entries("
        "snapshot_id, relative_path, entry_type, size_bytes, mtime_ns, permissions, "
        "file_id, symlink_target, file_merkle) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?);");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_int64(1, entry.snapshot_id); !r.has_value()) return std::unexpected(r.error());
    if (auto r = stmt->bind_text(2, entry.relative_path); !r.has_value()) return std::unexpected(r.error());
    if (auto r = stmt->bind_int(3, entry.entry_type); !r.has_value()) return std::unexpected(r.error());
    if (auto r = stmt->bind_int64(4, static_cast<std::int64_t>(entry.size_bytes)); !r.has_value()) return std::unexpected(r.error());
    if (auto r = stmt->bind_int64(5, entry.mtime_ns); !r.has_value()) return std::unexpected(r.error());
    if (auto r = stmt->bind_int64(6, static_cast<std::int64_t>(entry.permissions)); !r.has_value()) return std::unexpected(r.error());
    if (auto r = stmt->bind_int64(7, static_cast<std::int64_t>(entry.file_id)); !r.has_value()) return std::unexpected(r.error());
    if (auto r = stmt->bind_text(8, entry.symlink_target); !r.has_value()) return std::unexpected(r.error());
    if (entry.file_merkle.has_value()) {
        if (auto r = stmt->bind_blob(9, as_span(*entry.file_merkle)); !r.has_value()) return std::unexpected(r.error());
    } else {
        if (auto r = stmt->bind_null(9); !r.has_value()) return std::unexpected(r.error());
    }
    if (auto r = stmt->exec(); !r.has_value()) return std::unexpected(r.error());
    return conn_.last_insert_rowid();
}

VoidResult SnapshotRepository::insert_file_chunks(std::span<const FileChunkRecord> chunks) {
    if (chunks.empty()) {
        return {};
    }
    auto stmt = conn_.prepare(
        "INSERT INTO file_chunks(entry_id, chunk_seq, chunk_hash, offset_in_file, chunk_size) "
        "VALUES(?, ?, ?, ?, ?);");
    if (!stmt.has_value()) return std::unexpected(stmt.error());

    for (const auto& fc : chunks) {
        if (auto r = stmt->bind_int64(1, fc.entry_id); !r.has_value()) return r;
        if (auto r = stmt->bind_int64(2, static_cast<std::int64_t>(fc.chunk_seq)); !r.has_value()) return r;
        if (auto r = stmt->bind_blob(3, as_span(fc.chunk_hash)); !r.has_value()) return r;
        if (auto r = stmt->bind_int64(4, static_cast<std::int64_t>(fc.offset_in_file)); !r.has_value()) return r;
        if (auto r = stmt->bind_int64(5, static_cast<std::int64_t>(fc.chunk_size)); !r.has_value()) return r;
        if (auto r = stmt->exec(); !r.has_value()) return r;
        if (auto r = stmt->reset(); !r.has_value()) return r;
    }
    return {};
}

VoidResult SnapshotRepository::commit_snapshot(
    SnapshotId snapshot_id,
    const Digest& merkle_root,
    std::uint64_t total_files,
    std::uint64_t total_dirs,
    std::uint64_t total_symlinks,
    std::uint64_t logical_bytes,
    std::uint64_t unique_bytes) {
    // Increment chunk ref_counts for all chunks referenced by this snapshot
    {
        auto inc = conn_.prepare(
            "UPDATE chunks SET ref_count = ref_count + ("
            "  SELECT COUNT(*) FROM file_chunks fc "
            "  JOIN snapshot_entries se ON se.id = fc.entry_id "
            "  WHERE se.snapshot_id = ? AND fc.chunk_hash = chunks.hash"
            ") WHERE hash IN ("
            "  SELECT DISTINCT fc.chunk_hash FROM file_chunks fc "
            "  JOIN snapshot_entries se ON se.id = fc.entry_id "
            "  WHERE se.snapshot_id = ?"
            ");");
        if (!inc.has_value()) return std::unexpected(inc.error());
        if (auto r = inc->bind_int64(1, snapshot_id); !r.has_value()) return r;
        if (auto r = inc->bind_int64(2, snapshot_id); !r.has_value()) return r;
        if (auto r = inc->exec(); !r.has_value()) return r;
    }

    auto stmt = conn_.prepare(
        "UPDATE snapshots SET status = 'COMMITTED', merkle_root = ?, "
        "total_files = ?, total_dirs = ?, total_symlinks = ?, "
        "logical_bytes = ?, unique_bytes = ?, completed_at = ? "
        "WHERE id = ? AND status = 'STAGING';");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_blob(1, as_span(merkle_root)); !r.has_value()) return r;
    if (auto r = stmt->bind_int64(2, static_cast<std::int64_t>(total_files)); !r.has_value()) return r;
    if (auto r = stmt->bind_int64(3, static_cast<std::int64_t>(total_dirs)); !r.has_value()) return r;
    if (auto r = stmt->bind_int64(4, static_cast<std::int64_t>(total_symlinks)); !r.has_value()) return r;
    if (auto r = stmt->bind_int64(5, static_cast<std::int64_t>(logical_bytes)); !r.has_value()) return r;
    if (auto r = stmt->bind_int64(6, static_cast<std::int64_t>(unique_bytes)); !r.has_value()) return r;
    if (auto r = stmt->bind_int64(7, platform::now_utc_ns()); !r.has_value()) return r;
    if (auto r = stmt->bind_int64(8, snapshot_id); !r.has_value()) return r;
    if (auto r = stmt->exec(); !r.has_value()) return r;

    if (conn_.changes() == 0) {
        return fail(ErrorCode::InvalidSnapshot, "Snapshot is not in STAGING state", std::to_string(snapshot_id));
    }
    return {};
}

VoidResult SnapshotRepository::mark_rolled_back(SnapshotId snapshot_id) {
    // Delete entries (cascades to file_chunks) and mark ROLLED_BACK
    {
        auto del_entries = conn_.prepare("DELETE FROM snapshot_entries WHERE snapshot_id = ?;");
        if (!del_entries.has_value()) return std::unexpected(del_entries.error());
        if (auto r = del_entries->bind_int64(1, snapshot_id); !r.has_value()) return r;
        if (auto r = del_entries->exec(); !r.has_value()) return r;
    }
    auto stmt = conn_.prepare(
        "UPDATE snapshots SET status = 'ROLLED_BACK', completed_at = ? WHERE id = ?;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_int64(1, platform::now_utc_ns()); !r.has_value()) return r;
    if (auto r = stmt->bind_int64(2, snapshot_id); !r.has_value()) return r;
    return stmt->exec();
}

VoidResult SnapshotRepository::delete_committed_snapshot(SnapshotId snapshot_id) {
    // Decrement ref_count for chunks referenced by this snapshot before cascade delete
    {
        auto dec = conn_.prepare(
            "UPDATE chunks SET ref_count = MAX(0, ref_count - ("
            "  SELECT COUNT(*) FROM file_chunks fc "
            "  JOIN snapshot_entries se ON se.id = fc.entry_id "
            "  WHERE se.snapshot_id = ? AND fc.chunk_hash = chunks.hash"
            ")) WHERE hash IN ("
            "  SELECT DISTINCT fc.chunk_hash FROM file_chunks fc "
            "  JOIN snapshot_entries se ON se.id = fc.entry_id "
            "  WHERE se.snapshot_id = ?"
            ");");
        if (!dec.has_value()) return std::unexpected(dec.error());
        if (auto r = dec->bind_int64(1, snapshot_id); !r.has_value()) return r;
        if (auto r = dec->bind_int64(2, snapshot_id); !r.has_value()) return r;
        if (auto r = dec->exec(); !r.has_value()) return r;
    }

    auto del = conn_.prepare("DELETE FROM snapshots WHERE id = ?;");
    if (!del.has_value()) return std::unexpected(del.error());
    if (auto r = del->bind_int64(1, snapshot_id); !r.has_value()) return r;
    if (auto r = del->exec(); !r.has_value()) return r;
    if (conn_.changes() == 0) {
        return fail(ErrorCode::NotFound, "Snapshot not found", std::to_string(snapshot_id));
    }
    return {};
}

Result<std::optional<SnapshotRecord>> SnapshotRepository::find_by_id(SnapshotId id) {
    auto stmt = conn_.prepare(
        "SELECT id, name, source_id, parent_id, root_path, status, merkle_root, "
        "total_files, total_dirs, total_symlinks, logical_bytes, unique_bytes, "
        "created_at, completed_at FROM snapshots WHERE id = ?;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_int64(1, id); !r.has_value()) return std::unexpected(r.error());
    auto row = stmt->step();
    if (!row.has_value()) return std::unexpected(row.error());
    if (!*row) return std::nullopt;
    return read_snapshot_row(*stmt);
}

Result<std::optional<SnapshotRecord>> SnapshotRepository::find_latest_committed(std::int64_t source_id) {
    auto stmt = conn_.prepare(
        "SELECT id, name, source_id, parent_id, root_path, status, merkle_root, "
        "total_files, total_dirs, total_symlinks, logical_bytes, unique_bytes, "
        "created_at, completed_at FROM snapshots "
        "WHERE source_id = ? AND status = 'COMMITTED' ORDER BY id DESC LIMIT 1;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_int64(1, source_id); !r.has_value()) return std::unexpected(r.error());
    auto row = stmt->step();
    if (!row.has_value()) return std::unexpected(row.error());
    if (!*row) return std::nullopt;
    return read_snapshot_row(*stmt);
}

Result<std::vector<SnapshotRecord>> SnapshotRepository::list_committed() {
    return list_by_status(SnapshotStatus::Committed);
}

Result<std::vector<SnapshotRecord>> SnapshotRepository::list_by_status(SnapshotStatus status) {
    auto stmt = conn_.prepare(
        "SELECT id, name, source_id, parent_id, root_path, status, merkle_root, "
        "total_files, total_dirs, total_symlinks, logical_bytes, unique_bytes, "
        "created_at, completed_at FROM snapshots WHERE status = ? ORDER BY id DESC;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_text(1, status_to_str(status)); !r.has_value()) {
        return std::unexpected(r.error());
    }
    std::vector<SnapshotRecord> out;
    while (true) {
        auto row = stmt->step();
        if (!row.has_value()) return std::unexpected(row.error());
        if (!*row) break;
        out.push_back(read_snapshot_row(*stmt));
    }
    return out;
}

Result<std::vector<SnapshotEntryRecord>> SnapshotRepository::list_entries(SnapshotId snapshot_id) {
    auto stmt = conn_.prepare(
        "SELECT id, snapshot_id, relative_path, entry_type, size_bytes, mtime_ns, "
        "permissions, file_id, symlink_target, file_merkle "
        "FROM snapshot_entries WHERE snapshot_id = ? ORDER BY relative_path ASC;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_int64(1, snapshot_id); !r.has_value()) return std::unexpected(r.error());

    std::vector<SnapshotEntryRecord> out;
    while (true) {
        auto row = stmt->step();
        if (!row.has_value()) return std::unexpected(row.error());
        if (!*row) break;
        SnapshotEntryRecord rec;
        rec.id = stmt->column_int64(0);
        rec.snapshot_id = stmt->column_int64(1);
        rec.relative_path = stmt->column_text(2);
        rec.entry_type = static_cast<std::uint8_t>(stmt->column_int(3));
        rec.size_bytes = static_cast<std::uint64_t>(stmt->column_int64(4));
        rec.mtime_ns = stmt->column_int64(5);
        rec.permissions = static_cast<std::uint32_t>(stmt->column_int64(6));
        rec.file_id = static_cast<std::uint64_t>(stmt->column_int64(7));
        rec.symlink_target = stmt->column_text(8);
        if (!stmt->column_is_null(9)) {
            const auto blob = stmt->column_blob(9);
            if (blob.size() == kDigestSize) {
                rec.file_merkle = blob_to_digest(blob);
            }
        }
        out.push_back(std::move(rec));
    }
    return out;
}

Result<std::optional<SnapshotEntryRecord>> SnapshotRepository::find_entry(
    SnapshotId snapshot_id,
    std::string_view relative_path) {
    auto stmt = conn_.prepare(
        "SELECT id, snapshot_id, relative_path, entry_type, size_bytes, mtime_ns, "
        "permissions, file_id, symlink_target, file_merkle "
        "FROM snapshot_entries WHERE snapshot_id = ? AND relative_path = ?;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_int64(1, snapshot_id); !r.has_value()) return std::unexpected(r.error());
    if (auto r = stmt->bind_text(2, relative_path); !r.has_value()) return std::unexpected(r.error());
    auto row = stmt->step();
    if (!row.has_value()) return std::unexpected(row.error());
    if (!*row) return std::nullopt;

    SnapshotEntryRecord rec;
    rec.id = stmt->column_int64(0);
    rec.snapshot_id = stmt->column_int64(1);
    rec.relative_path = stmt->column_text(2);
    rec.entry_type = static_cast<std::uint8_t>(stmt->column_int(3));
    rec.size_bytes = static_cast<std::uint64_t>(stmt->column_int64(4));
    rec.mtime_ns = stmt->column_int64(5);
    rec.permissions = static_cast<std::uint32_t>(stmt->column_int64(6));
    rec.file_id = static_cast<std::uint64_t>(stmt->column_int64(7));
    rec.symlink_target = stmt->column_text(8);
    if (!stmt->column_is_null(9)) {
        const auto blob = stmt->column_blob(9);
        if (blob.size() == kDigestSize) {
            rec.file_merkle = blob_to_digest(blob);
        }
    }
    return rec;
}

Result<std::vector<FileChunkRecord>> SnapshotRepository::list_file_chunks(std::int64_t entry_id) {
    auto stmt = conn_.prepare(
        "SELECT entry_id, chunk_seq, chunk_hash, offset_in_file, chunk_size "
        "FROM file_chunks WHERE entry_id = ? ORDER BY chunk_seq ASC;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_int64(1, entry_id); !r.has_value()) return std::unexpected(r.error());
    std::vector<FileChunkRecord> out;
    while (true) {
        auto row = stmt->step();
        if (!row.has_value()) return std::unexpected(row.error());
        if (!*row) break;
        FileChunkRecord rec;
        rec.entry_id = stmt->column_int64(0);
        rec.chunk_seq = static_cast<std::uint64_t>(stmt->column_int64(1));
        rec.chunk_hash = blob_to_digest(stmt->column_blob(2));
        rec.offset_in_file = static_cast<std::uint64_t>(stmt->column_int64(3));
        rec.chunk_size = static_cast<std::uint64_t>(stmt->column_int64(4));
        out.push_back(rec);
    }
    return out;
}

Result<std::vector<FileVersionRecord>> SnapshotRepository::list_file_history(std::string_view relative_path) {
    auto stmt = conn_.prepare(
        "SELECT s.id, s.name, s.created_at, se.size_bytes, se.mtime_ns, se.file_merkle "
        "FROM snapshot_entries se "
        "JOIN snapshots s ON s.id = se.snapshot_id "
        "WHERE se.relative_path = ? AND s.status = 'COMMITTED' "
        "ORDER BY s.id DESC;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_text(1, relative_path); !r.has_value()) return std::unexpected(r.error());

    std::vector<FileVersionRecord> out;
    while (true) {
        auto row = stmt->step();
        if (!row.has_value()) return std::unexpected(row.error());
        if (!*row) break;
        FileVersionRecord rec;
        rec.snapshot_id = stmt->column_int64(0);
        rec.snapshot_name = stmt->column_text(1);
        rec.snapshot_created_at = stmt->column_int64(2);
        rec.size_bytes = static_cast<std::uint64_t>(stmt->column_int64(3));
        rec.mtime_ns = stmt->column_int64(4);
        if (!stmt->column_is_null(5)) {
            const auto blob = stmt->column_blob(5);
            if (blob.size() == kDigestSize) {
                rec.file_merkle = blob_to_digest(blob);
            }
        }
        out.push_back(std::move(rec));
    }
    return out;
}

Result<std::int64_t> JournalRepository::begin_operation(
    std::string_view op_type,
    std::optional<SnapshotId> target_snapshot_id,
    std::string_view details_json) {
    const TimestampNs now = platform::now_utc_ns();
    auto stmt = conn_.prepare(
        "INSERT INTO operations_journal(op_type, status, target_snapshot_id, details_json, started_at) "
        "VALUES(?, 'IN_PROGRESS', ?, ?, ?);");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_text(1, op_type); !r.has_value()) return std::unexpected(r.error());
    if (target_snapshot_id.has_value()) {
        if (auto r = stmt->bind_int64(2, *target_snapshot_id); !r.has_value()) return std::unexpected(r.error());
    } else {
        if (auto r = stmt->bind_null(2); !r.has_value()) return std::unexpected(r.error());
    }
    if (auto r = stmt->bind_text(3, details_json); !r.has_value()) return std::unexpected(r.error());
    if (auto r = stmt->bind_int64(4, now); !r.has_value()) return std::unexpected(r.error());
    if (auto r = stmt->exec(); !r.has_value()) return std::unexpected(r.error());
    return conn_.last_insert_rowid();
}

VoidResult JournalRepository::finish_operation(
    std::int64_t journal_id,
    JournalStatus status,
    std::optional<SnapshotId> target_snapshot_id) {
    auto stmt = conn_.prepare(
        "UPDATE operations_journal SET status = ?, target_snapshot_id = COALESCE(?, target_snapshot_id), "
        "finished_at = ? WHERE id = ?;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_text(1, journal_status_to_str(status)); !r.has_value()) return r;
    if (target_snapshot_id.has_value()) {
        if (auto r = stmt->bind_int64(2, *target_snapshot_id); !r.has_value()) return r;
    } else {
        if (auto r = stmt->bind_null(2); !r.has_value()) return r;
    }
    if (auto r = stmt->bind_int64(3, platform::now_utc_ns()); !r.has_value()) return r;
    if (auto r = stmt->bind_int64(4, journal_id); !r.has_value()) return r;
    return stmt->exec();
}

Result<std::vector<JournalRecord>> JournalRepository::list_in_progress() {
    auto stmt = conn_.prepare(
        "SELECT id, op_type, status, target_snapshot_id, details_json, started_at, finished_at "
        "FROM operations_journal WHERE status = 'IN_PROGRESS' ORDER BY id ASC;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    std::vector<JournalRecord> out;
    while (true) {
        auto row = stmt->step();
        if (!row.has_value()) return std::unexpected(row.error());
        if (!*row) break;
        JournalRecord rec;
        rec.id = stmt->column_int64(0);
        rec.op_type = stmt->column_text(1);
        rec.status = str_to_journal_status(stmt->column_text(2));
        if (!stmt->column_is_null(3)) {
            rec.target_snapshot_id = stmt->column_int64(3);
        }
        rec.details_json = stmt->column_text(4);
        rec.started_at = stmt->column_int64(5);
        if (!stmt->column_is_null(6)) {
            rec.finished_at = stmt->column_int64(6);
        }
        out.push_back(std::move(rec));
    }
    return out;
}

Result<std::vector<JournalRecord>> JournalRepository::list_recent(int limit) {
    auto stmt = conn_.prepare(
        "SELECT id, op_type, status, target_snapshot_id, details_json, started_at, finished_at "
        "FROM operations_journal ORDER BY id DESC LIMIT ?;");
    if (!stmt.has_value()) return std::unexpected(stmt.error());
    if (auto r = stmt->bind_int(1, limit); !r.has_value()) return std::unexpected(r.error());
    std::vector<JournalRecord> out;
    while (true) {
        auto row = stmt->step();
        if (!row.has_value()) return std::unexpected(row.error());
        if (!*row) break;
        JournalRecord rec;
        rec.id = stmt->column_int64(0);
        rec.op_type = stmt->column_text(1);
        rec.status = str_to_journal_status(stmt->column_text(2));
        if (!stmt->column_is_null(3)) {
            rec.target_snapshot_id = stmt->column_int64(3);
        }
        rec.details_json = stmt->column_text(4);
        rec.started_at = stmt->column_int64(5);
        if (!stmt->column_is_null(6)) {
            rec.finished_at = stmt->column_int64(6);
        }
        out.push_back(std::move(rec));
    }
    return out;
}

}  // namespace chronovault::db
