#include "chronovault/db/Transaction.hpp"

#include <utility>

namespace chronovault::db {

Transaction::Transaction(SqliteConnection* conn) noexcept
    : conn_(conn), active_(true) {}

Transaction::~Transaction() {
    rollback();
}

Transaction::Transaction(Transaction&& other) noexcept
    : conn_(std::exchange(other.conn_, nullptr)),
      active_(std::exchange(other.active_, false)) {}

Transaction& Transaction::operator=(Transaction&& other) noexcept {
    if (this != &other) {
        rollback();
        conn_ = std::exchange(other.conn_, nullptr);
        active_ = std::exchange(other.active_, false);
    }
    return *this;
}

Result<Transaction> Transaction::begin(SqliteConnection& conn, TransactionMode mode) {
    const std::string_view sql =
        (mode == TransactionMode::Immediate) ? "BEGIN IMMEDIATE;" : "BEGIN DEFERRED;";
    auto res = conn.execute(sql);
    if (!res.has_value()) {
        return std::unexpected(res.error());
    }
    return Transaction(&conn);
}

VoidResult Transaction::commit() {
    if (!active_ || conn_ == nullptr) {
        return fail(ErrorCode::DatabaseError, "Cannot commit inactive transaction");
    }
    auto res = conn_->execute("COMMIT;");
    if (!res.has_value()) {
        return res;
    }
    active_ = false;
    return {};
}

void Transaction::rollback() noexcept {
    if (active_ && conn_ != nullptr) {
        (void)conn_->execute("ROLLBACK;");
        active_ = false;
    }
}

}  // namespace chronovault::db
