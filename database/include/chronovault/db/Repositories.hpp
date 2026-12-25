#pragma once

#include "chronovault/common/Error.hpp"
#include "chronovault/common/Types.hpp"
#include "chronovault/db/SqliteConnection.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace chronovault::db {

struct SourceRecord {
    std::int64_t id{0};
    std::string root_path;
    std::vector<std::string> exclusions;
    bool ignore_hidden{false};
    bool follow_symlinks{false};
    TimestampNs added_at{0};
    std::optional<TimestampNs> last_scan_at;
};

struct ChunkRecord {
    Digest hash{};
    std::uint64_t raw_size{0};
    std::uint64_t stored_size{0};
    std::uint8_t flags{0};
    std::int64_t ref_count{0};
    TimestampNs created_at{0};
};

struct StorageStatsRecord {
    std::uint64_t unique_chunks{0};
    std::uint64_t physical_bytes{0};
    std::uint64_t chunk_raw_bytes{0};
    std::uint64_t total_logical_bytes{0};
    std::uint64_t total_snapshots{0};
    std::uint64_t unreferenced_chunks{0};
};

enum class SnapshotStatus {
    Staging,
    Committed,
    RolledBack
};

struct SnapshotRecord {
    SnapshotId id{0};
    std::string name;
    std::int64_t source_id{0};
    std::optional<SnapshotId> parent_id;
    std::string root_path;
    SnapshotStatus status{SnapshotStatus::Staging};
    std::optional<Digest> merkle_root;
    std::uint64_t total_files{0};
    std::uint64_t total_dirs{0};
    std::uint64_t total_symlinks{0};
    std::uint64_t logical_bytes{0};
    std::uint64_t unique_bytes{0};
    TimestampNs created_at{0};
    std::optional<TimestampNs> completed_at;
};

struct SnapshotEntryRecord {
    std::int64_t id{0};
    SnapshotId snapshot_id{0};
    std::string relative_path;
    std::uint8_t entry_type{1};
    std::uint64_t size_bytes{0};
    TimestampNs mtime_ns{0};
    std::uint32_t permissions{0};
    std::uint64_t file_id{0};
    std::string symlink_target;
    std::optional<Digest> file_merkle;
};

struct FileChunkRecord {
    std::int64_t entry_id{0};
    std::uint64_t chunk_seq{0};
    Digest chunk_hash{};
    std::uint64_t offset_in_file{0};
    std::uint64_t chunk_size{0};
};

struct FileVersionRecord {
    SnapshotId snapshot_id{0};
    std::string snapshot_name;
    TimestampNs snapshot_created_at{0};
    std::uint64_t size_bytes{0};
    TimestampNs mtime_ns{0};
    std::optional<Digest> file_merkle;
};

enum class JournalStatus {
    InProgress,
    Committed,
    RolledBack
};

struct JournalRecord {
    std::int64_t id{0};
    std::string op_type;
    JournalStatus status{JournalStatus::InProgress};
    std::optional<SnapshotId> target_snapshot_id;
    std::string details_json;
    TimestampNs started_at{0};
    std::optional<TimestampNs> finished_at;
};

class VaultMetaRepository {
public:
    explicit VaultMetaRepository(SqliteConnection& conn) noexcept : conn_(conn) {}

    [[nodiscard]] VoidResult set(std::string_view key, std::string_view value);
    [[nodiscard]] Result<std::optional<std::string>> get(std::string_view key);

private:
    SqliteConnection& conn_;
};

class SourceRepository {
public:
    explicit SourceRepository(SqliteConnection& conn) noexcept : conn_(conn) {}

    [[nodiscard]] Result<SourceRecord> add(
        std::string_view root_path,
        const std::vector<std::string>& exclusions = {},
        bool ignore_hidden = false,
        bool follow_symlinks = false);

    [[nodiscard]] VoidResult update_exclusions(
        std::int64_t source_id,
        const std::vector<std::string>& exclusions,
        bool ignore_hidden);

    [[nodiscard]] VoidResult update_last_scan(std::int64_t source_id, TimestampNs ts);
    [[nodiscard]] VoidResult remove(std::int64_t source_id);

