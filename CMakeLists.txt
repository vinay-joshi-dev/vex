cmake_minimum_required(VERSION 3.25)

project(ChronoVault
    VERSION 0.1.0
    DESCRIPTION "Local-first content-addressed versioned storage engine"
    LANGUAGES C CXX
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(CHRONOVAULT_BUILD_TESTS "Build ChronoVault test suite" ON)
option(CHRONOVAULT_BUILD_BENCHMARKS "Build ChronoVault benchmarks" OFF)
option(CHRONOVAULT_BUILD_DESKTOP "Build Qt 6 desktop application" OFF)
option(CHRONOVAULT_ENABLE_ASAN "Enable AddressSanitizer" OFF)
option(CHRONOVAULT_ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer" OFF)
option(CHRONOVAULT_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

include(CompilerWarnings)
include(Dependencies)

if(CHRONOVAULT_BUILD_TESTS)
    enable_testing()
endif()

add_subdirectory(core)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/database/CMakeLists.txt")
    add_subdirectory(database)
    chronovault_register_engine_targets()
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/cli/CMakeLists.txt")
    add_subdirectory(cli)
endif()

if(CHRONOVAULT_BUILD_DESKTOP AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/desktop/CMakeLists.txt")
    add_subdirectory(desktop)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/app/CMakeLists.txt")
        add_subdirectory(app)
    endif()
endif()

if(CHRONOVAULT_BUILD_TESTS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt")
    add_subdirectory(tests)
endif()

if(CHRONOVAULT_BUILD_BENCHMARKS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/CMakeLists.txt")
    add_subdirectory(benchmarks)
endif()
