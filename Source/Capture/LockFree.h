#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace cray
{

/** Bounded queue for exactly one producer thread and one consumer at a time.
    Memory is allocated in the constructor; push and pop are wait-free. */
template <typename T, std::size_t Capacity>
class SpscQueue
{
    static_assert (Capacity > 1 && (Capacity & (Capacity - 1)) == 0, "Capacity must be a power of two");

public:
    SpscQueue() : slots (std::make_unique<T[]> (Capacity)) {}

    SpscQueue (const SpscQueue&) = delete;
    SpscQueue& operator= (const SpscQueue&) = delete;

    /** Producer only. Fails, without blocking, if fewer than `reserve` + 1 slots are free. */
    bool push (const T& value, std::size_t reserve = 0) noexcept
    {
        const auto h = head.load (std::memory_order_relaxed);
        const auto used = h - tail.load (std::memory_order_acquire);

        if (used + reserve >= Capacity)
            return false;

        slots[h & (Capacity - 1)] = value;
        head.store (h + 1, std::memory_order_release);
        return true;
    }

    /** Consumer only. */
    bool pop (T& value) noexcept
    {
        const auto t = tail.load (std::memory_order_relaxed);

        if (t == head.load (std::memory_order_acquire))
            return false;

        value = slots[t & (Capacity - 1)];
        tail.store (t + 1, std::memory_order_release);
        return true;
    }

private:
    std::unique_ptr<T[]> slots;
    std::atomic<std::size_t> head { 0 };
    std::atomic<std::size_t> tail { 0 };
};

/** Hands over the latest complete value from one writer to one reader at a time.
    The reader never sees a half-written value and the writer never waits. */
template <typename T>
class TripleBuffer
{
public:
    /** Writer only. */
    void publish (const T& value) noexcept
    {
        buffers[back] = value;
        back = shared.exchange (back | freshFlag, std::memory_order_acq_rel) & indexMask;
    }

    /** Reader only. Returns the most recent value published. */
    const T& read() noexcept
    {
        if ((shared.load (std::memory_order_relaxed) & freshFlag) != 0)
            front = shared.exchange (front, std::memory_order_acq_rel) & indexMask;

        return buffers[front];
    }

private:
    static constexpr std::uint32_t freshFlag = 4;
    static constexpr std::uint32_t indexMask = 3;

    std::array<T, 3> buffers {};
    std::uint32_t back = 0;                    // Writer only.
    std::atomic<std::uint32_t> shared { 1 };
    std::uint32_t front = 2;                   // Reader only.
};

} // namespace cray
