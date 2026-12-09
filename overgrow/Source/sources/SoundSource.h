#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include "Sample.h"

namespace overgrow
{

/** Decoded audio as a source delivers it, before any conditioning. */
struct DecodedSound
{
    PoolId pool = PoolId::OneShots;
    juce::String name;                // shown in the UI (file name, prompt, ...)
    juce::AudioBuffer<float> audio;   // any channel count; the first two are used
    double sampleRate = 0.0;
    uint16_t playBudget = 0;          // plays before it counts as used up; 0 = stock (see Sample)
    float pitchHz = 0.0f;             // main pitch of a tonal sound, 0 = not tonal (tuned to the key as it plays)
    BedKind kind = BedKind::Unknown;  // beds: water / air / rain / life (guessed from the name if unknown)
};

/**
    Where sources deliver sounds. Implemented by SampleLibrary.

    Thread-safe: may be called from the library's worker thread (inside
    SoundSource::service) or from any other non-audio thread a source owns.
    The library trims, normalises, resamples and loop-prepares every sound the
    same way, then hands it to the audio thread through a lock-free FIFO.
*/
class SoundSink
{
public:
    virtual ~SoundSink() = default;
    virtual void submit (DecodedSound sound) = 0;
};

/** Pool sizes a source can use to decide how much to deliver. */
struct PoolCapacities
{
    int oneShots = 32;
    int beds = 8;
    int calls = 16;

    int forPool (PoolId pool) const noexcept
    {
        return pool == PoolId::Beds ? beds : (pool == PoolId::Calls ? calls : oneShots);
    }
};

/**
    Anything that can feed sounds into Overgrow's pools.

    FolderSoundSource (files on disk), EmbeddedSoundSource (the starter kit
    inside the plugin) and GeneratorSource (fresh sounds from the local Stable
    Audio generator). A source can do its work inside service() or run its own
    thread and call SoundSink::submit() whenever a sound is ready.

    Pools have a fixed size: when a pool is full, a newly submitted sound
    replaces the stalest one (used up, then stock, then the most played), so a
    source can keep the material evolving simply by submitting more sounds.
*/
class SoundSource
{
public:
    virtual ~SoundSource() = default;

    virtual juce::String getName() const = 0;

    /** Called on the library thread when the pools were cleared (new folder,
        sample-rate change, manual reload). Start delivering from scratch. */
    virtual void reset() = 0;

    /** Called repeatedly on the library thread. Do a bounded amount of work
        (decode one file, poll a generator...), submit any results, and return
        how many milliseconds until you want to be called again. Blocking I/O is
        fine here: this never runs on the audio thread. */
    virtual int service (SoundSink& sink, const PoolCapacities& capacities) = 0;
};

} // namespace overgrow
