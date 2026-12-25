#include "chronovault/hashing/Blake3Hasher.hpp"

#include "chronovault/platform/Platform.hpp"

#include <blake3.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <fstream>
#include <thread>

namespace chronovault {

struct Blake3Hasher::Impl {
    blake3_hasher state{};
};

Blake3Hasher::Blake3Hasher() : impl_(std::make_unique<Impl>()) {
    reset();
}

Blake3Hasher::~Blake3Hasher() = default;
Blake3Hasher::Blake3Hasher(Blake3Hasher&&) noexcept = default;
Blake3Hasher& Blake3Hasher::operator=(Blake3Hasher&&) noexcept = default;

void Blake3Hasher::reset() noexcept {
    blake3_hasher_init(&impl_->state);
}

void Blake3Hasher::update(std::span<const std::uint8_t> data) noexcept {
    if (!data.empty()) {
        blake3_hasher_update(&impl_->state, data.data(), data.size());
    }
}

void Blake3Hasher::update_str(std::string_view text) noexcept {
    if (!text.empty()) {
        blake3_hasher_update(&impl_->state, text.data(), text.size());
    }
}

void Blake3Hasher::update_u64_le(std::uint64_t value) noexcept {
    std::array<std::uint8_t, 8> le{};
    for (std::size_t i = 0; i < 8; ++i) {
        le[i] = static_cast<std::uint8_t>((value >> (i * 8U)) & 0xFFU);
    }
    update(le);
}

void Blake3Hasher::update_u32_le(std::uint32_t value) noexcept {
    std::array<std::uint8_t, 4> le{};
    for (std::size_t i = 0; i < 4; ++i) {
        le[i] = static_cast<std::uint8_t>((value >> (i * 8U)) & 0xFFU);
    }
    update(le);
}

Digest Blake3Hasher::finalize() const noexcept {
    Digest out{};
    blake3_hasher_finalize(&impl_->state, out.data(), out.size());
    return out;
}

Digest Blake3Hasher::hash_bytes(std::span<const std::uint8_t> data) noexcept {
    blake3_hasher hasher;
    blake3_hasher_init(&hasher);
    if (!data.empty()) {
        blake3_hasher_update(&hasher, data.data(), data.size());
    }
    Digest out{};
    blake3_hasher_finalize(&hasher, out.data(), out.size());
    return out;
}

Digest Blake3Hasher::hash_domain(
    std::string_view domain,
    std::span<const std::uint8_t> data) noexcept {
    blake3_hasher hasher;
    std::string ctx(domain);
    blake3_hasher_init_derive_key(&hasher, ctx.c_str());
    if (!data.empty()) {
        blake3_hasher_update(&hasher, data.data(), data.size());
    }
    Digest out{};
    blake3_hasher_finalize(&hasher, out.data(), out.size());
    return out;
}

Result<Digest> Blake3Hasher::hash_file(const std::filesystem::path& file_path) {
    std::ifstream ifs(file_path, std::ios::binary);
    if (!ifs.is_open()) {
        return fail(ErrorCode::IoError, "Failed to open file for hashing", platform::path_to_utf8(file_path));
    }

    Blake3Hasher hasher;
    std::array<std::uint8_t, 64 * 1024> buffer{};
    while (ifs) {
        ifs.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
        const auto got = ifs.gcount();
        if (got > 0) {
            hasher.update(std::span<const std::uint8_t>(buffer.data(), static_cast<std::size_t>(got)));
        }
    }
    if (ifs.bad()) {
        return fail(ErrorCode::IoError, "Stream read error during hashing", platform::path_to_utf8(file_path));
    }
    return hasher.finalize();
}

bool Blake3Hasher::verify_bytes(
    std::span<const std::uint8_t> data,
    const Digest& expected) noexcept {
    const Digest actual = hash_bytes(data);
    std::uint8_t diff = 0;
    for (std::size_t i = 0; i < kDigestSize; ++i) {
        diff |= static_cast<std::uint8_t>(actual[i] ^ expected[i]);
    }
    return diff == 0;
}

std::vector<Digest> Blake3Hasher::hash_batch_parallel(
    std::span<const std::span<const std::uint8_t>> inputs,
    std::size_t worker_count) {
    std::vector<Digest> results(inputs.size());
    if (inputs.empty()) {
        return results;
    }

    const std::size_t hw = std::max<std::size_t>(1, std::thread::hardware_concurrency());
    const std::size_t threads = std::min(inputs.size(), worker_count == 0 ? hw : worker_count);
    if (threads <= 1 || inputs.size() < 4) {
        for (std::size_t i = 0; i < inputs.size(); ++i) {
            results[i] = hash_bytes(inputs[i]);
        }
        return results;
    }

    std::atomic<std::size_t> next_idx{0};
    std::vector<std::jthread> workers;
    workers.reserve(threads);
    for (std::size_t t = 0; t < threads; ++t) {
        workers.emplace_back([&]() {
            while (true) {
                const std::size_t idx = next_idx.fetch_add(1, std::memory_order_relaxed);
                if (idx >= inputs.size()) {
                    break;
                }
                results[idx] = hash_bytes(inputs[idx]);
            }
        });
    }
    return results;
}

}  // namespace chronovault
