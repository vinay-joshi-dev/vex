#pragma once

#include "chronovault/common/Error.hpp"
#include "chronovault/common/Types.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <istream>
#include <span>
#include <stop_token>

namespace chronovault {

struct ChunkView {
    std::uint64_t offset{0};
    std::span<const std::uint8_t> data;
};

using ChunkCallback = std::function<VoidResult(const ChunkView&)>;

class IChunker {
public:
    virtual ~IChunker() = default;

    [[nodiscard]] virtual const ChunkingConfig& config() const noexcept = 0;

    [[nodiscard]] virtual VoidResult chunk_bytes(
        std::span<const std::uint8_t> data,
        const ChunkCallback& callback,
        std::stop_token stop_token = {}) const = 0;

    [[nodiscard]] virtual VoidResult chunk_stream(
        std::istream& stream,
        const ChunkCallback& callback,
        std::stop_token stop_token = {}) const = 0;

    [[nodiscard]] virtual Result<std::uint64_t> chunk_file(
        const std::filesystem::path& file_path,
        const ChunkCallback& callback,
        std::stop_token stop_token = {}) const = 0;
};

class FastCdcChunker final : public IChunker {
public:
    static constexpr std::size_t kDefaultReadBufferBytes = 1024ULL * 1024ULL;

    [[nodiscard]] static Result<FastCdcChunker> create(ChunkingConfig config = {});

    [[nodiscard]] const ChunkingConfig& config() const noexcept override { return config_; }

    [[nodiscard]] VoidResult chunk_bytes(
        std::span<const std::uint8_t> data,
        const ChunkCallback& callback,
        std::stop_token stop_token = {}) const override;

    [[nodiscard]] VoidResult chunk_stream(
        std::istream& stream,
        const ChunkCallback& callback,
        std::stop_token stop_token = {}) const override;

    [[nodiscard]] Result<std::uint64_t> chunk_file(
        const std::filesystem::path& file_path,
        const ChunkCallback& callback,
        std::stop_token stop_token = {}) const override;

    [[nodiscard]] std::size_t find_cut_point(std::span<const std::uint8_t> window) const noexcept;

private:
    explicit FastCdcChunker(ChunkingConfig config, std::uint64_t mask_s, std::uint64_t mask_l) noexcept;

    ChunkingConfig config_;
    std::uint64_t mask_s_;
    std::uint64_t mask_l_;
};

}  // namespace chronovault
