#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <vector>

namespace overgrow
{

/** The sample pools the engine plays from. */
enum class PoolId : uint8_t
{
    OneShots = 0, // short sounds fired on note onsets (wood, water drops, stones...)
    Beds = 1,     // long textures (a stream, a breeze, rain): two play at once, looping
    Calls = 2     // wildlife (birdsong, frogs, crickets): they call on their own, here and there
};

constexpr int kNumPools = 3;

inline const char* PoolName (PoolId pool) noexcept
{
    return pool == PoolId::OneShots ? "oneshots" : (pool == PoolId::Beds ? "beds" : "calls");
}

/** What a bed mostly is, so the two bed layers differ (a stream with a breeze, not two streams). */
enum class BedKind : uint8_t
{
    Unknown = 0,
    Water,  // stream, river, waves, dripping
    Air,    // wind, breeze, leaves, grass
    Rain,   // rain, drizzle, distant thunder
    Life    // insects, night ambience
};

constexpr int kNumBedKinds = 5;

/** Guesses the kind from a name or prompt ("steady rain in a forest" -> Rain). */
inline BedKind BedKindFromText (const char* text) noexcept
{
    auto contains = [text] (const char* word)
    {
        if (text == nullptr)
            return false;
        for (const char* t = text; *t != 0; ++t)
        {
            const char* a = t;
            const char* b = word;
            while (*a != 0 && *b != 0 && (*a | 0x20) == *b)
                ++a, ++b;
            if (*b == 0)
                return true;
        }
        return false;
    };
    auto any = [&] (std::initializer_list<const char*> words)
    {
        for (const char* w : words)
            if (contains (w))
                return true;
        return false;
    };
    if (any ({ "rain", "drizzle", "storm", "thunder", "shower" }))
        return BedKind::Rain;
    if (any ({ "water", "stream", "river", "brook", "creek", "wave", "sea", "ocean", "lake", "drip", "fountain", "waterfall", "pond" }))
        return BedKind::Water;
    if (any ({ "wind", "breeze", "air", "leaves", "leaf", "rustl", "grass", "bamboo", "reed", "gust" }))
        return BedKind::Air;
    if (any ({ "insect", "cricket", "cicada", "bee", "frog", "night", "swamp", "marsh", "buzz", "hum" }))
        return BedKind::Life;
    return BedKind::Unknown;
}

/**
    A block of conditioned audio (trimmed, normalised, resampled to the engine
    rate, loop-prepared for beds).

    Ownership rules:
      - Created and destroyed only on a non-realtime thread.
      - Once handed to the engine it is immutable; the audio thread only reads it.
      - `playRefs` counts voices/decks currently reading it. It is touched
        exclusively by the audio thread, which uses it to decide when a sample
        that left a pool can be handed back for deletion.

    Freshness: a sound with a `playBudget` (e.g. one just generated) is "fresh"
    until it has been played that many times, then "spent": the pools prefer
    fresh sounds and replace spent ones first. A budget of 0 marks a stock
    sound (starter kit, your own folder): it never wears out, but fresh sounds
    are preferred over it and it is replaced before any fresh sound.
*/
struct Sample
{
    std::vector<float> data;   // planar: [channel 0 frames][channel 1 frames]
    uint32_t numFrames = 0;
    uint32_t numChannels = 0;  // 1 or 2
    float sampleRate = 0.0f;
    uint32_t id = 0;           // assigned by whoever creates it, used for UI lookups
    PoolId pool = PoolId::OneShots;
    uint16_t playBudget = 0;   // 0 = stock (never spent)
    float pitchHz = 0.0f;      // main pitch of a tonal sound (0 = not tonal): it is tuned to your key as it plays
    BedKind kind = BedKind::Unknown;

    mutable int playRefs = 0;  // audio thread only
    mutable uint32_t plays = 0; // audio thread only: times started (one-shot) or brought in and heard (bed)

    bool IsStock() const noexcept { return playBudget == 0; }
    bool IsSpent() const noexcept { return playBudget > 0 && plays >= playBudget; }

    /** 0 = fresh, 1 = stock, 2 = spent: lower is preferred for playing, higher is replaced first. */
    int Staleness() const noexcept { return IsStock() ? 1 : (IsSpent() ? 2 : 0); }

    const float* Channel (uint32_t ch) const noexcept
    {
        return data.data() + static_cast<size_t> (ch < numChannels ? ch : 0) * numFrames;
    }
};

} // namespace overgrow
