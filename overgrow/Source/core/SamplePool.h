#pragma once

#include "DspMath.h"
#include "Sample.h"

namespace overgrow
{

/**
    Fixed-capacity set of borrowed Sample pointers.

    When full, inserting replaces the stalest entry (spent, then stock; among
    equals one that is not sounding, then the most played, then the oldest)
    and returns the displaced sample so the caller can retire it once nothing
    plays it anymore. A sound is never replaced by a staler one: if every
    entry is fresher than the newcomer, the newcomer itself is returned. The
    pool never allocates and never frees.
*/
class SamplePool
{
public:
    static constexpr int kMaxSlots = 64;

    /** Only call while the pool is empty (e.g. at init). Clamped to [1, kMaxSlots]. */
    void SetCapacity (int capacity) noexcept;

    int Capacity() const noexcept { return capacity_; }
    int Size() const noexcept { return size_; }
    bool Empty() const noexcept { return size_ == 0; }
    Sample* At (int index) const noexcept { return slots_[index]; }

    bool Contains (const Sample* sample) const noexcept;

    /** Adds a sample. If the pool is full, the stalest one is displaced and returned
        (or `sample` itself, when everything in the pool is fresher). */
    Sample* Insert (Sample* sample) noexcept;

    /** How many entries are fresh / stock / spent (see Sample::Staleness). */
    void CountFreshness (int& fresh, int& stock, int& spent) const noexcept;

    /** Empties the pool. `out` must have room for Size() entries; returns how many were written. */
    int TakeAll (Sample** out) noexcept;

    /** Random entry, avoiding `avoid` when there is any alternative. nullptr if empty. */
    Sample* PickRandom (Rng& rng, const Sample* avoid) const noexcept;

    /** Random entry among the freshest available, skipping `exclude` (when any other entry
        exists). Fresh beats stock beats spent; among those, fewer plays win. nullptr if empty. */
    Sample* PickFreshest (Rng& rng, const Sample* const* exclude, int numExclude) const noexcept;

private:
    Sample* slots_[kMaxSlots] {};
    uint32_t added_[kMaxSlots] {}; // insertion order, for "oldest first" among equals
    uint32_t counter_ = 0;
    int size_ = 0;
    int capacity_ = 16;
};

} // namespace overgrow
