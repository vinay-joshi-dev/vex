#pragma once

#include "chronovault/common/Error.hpp"
#include "chronovault/common/Types.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace chronovault {

class Blake3Hasher {
public:
    Blake3Hasher();
    ~Blake3Hasher();

    Blake3Hasher(const Blake3Hasher&) = delete;
    Blake3Hasher& operator=(const Blake3Hasher&) = delete;
    Blake3Hasher(Blake3Hasher&&) noexcept;
    Blake3Hasher& operator=(Blake3Hasher&&) noexcept;

    void reset() noexcept;
    void update(std::span<const std::uint8_t> data) noexcept;
    void update_str(std::string_view text) noexcept;
    void update_u64_le(std::uint64_t value) noexcept;
    void update_u32_le(std::uint32_t value) noexcept;
    [[nodiscard]] Digest finalize() const noexcept;

    [[nodiscard]] static Digest hash_bytes(std::span<const std::uint8_t> data) noexcept;
    [[nodiscard]] static Digest hash_domain(
        std::string_view domain,
        std::span<const std::uint8_t> data) noexcept;

    [[nodiscard]] static Result<Digest> hash_file(const std::filesystem::path& file_path);

    [[nodiscard]] static bool verify_bytes(
        std::span<const std::uint8_t> data,
        const Digest& expected) noexcept;

    [[nodiscard]] static std::vector<Digest> hash_batch_parallel(
        std::span<const std::span<const std::uint8_t>> inputs,
        std::size_t worker_count = 0);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace chronovault
