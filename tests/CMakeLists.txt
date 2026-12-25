add_executable(chronovault_unit_tests
    unit/test_phase1_foundation.cpp
    unit/test_phase2_3_chunking_hashing.cpp
    unit/test_phase4_storage_db.cpp
    unit/test_phase5_6_snapshots_merkle.cpp
    unit/test_phase7_8_compression_restore.cpp
    unit/test_phase9_10_recovery_crypto.cpp
    integration/test_e2e_workflow.cpp
    stress/test_stress_pipeline.cpp
)

target_link_libraries(chronovault_unit_tests
    PRIVATE
        chronovault::engine
        GTest::gtest_main
)

target_include_directories(chronovault_unit_tests
    PRIVATE
        "${CMAKE_SOURCE_DIR}/cli/include"
)

target_sources(chronovault_unit_tests
    PRIVATE
        "${CMAKE_SOURCE_DIR}/cli/src/CliApp.cpp"
)

chronovault_apply_warnings(chronovault_unit_tests)

include(GoogleTest)
gtest_discover_tests(chronovault_unit_tests)