    [[nodiscard]] Result<std::optional<SourceRecord>> find_by_id(std::int64_t source_id);
    [[nodiscard]] Result<std::optional<SourceRecord>> find_by_path(std::string_view root_path);
    [[nodiscard]] Result<std::vector<SourceRecord>> list_all();

private:
    SqliteConnection& conn_;
};

class ChunkRepository {
public:
    explicit ChunkRepository(SqliteConnection& conn) noexcept : conn_(conn) {}

    [[nodiscard]] Result<bool> exists(const Digest& hash);
    [[nodiscard]] VoidResult insert_if_absent(const ChunkRecord& chunk);
    [[nodiscard]] Result<std::optional<ChunkRecord>> find_by_hash(const Digest& hash);
    [[nodiscard]] Result<std::vector<Digest>> list_all_hashes();
    [[nodiscard]] Result<std::vector<ChunkRecord>> list_all();
    [[nodiscard]] Result<std::vector<Digest>> list_unreferenced_hashes();
    [[nodiscard]] VoidResult delete_chunk(const Digest& hash);
    [[nodiscard]] Result<std::uint64_t> recompute_ref_counts();
    [[nodiscard]] Result<StorageStatsRecord> get_storage_stats();

private:
    SqliteConnection& conn_;
};

class SnapshotRepository {
public:
    explicit SnapshotRepository(SqliteConnection& conn) noexcept : conn_(conn) {}

    [[nodiscard]] Result<SnapshotRecord> create_staging(
        std::string_view name,
        std::int64_t source_id,
        std::optional<SnapshotId> parent_id,
        std::string_view root_path);

    [[nodiscard]] Result<std::int64_t> insert_entry(const SnapshotEntryRecord& entry);
    [[nodiscard]] VoidResult insert_file_chunks(std::span<const FileChunkRecord> chunks);

    [[nodiscard]] VoidResult commit_snapshot(
        SnapshotId snapshot_id,
        const Digest& merkle_root,
        std::uint64_t total_files,
        std::uint64_t total_dirs,
        std::uint64_t total_symlinks,
        std::uint64_t logical_bytes,
        std::uint64_t unique_bytes);

    [[nodiscard]] VoidResult mark_rolled_back(SnapshotId snapshot_id);
    [[nodiscard]] VoidResult delete_committed_snapshot(SnapshotId snapshot_id);

    [[nodiscard]] Result<std::optional<SnapshotRecord>> find_by_id(SnapshotId id);
    [[nodiscard]] Result<std::optional<SnapshotRecord>> find_latest_committed(std::int64_t source_id);
    [[nodiscard]] Result<std::vector<SnapshotRecord>> list_committed();
    [[nodiscard]] Result<std::vector<SnapshotRecord>> list_by_status(SnapshotStatus status);

    [[nodiscard]] Result<std::vector<SnapshotEntryRecord>> list_entries(SnapshotId snapshot_id);
    [[nodiscard]] Result<std::optional<SnapshotEntryRecord>> find_entry(
        SnapshotId snapshot_id,
        std::string_view relative_path);
    [[nodiscard]] Result<std::vector<FileChunkRecord>> list_file_chunks(std::int64_t entry_id);
    [[nodiscard]] Result<std::vector<FileVersionRecord>> list_file_history(std::string_view relative_path);

private:
    SqliteConnection& conn_;
};

class JournalRepository {
public:
    explicit JournalRepository(SqliteConnection& conn) noexcept : conn_(conn) {}

    [[nodiscard]] Result<std::int64_t> begin_operation(
        std::string_view op_type,
        std::optional<SnapshotId> target_snapshot_id = std::nullopt,
        std::string_view details_json = "{}");

    [[nodiscard]] VoidResult finish_operation(
        std::int64_t journal_id,
        JournalStatus status,
        std::optional<SnapshotId> target_snapshot_id = std::nullopt);

    [[nodiscard]] Result<std::vector<JournalRecord>> list_in_progress();
    [[nodiscard]] Result<std::vector<JournalRecord>> list_recent(int limit = 50);

private:
    SqliteConnection& conn_;
};

}  // namespace chronovault::db
