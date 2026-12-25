#pragma once

#include "chronovault/common/Error.hpp"
#include "chronovault/common/Logger.hpp"
#include "chronovault/common/Types.hpp"
#include "chronovault/db/Repositories.hpp"
#include "chronovault/db/SqliteConnection.hpp"
#include "chronovault/storage/ChunkStore.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

namespace chronovault {

struct IntegrityIssue {
    SnapshotId snapshot_id{0};
    std::string relative_path;
    std::string chunk_hex;
    ErrorCode error_code{ErrorCode::CorruptedData};
    std::string detail;
};

struct VerificationReport {
    SnapshotId snapshot_id{0};
    bool passed{true};
    std::uint64_t files_checked{0};
    std::uint64_t chunks_checked{0};
    std::uint64_t missing_chunks{0};
    std::uint64_t corrupted_chunks{0};
    std::uint64_t merkle_mismatches{0};
    std::int64_t duration_ms{0};
    std::vector<IntegrityIssue> issues;
};

struct VaultVerificationReport {
    bool passed{true};
    std::uint64_t snapshots_checked{0};
    std::uint64_t total_files_checked{0};
    std::uint64_t total_unique_chunks_checked{0};
    std::uint64_t total_issues{0};
    std::int64_t duration_ms{0};
    std::vector<VerificationReport> snapshot_reports;
};

using VerifyProgressCallback =
    std::function<void(std::uint64_t checked_items, std::string_view detail)>;

class IntegrityVerifier {
public:
    explicit IntegrityVerifier(std::shared_ptr<Logger> logger = nullptr);

    [[nodiscard]] Result<VerificationReport> verify_snapshot(
        db::SqliteConnection& conn,
        const ChunkStore& chunk_store,
        SnapshotId snapshot_id,
        bool verify_chunk_payloads = true,
        std::stop_token stop_token = {},
        const VerifyProgressCallback& progress_cb = {}) const;

    [[nodiscard]] Result<VaultVerificationReport> verify_vault(
        db::SqliteConnection& conn,
        const ChunkStore& chunk_store,
        bool verify_chunk_payloads = true,
        std::stop_token stop_token = {},
        const VerifyProgressCallback& progress_cb = {}) const;

private:
    std::shared_ptr<Logger> logger_;
};

}  // namespace chronovault
