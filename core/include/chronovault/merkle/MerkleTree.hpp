#pragma once

#include "chronovault/common/Types.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace chronovault {

struct MerkleChunkLeaf {
    std::uint64_t chunk_seq{0};
    Digest chunk_hash{};
    std::uint64_t chunk_size{0};
};

struct MerkleTreeEntry {
    std::string relative_path;
    std::uint8_t entry_type{1};  // 1=file, 2=dir, 3=symlink
    std::uint64_t size_bytes{0};
    std::uint32_t permissions{0};
    std::string symlink_target;
    Digest file_merkle{};
};

class MerkleTree {
public:
    [[nodiscard]] static Digest compute_file_merkle(std::span<const MerkleChunkLeaf> chunks);
    [[nodiscard]] static Digest compute_snapshot_merkle(
        std::span<const MerkleTreeEntry> entries,
        std::uint32_t schema_version = 1);
};

}  // namespace chronovault
