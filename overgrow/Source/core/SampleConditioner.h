#pragma once

#include "Sample.h"

#include <cstdint>
#include <memory>

namespace overgrow
{

/** How a raw decoded sound is turned into an engine-ready Sample. */
struct ConditionSettings
{
    PoolId pool = PoolId::OneShots;
    float targetSampleRate = 48000.0f;

    float maxSeconds = 6.0f;          // longer material is truncated (with a fade)
    float minSeconds = 0.02f;         // shorter material (after trimming) is rejected

    float trimThresholdDb = -50.0f;   // silence threshold, relative to the sound's peak
    float trimFloorDb = -80.0f;       // ...but never below this absolute level
    float trimPreRollMs = 1.0f;       // kept before the first audible frame
    float trimTailMs = 5.0f;          // kept after the last audible frame

    float oneShotPeakDb = -1.0f;      // one-shots: peak normalisation target
    float bedRmsDb = -20.0f;          // beds: loudness (RMS) normalisation target...
    float bedPeakCeilingDb = -1.0f;   // ...without letting the peak exceed this

    float bedLoopCrossfadeSec = 1.5f; // beds: tail is crossfaded into the head so the loop is seamless
};

/**
    Trim leading/trailing silence, resample to the target rate, normalise,
    fade the edges and, for beds, make the material loop seamlessly.

    `channels` holds `numChannels` planar pointers of `numFrames` samples each;
    only the first two channels are used and mono stays mono.

    Allocates: call this on a background thread only. Returns nullptr (and sets
    `error` when given) for silent or too-short material.
*/
std::unique_ptr<Sample> ConditionSound (const float* const* channels,
                                        int numChannels,
                                        int64_t numFrames,
                                        float sourceSampleRate,
                                        const ConditionSettings& settings,
                                        const char** error = nullptr);

} // namespace overgrow
