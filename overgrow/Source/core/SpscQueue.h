#pragma once

#include <atomic>
#include <cstddef>
#include <type_traits>

namespace overgrow
{

/**
    Bounded, wait-free single-producer / single-consumer ring buffer.

    Exactly one thread may push and exactly one thread may pop. No allocation,
    no locks; suitable for handing pointers between a loader thread and the
    audio thread (or an ISR and a main loop on embedded targets).
*/
template <typename T, size_t Capacity>
class SpscQueue
{
    static_assert (Capacity >= 2 && (Capacity & (Capacity - 1)) == 0, "Capacity must be a power of two");
    static_assert (std::is_trivially_copyable<T>::value, "SpscQueue holds trivially copyable items only");

public:
    /** Producer side. Returns false if the queue is full. */
    bool Push (const T& item) noexcept
    {
        const size_t w = write_.load (std::memory_order_relaxed);
        const size_t r = read_.load (std::memory_order_acquire);

        if (w - r >= Capacity)
            return false;

        items_[w & kMask] = item;
        write_.store (w + 1, std::memory_order_release);
        return true;
    }

    /** Consumer side. Returns false if the queue is empty. */
    bool Pop (T& out) noexcept
    {
        const T* front = Peek();
        if (front == nullptr)
            return false;

        out = *front;
        Discard();
        return true;
    }

    /** Consumer side: look at the next item without removing it (nullptr if empty). */
    const T* Peek() const noexcept
    {
        const size_t r = read_.load (std::memory_order_relaxed);
        const size_t w = write_.load (std::memory_order_acquire);
        return r == w ? nullptr : &items_[r & kMask];
    }

    /** Consumer side: drop the item returned by Peek(). */
    void Discard() noexcept
    {
        const size_t r = read_.load (std::memory_order_relaxed);
        read_.store (r + 1, std::memory_order_release);
    }

    /** Approximate fill level (exact when called from either endpoint while the other is idle). */
    size_t Size() const noexcept
    {
        return write_.load (std::memory_order_acquire) - read_.load (std::memory_order_acquire);
    }

    static constexpr size_t GetCapacity() noexcept { return Capacity; }

private:
    static constexpr size_t kMask = Capacity - 1;

    alignas (64) std::atomic<size_t> write_ { 0 };
    alignas (64) std::atomic<size_t> read_ { 0 };
    T items_[Capacity] {};
};

} // namespace overgrow
