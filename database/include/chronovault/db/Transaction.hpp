#pragma once

#include "chronovault/common/Error.hpp"
#include "chronovault/db/SqliteConnection.hpp"

namespace chronovault::db {

enum class TransactionMode {
    Deferred,
    Immediate
};

class Transaction {
public:
    ~Transaction();

    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    Transaction(Transaction&& other) noexcept;
    Transaction& operator=(Transaction&& other) noexcept;

    [[nodiscard]] static Result<Transaction> begin(
        SqliteConnection& conn,
        TransactionMode mode = TransactionMode::Immediate);

    [[nodiscard]] VoidResult commit();
    void rollback() noexcept;

    [[nodiscard]] bool is_active() const noexcept { return active_; }

private:
    explicit Transaction(SqliteConnection* conn) noexcept;
    SqliteConnection* conn_{nullptr};
    bool active_{false};
};

}  // namespace chronovault::db
