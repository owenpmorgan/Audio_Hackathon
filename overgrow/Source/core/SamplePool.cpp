#include "SamplePool.h"

namespace overgrow
{

void SamplePool::SetCapacity (int capacity) noexcept
{
    capacity_ = capacity < 1 ? 1 : (capacity > kMaxSlots ? kMaxSlots : capacity);
    if (size_ > capacity_)
        size_ = capacity_;
}

bool SamplePool::Contains (const Sample* sample) const noexcept
{
    for (int i = 0; i < size_; ++i)
        if (slots_[i] == sample)
            return true;
    return false;
}

Sample* SamplePool::Insert (Sample* sample) noexcept
{
    if (size_ < capacity_)
    {
        slots_[size_] = sample;
        added_[size_++] = ++counter_;
        return nullptr;
    }

    // Stalest first (spent, then stock, then fresh); then not sounding right now (a sounding one
    // that leaves the pool keeps playing until its voice ends: the engine retires it afterwards);
    // then the most played; then the oldest.
    int victim = 0;
    for (int i = 1; i < size_; ++i)
    {
        const Sample* a = slots_[i];
        const Sample* b = slots_[victim];
        if (a->Staleness() != b->Staleness())
        {
            if (a->Staleness() > b->Staleness())
                victim = i;
        }
        else if ((a->playRefs > 0) != (b->playRefs > 0))
        {
            if (a->playRefs == 0)
                victim = i;
        }
        else if (a->plays != b->plays)
        {
            if (a->plays > b->plays)
                victim = i;
        }
        else if (added_[i] < added_[victim])
        {
            victim = i;
        }
    }

    // Never trade a sound for a staler one: a fresh sound nobody has heard yet stays.
    if (slots_[victim]->Staleness() < sample->Staleness())
        return sample;

    Sample* displaced = slots_[victim];
    slots_[victim] = sample;
    added_[victim] = ++counter_;
    return displaced;
}

void SamplePool::CountFreshness (int& fresh, int& stock, int& spent) const noexcept
{
    fresh = stock = spent = 0;
    for (int i = 0; i < size_; ++i)
    {
        const int s = slots_[i]->Staleness();
        (s == 0 ? fresh : (s == 1 ? stock : spent)) += 1;
    }
}

int SamplePool::TakeAll (Sample** out) noexcept
{
    const int n = size_;
    for (int i = 0; i < n; ++i)
    {
        out[i] = slots_[i];
        slots_[i] = nullptr;
    }
    size_ = 0;
    return n;
}

Sample* SamplePool::PickRandom (Rng& rng, const Sample* avoid) const noexcept
{
    if (size_ == 0)
        return nullptr;

    if (size_ == 1)
        return slots_[0];

    auto index = static_cast<int> (rng.NextInt (static_cast<uint32_t> (size_)));
    if (slots_[index] == avoid)
        index = (index + 1 + static_cast<int> (rng.NextInt (static_cast<uint32_t> (size_ - 1)))) % size_;

    return slots_[index];
}

Sample* SamplePool::PickFreshest (Rng& rng, const Sample* const* exclude, int numExclude) const noexcept
{
    auto excluded = [&] (const Sample* s)
    {
        for (int i = 0; i < numExclude; ++i)
            if (exclude[i] == s)
                return true;
        return false;
    };

    // Best (staleness, plays) among the allowed entries; if everything is excluded, ignore the exclusions.
    bool useExclusions = false;
    for (int i = 0; i < size_ && ! useExclusions; ++i)
        useExclusions = ! excluded (slots_[i]);

    int bestStale = 3;
    uint32_t bestPlays = 0;
    int ties = 0;
    for (int i = 0; i < size_; ++i)
    {
        const Sample* s = slots_[i];
        if (useExclusions && excluded (s))
            continue;
        const int stale = s->Staleness();
        if (stale < bestStale || (stale == bestStale && s->plays < bestPlays))
        {
            bestStale = stale;
            bestPlays = s->plays;
            ties = 1;
        }
        else if (stale == bestStale && s->plays == bestPlays)
        {
            ++ties;
        }
    }
    if (ties == 0)
        return nullptr;

    auto pick = static_cast<int> (rng.NextInt (static_cast<uint32_t> (ties)));
    for (int i = 0; i < size_; ++i)
    {
        Sample* s = slots_[i];
        if ((useExclusions && excluded (s)) || s->Staleness() != bestStale || s->plays != bestPlays)
            continue;
        if (pick-- == 0)
            return s;
    }
    return nullptr;
}

} // namespace overgrow
