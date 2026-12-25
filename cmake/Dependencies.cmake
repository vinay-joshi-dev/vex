include(FetchContent)

# Pin third-party dependency versions and document licenses:
# - nlohmann_json   v3.11.3 : MIT License
# - BLAKE3          1.8.2   : CC0-1.0 / Apache-2.0 License
# - SQLite3         3.47.x  : Public Domain (amalgamation)
# - Zstandard       v1.5.7  : BSD-3-Clause License
# - libsodium-cmake 1.0.20  : ISC License (libsodium) / Zlib (CMake wrapper)
# - GoogleTest      v1.16.0 : BSD-3-Clause License

set(FETCHCONTENT_UPDATES_DISCONNECTED ON)

FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(nlohmann_json)

FetchContent_Declare(
    blake3
    GIT_REPOSITORY https://github.com/BLAKE3-team/BLAKE3.git
    GIT_TAG 1.8.2
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR c
)
FetchContent_MakeAvailable(blake3)

FetchContent_Declare(
    sqlite_amalgamation
    GIT_REPOSITORY https://github.com/litalidev/sqlite.amalgamation.git
    GIT_TAG 4d9943fdbc8b8f2d554fbb6ab4cb8011ed8b6584
)
FetchContent_MakeAvailable(sqlite_amalgamation)

add_library(chronovault_sqlite3 STATIC
    "${sqlite_amalgamation_SOURCE_DIR}/sqlite3.c"
)
add_library(SQLite::SQLite3 ALIAS chronovault_sqlite3)
target_include_directories(chronovault_sqlite3 PUBLIC "${sqlite_amalgamation_SOURCE_DIR}")
target_compile_definitions(chronovault_sqlite3 PUBLIC
    SQLITE_THREADSAFE=1
    SQLITE_DQS=0
    SQLITE_DEFAULT_MEMSTATUS=0
    SQLITE_OMIT_DEPRECATED
)
if(UNIX AND NOT APPLE)
    target_link_libraries(chronovault_sqlite3 PUBLIC pthread dl)
endif()

set(ZSTD_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(ZSTD_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_CONTRIB OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    zstd
    GIT_REPOSITORY https://github.com/facebook/zstd.git
    GIT_TAG v1.5.7
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR build/cmake
)
FetchContent_MakeAvailable(zstd)

set(SODIUM_DISABLE_TESTS ON CACHE BOOL "" FORCE)
set(SODIUM_MINIMAL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    libsodium
    GIT_REPOSITORY https://github.com/robinlinden/libsodium-cmake.git
    GIT_TAG 9b2848dfc1b917a9410f0de9d81059b26cbfaa8d
)
FetchContent_MakeAvailable(libsodium)

if(CHRONOVAULT_BUILD_TESTS)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    FetchContent_Declare(
        googletest
        GIT_REPOSITORY https://github.com/google/googletest.git
        GIT_TAG v1.16.0
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(googletest)
endif()

if(CHRONOVAULT_BUILD_BENCHMARKS)
    set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_WERROR OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
        benchmark
        GIT_REPOSITORY https://github.com/google/benchmark.git
        GIT_TAG v1.9.1
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(benchmark)
endif()
