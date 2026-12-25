#pragma once

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>
#include <optional>
#include <stop_token>

namespace chronovault {

template <typename T>
class BoundedQueue {
public:
    BoundedQueue(std::size_t max_items, std::size_t max_bytes)
        : max_items_(max_items == 0 ? 1 : max_items),
          max_bytes_(max_bytes == 0 ? 1 : max_bytes) {}

    bool push(T item, std::size_t byte_cost, std::stop_token stop_token = {}) {
        std::unique_lock lock(mutex_);
        cv_space_.wait(lock, [&]() {
            if (closed_ || stop_token.stop_requested()) {
                return true;
            }
            if (queue_.empty()) {
                return true;  // allow single item larger than max_bytes to make progress
            }
            return queue_.size() < max_items_ && (current_bytes_ + byte_cost) <= max_bytes_;
        });

        if (closed_ || stop_token.stop_requested()) {
            return false;
        }
        current_bytes_ += byte_cost;
        queue_.push_back(Entry{std::move(item), byte_cost});
        cv_items_.notify_one();
        return true;
    }

    std::optional<T> pop(std::stop_token stop_token = {}) {
        std::unique_lock lock(mutex_);
        cv_items_.wait(lock, [&]() {
            return !queue_.empty() || closed_ || stop_token.stop_requested();
        });

        if (queue_.empty()) {
            return std::nullopt;
        }
        auto entry = std::move(queue_.front());
        queue_.pop_front();
        current_bytes_ -= entry.byte_cost;
        cv_space_.notify_all();
        return std::move(entry.value);
    }

    void close() {
        {
            std::lock_guard lock(mutex_);
            closed_ = true;
        }
        cv_items_.notify_all();
        cv_space_.notify_all();
    }

    void notify_stop() {
        cv_items_.notify_all();
        cv_space_.notify_all();
    }

    [[nodiscard]] std::size_t queued_bytes() const {
        std::lock_guard lock(mutex_);
        return current_bytes_;
    }

private:
    struct Entry {
        T value;
        std::size_t byte_cost{0};
    };

    std::size_t max_items_;
    std::size_t max_bytes_;
    std::size_t current_bytes_{0};
    bool closed_{false};
    mutable std::mutex mutex_;
    std::deque<Entry> queue_;
    std::condition_variable cv_items_;
    std::condition_variable cv_space_;
};

}  // namespace chronovault
