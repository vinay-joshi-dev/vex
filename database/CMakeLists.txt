add_library(chronovault_db STATIC
    src/SqliteConnection.cpp
    src/Transaction.cpp
    src/MigrationRunner.cpp
    src/Repositories.cpp
)

add_library(chronovault::db ALIAS chronovault_db)

target_include_directories(chronovault_db
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(chronovault_db
    PUBLIC
        chronovault::core
        SQLite::SQLite3
)

chronovault_apply_warnings(chronovault_db)
