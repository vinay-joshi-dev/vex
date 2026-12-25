add_library(chronovault_core STATIC
    src/common/Logger.cpp
    src/platform/Platform.cpp
    src/filesystem/ExclusionRules.cpp
    src/filesystem/FileScanner.cpp
    src/chunking/FastCdcChunker.cpp
    src/hashing/Blake3Hasher.cpp
    src/compression/ZstdCompressor.cpp
    src/encryption/CryptoEngine.cpp
    src/storage/ChunkFrame.cpp
    src/storage/ChunkStore.cpp
    src/deduplication/DedupCoordinator.cpp
    src/merkle/MerkleTree.cpp
)

add_library(chronovault::core ALIAS chronovault_core)

target_include_directories(chronovault_core
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(chronovault_core
    PUBLIC
        nlohmann_json::nlohmann_json
        BLAKE3::blake3
        libzstd_static
        sodium
        $<$<BOOL:${WIN32}>:advapi32>
)

chronovault_apply_warnings(chronovault_core)

function(chronovault_register_engine_targets)
    add_library(chronovault_engine STATIC
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/merkle/IntegrityVerifier.cpp"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/snapshots/SnapshotEngine.cpp"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/restoration/RestoreEngine.cpp"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/recovery/RecoveryEngine.cpp"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/concurrency/BackupPipeline.cpp"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/VaultService.cpp"
    )
    add_library(chronovault::engine ALIAS chronovault_engine)

    target_include_directories(chronovault_engine
        PUBLIC
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/include"
    )

    target_link_libraries(chronovault_engine
        PUBLIC
            chronovault::core
            chronovault::db
    )

    chronovault_apply_warnings(chronovault_engine)
endfunction()
