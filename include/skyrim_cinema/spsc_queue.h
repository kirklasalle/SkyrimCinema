#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <utility>

namespace skyrim_cinema
{
    // Fixed-capacity lock-free single-producer / single-consumer ring queue
    // for passing POD/snapshot frames from the game update thread to a worker.
    template <typename T, std::size_t Capacity>
    class SpscQueue
    {
        static_assert(Capacity >= 1, "SpscQueue capacity must be at least 1.");

    public:
        SpscQueue() = default;
        SpscQueue(const SpscQueue&) = delete;
        SpscQueue& operator=(const SpscQueue&) = delete;
        SpscQueue(SpscQueue&&) = delete;
        SpscQueue& operator=(SpscQueue&&) = delete;

        // Producer thread only.
        bool try_push(const T& item)
        {
            const std::size_t tail = tail_.load(std::memory_order_relaxed);
            const std::size_t next = increment(tail);
            if (next == head_.load(std::memory_order_acquire)) {
                dropped_.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            slots_[tail] = item;
            tail_.store(next, std::memory_order_release);
            return true;
        }

        // Producer thread only.
        bool try_push(T&& item)
        {
            const std::size_t tail = tail_.load(std::memory_order_relaxed);
            const std::size_t next = increment(tail);
            if (next == head_.load(std::memory_order_acquire)) {
                dropped_.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            slots_[tail] = std::move(item);
            tail_.store(next, std::memory_order_release);
            return true;
        }

        // Consumer thread only.
        bool try_pop(T& out)
        {
            const std::size_t head = head_.load(std::memory_order_relaxed);
            if (head == tail_.load(std::memory_order_acquire)) {
                return false;
            }
            out = std::move(slots_[head]);
            head_.store(increment(head), std::memory_order_release);
            return true;
        }

        [[nodiscard]] bool empty() const noexcept
        {
            return head_.load(std::memory_order_acquire) == tail_.load(std::memory_order_acquire);
        }

        [[nodiscard]] std::size_t capacity() const noexcept { return Capacity; }

        [[nodiscard]] std::size_t dropped_count() const noexcept
        {
            return dropped_.load(std::memory_order_relaxed);
        }

    private:
        [[nodiscard]] static constexpr std::size_t increment(std::size_t index) noexcept
        {
            return (index + 1) % (Capacity + 1);
        }

        std::array<T, Capacity + 1> slots_{};
        std::atomic<std::size_t> head_{0};
        std::atomic<std::size_t> tail_{0};
        std::atomic<std::size_t> dropped_{0};
    };
}
