#include "chronovault/merkle/MerkleTree.hpp"

#include "chronovault/hashing/Blake3Hasher.hpp"

#include <algorithm>
#include <map>
#include <memory>
#include <string_view>
#include <vector>

namespace chronovault {
namespace {

Digest hash_pair(const Digest& left, const Digest& right) {
    Blake3Hasher h;
    h.update_str("CV:MERKLE_NODE:");
    h.update(left);
    h.update(right);
    return h.finalize();
}

struct DirNode {
    std::map<std::string, std::unique_ptr<DirNode>> subdirs;
    std::vector<const MerkleTreeEntry*> files_and_links;
    std::uint32_t permissions{0};
    bool has_explicit_entry{false};
};

std::string_view basename_of(std::string_view rel_path) noexcept {
    const auto pos = rel_path.rfind('/');
    return pos == std::string_view::npos ? rel_path : rel_path.substr(pos + 1);
}

Digest hash_file_or_link(const MerkleTreeEntry& entry) {
    const std::string_view name = basename_of(entry.relative_path);
    Blake3Hasher h;
    if (entry.entry_type == 3U) {
        h.update_str("CV:SYMLINK_ENTRY:");
        h.update_u32_le(static_cast<std::uint32_t>(name.size()));
        h.update_str(name);
        h.update_u32_le(entry.permissions);
        h.update_u32_le(static_cast<std::uint32_t>(entry.symlink_target.size()));
        h.update_str(entry.symlink_target);
    } else {
        h.update_str("CV:FILE_ENTRY:");
        h.update_u32_le(static_cast<std::uint32_t>(name.size()));
        h.update_str(name);
        h.update_u64_le(entry.size_bytes);
        h.update_u32_le(entry.permissions);
        h.update(entry.file_merkle);
    }
    return h.finalize();
}

Digest hash_dir_node(std::string_view name, const DirNode& node) {
    struct NamedDigest {
        std::string name;
        std::uint8_t kind{0};  // 1=file/link, 2=dir
        Digest digest{};
    };
    std::vector<NamedDigest> children;
    children.reserve(node.subdirs.size() + node.files_and_links.size());

    for (const auto* entry : node.files_and_links) {
        children.push_back(NamedDigest{
            std::string(basename_of(entry->relative_path)),
            entry->entry_type,
            hash_file_or_link(*entry),
        });
    }
    for (const auto& [sub_name, sub_ptr] : node.subdirs) {
        children.push_back(NamedDigest{
            sub_name,
            2U,
            hash_dir_node(sub_name, *sub_ptr),
        });
    }

    std::sort(children.begin(), children.end(), [](const NamedDigest& a, const NamedDigest& b) {
        if (a.name != b.name) return a.name < b.name;
        return a.kind < b.kind;
    });

    Blake3Hasher h;
    h.update_str("CV:DIR_NODE:");
    h.update_u32_le(static_cast<std::uint32_t>(name.size()));
    h.update_str(name);
    h.update_u32_le(node.permissions);
    h.update_u64_le(children.size());
    for (const auto& c : children) {
        h.update(std::span<const std::uint8_t>(&c.kind, 1));
        h.update_u32_le(static_cast<std::uint32_t>(c.name.size()));
        h.update_str(c.name);
        h.update(c.digest);
    }
    return h.finalize();
}

}  // namespace

Digest MerkleTree::compute_file_merkle(std::span<const MerkleChunkLeaf> chunks) {
    if (chunks.empty()) {
        return Blake3Hasher::hash_domain("CV:EMPTY_FILE", {});
    }

    std::vector<Digest> level;
    level.reserve(chunks.size());
    for (const auto& c : chunks) {
        Blake3Hasher h;
        h.update_str("CV:CHUNK_LEAF:");
        h.update_u64_le(c.chunk_seq);
        h.update(c.chunk_hash);
        h.update_u64_le(c.chunk_size);
        level.push_back(h.finalize());
    }

    while (level.size() > 1) {
        std::vector<Digest> next;
        next.reserve((level.size() + 1) / 2);
        for (std::size_t i = 0; i < level.size(); i += 2) {
            if (i + 1 < level.size()) {
                next.push_back(hash_pair(level[i], level[i + 1]));
            } else {
                next.push_back(level[i]);
            }
        }
        level = std::move(next);
    }
    return level.front();
}

Digest MerkleTree::compute_snapshot_merkle(
    std::span<const MerkleTreeEntry> entries,
    std::uint32_t schema_version) {
    DirNode root;

    auto ensure_dir = [&](std::string_view dir_path) -> DirNode* {
        DirNode* cur = &root;
        std::size_t start = 0;
        while (start < dir_path.size()) {
            const auto slash = dir_path.find('/', start);
            const auto seg = slash == std::string_view::npos
                                 ? dir_path.substr(start)
                                 : dir_path.substr(start, slash - start);
            if (!seg.empty()) {
                auto& child = cur->subdirs[std::string(seg)];
                if (!child) {
                    child = std::make_unique<DirNode>();
                }
                cur = child.get();
            }
            if (slash == std::string_view::npos) break;
            start = slash + 1;
        }
        return cur;
    };

    for (const auto& entry : entries) {
        if (entry.entry_type == 2U) {
            DirNode* dir = ensure_dir(entry.relative_path);
            dir->permissions = entry.permissions;
            dir->has_explicit_entry = true;
        } else {
            const std::string_view path_sv(entry.relative_path);
            const auto slash = path_sv.rfind('/');
            DirNode* parent = slash == std::string_view::npos
                                  ? &root
                                  : ensure_dir(path_sv.substr(0, slash));
            parent->files_and_links.push_back(&entry);
        }
    }

    const Digest root_dir_digest = hash_dir_node("", root);
    Blake3Hasher snap_h;
    snap_h.update_str("CV:SNAPSHOT_ROOT:");
    snap_h.update_u32_le(schema_version);
    snap_h.update(root_dir_digest);
    return snap_h.finalize();
}

}  // namespace chronovault
