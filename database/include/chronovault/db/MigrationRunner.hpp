#pragma once

#include "chronovault/common/Error.hpp"
#include "chronovault/db/SqliteConnection.hpp"

namespace chronovault::db {

class MigrationRunner {
public:
    static constexpr int kLatestVersion = 1;

    [[nodiscard]] static VoidResult migrate(SqliteConnection& conn);
    [[nodiscard]] static Result<int> current_version(SqliteConnection& conn);
};

}  // namespace chronovault::db
