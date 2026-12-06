#pragma once

#include "DspMath.h"
#include "SamplePool.h"

#include <cstdint>

namespace overgrow
{

/**
    One layer of the continuous ambient bed, playing loops from a pool.

    One loop always plays (looping seamlessly; loops are pre-crossfaded at load
    time). Every `changeInterval` seconds (+/-20% jitter, but never more than
    a couple of passes through the loop, so a short loop does not become
    recognisable) it crossfades with an equal-power curve to another loop
    from the pool, starting at a random position. A loop counts as played (for
    the freshness of generated sounds) once it is actually heard, not when it
    is brought in while you are silent. The gain follows a target
    (set from the guitar envelope by the engine) through its own attack/
    release smoother, so it swells while you play and settles when you stop.

    Several players can share one pool (SetPool) and know about each other
    (SetPartner): a layer never picks the loop its partner plays, and prefers
    a different kind (a breeze over a stream, not a second stream). If it had
    to take its partner's kind (nothing else was loaded yet), it moves on as
    soon as another kind is in the pool.

    Two decks, no allocation, portable.
*/
class BedPlayer
{
public:
    void Init (float sampleRate) noexcept;

    /** Play from another pool than this player's own (e.g. one shared by two layers). Not while playing. */
    void SetPool (SamplePool* pool) noexcept { pool_ = pool != nullptr ? pool : &ownPool_; }
    /** Another layer whose loops this one avoids. */
    void SetPartner (const BedPlayer* partner) noexcept { partner_ = partner; }

    SamplePool& Pool() noexcept { return *pool_; }
    const SamplePool& Pool() const noexcept { return *pool_; }

    /** A loop is changed after at most this many passes through it (default 2). */
    void SetMaxLoops (float passes) noexcept { maxLoops_ = passes; }

    void SetChangeIntervalSec (float seconds) noexcept;
    void SetCrossfadeSec (float seconds) noexcept;
    void SetGainSmoothingMs (float attackMs, float releaseMs) noexcept;

    /** Envelope-driven gain (0..1) the bed glides towards through the slow
        attack/release smoother: this is what makes the bed breathe with the playing. */
    void SetGainTarget (float gain) noexcept { gainTarget_ = gain; }

    /** Overall level (e.g. from the Overgrow knob). Ramped linearly over each block,
        independent of the slow envelope smoothing, so 0 means silent right away. */
    void SetLevel (float level) noexcept { levelTarget_ = level; }

    /** Adds the bed into outL/outR. */
    void Process (float* outL, float* outR, int numFrames, Rng& rng) noexcept;

    /** Move on to another loop at the next block (e.g. after the pool was refilled). */
    void RequestChange() noexcept { samplesUntilChange_ = 0; }

    /** Stops both decks immediately and releases their sample references. */
    void StopAll() noexcept;

    /** The loop currently playing (or fading in). May be nullptr. */
    const Sample* Current() const noexcept { return decks_[current_].sample; }
    /** The loop fading out, during a crossfade. May be nullptr. */
    const Sample* Outgoing() const noexcept { return fading_ ? decks_[1 - current_].sample : nullptr; }
    bool IsCrossfading() const noexcept { return fading_; }
    /** Current effective gain (envelope smoother x level). */
    float Gain() const noexcept { return gain_ * level_; }
    uint32_t CrossfadeCount() const noexcept { return crossfades_; }

private:
    struct Deck
    {
        const Sample* sample = nullptr;
        uint32_t position = 0;
        bool heard = false; // counted in Sample::plays (once it was audible)
    };

    void BeginCrossfade (const Sample* next, Rng& rng) noexcept;
    const Sample* PickNext (Rng& rng) const noexcept;
    static void Assign (Deck& deck, const Sample* sample, uint32_t position) noexcept;
    void ScheduleNextChange (Rng& rng) noexcept;

    SamplePool ownPool_;
    SamplePool* pool_ = &ownPool_;
    const BedPlayer* partner_ = nullptr;
    float maxLoops_ = 2.0f;
    Deck decks_[2];
    int current_ = 0;

    bool fading_ = false;
    float fadePos_ = 1.0f;
    float fadeInc_ = 0.0f;
    int64_t samplesUntilChange_ = 0;
    uint32_t crossfades_ = 0;

    float sampleRate_ = 48000.0f;
    float intervalSec_ = 20.0f;
    float crossfadeSec_ = 2.5f;

    float gain_ = 0.0f;
    float gainTarget_ = 0.0f;
    float level_ = 0.0f;
    float levelTarget_ = 0.0f;
    float gainAttackCoeff_ = 0.0f;
    float gainReleaseCoeff_ = 0.0f;
    float gainAttackMs_ = 120.0f;
    float gainReleaseMs_ = 1500.0f;
};

} // namespace overgrow
