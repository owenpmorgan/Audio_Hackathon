#pragma once

#include "DspMath.h"
#include "Filters.h"

#include <cstdint>
#include <vector>

namespace overgrow
{

/**
    A granular cloud scattered from the last second or two of guitar.

    Botanica's granular move: random start positions, pitched grains, some
    reversed, smeared into the space. Grains (70-220 ms, Hann windowed) read
    from a continuous capture of the input, mostly an octave up (glints),
    sometimes at pitch or an octave down (octaves only, never fifths, so
    every grain stays in key), about a third of them reversed, each with its
    own pan. Everything they play is something you just played.

    Output is band-limited (250 Hz-6.5 kHz). Init() allocates; the rest is
    realtime-safe.
*/
class GrainCloud
{
public:
    static constexpr int kMaxGrains = 16;

    void Init (float sampleRate, float maxLookbackSec = 1.5f, uint32_t seed = 0x6A41C10Du);
    void Reset() noexcept;

    /** Average grains per second (0 = no new grains; running ones finish). */
    void SetDensity (float grainsPerSec) noexcept { density_ = grainsPerSec > 0.0f ? grainsPerSec : 0.0f; }

    /** Peak gain of a grain. */
    void SetGain (float gain) noexcept { gain_ = gain; }

    /** Records `input` (mono guitar) and adds the cloud into outL/outR. */
    void Process (const float* input, float* outL, float* outR, int numFrames) noexcept;

    int ActiveGrains() const noexcept;
    uint32_t GrainsStarted() const noexcept { return started_; }

private:
    struct Grain
    {
        bool active = false;
        double position = 0.0; // absolute input index (fractional)
        double step = 1.0;     // negative = reversed
        uint32_t length = 0;
        uint32_t age = 0;
        float gainL = 0.0f, gainR = 0.0f;
        float envCos = 1.0f, envSin = 0.0f; // Hann window via a rotating phasor
        float rotCos = 1.0f, rotSin = 0.0f;
    };

    void Spawn() noexcept;

    std::vector<float> ring_;
    uint32_t mask_ = 0;
    uint64_t written_ = 0;

    Grain grains_[kMaxGrains];
    Rng rng_;
    float sampleRate_ = 48000.0f;
    float density_ = 0.0f;
    float gain_ = 0.7f;
    double phase_ = 0.0;     // grains "owed": advances by density / sampleRate every sample
    double nextSpawn_ = 0.0; // jittered spacing (in grain periods) until the next grain
    uint32_t maxLookback_ = 0;
    uint32_t started_ = 0;

    Biquad hpL_, hpR_, lpL_, lpR_;
    uint32_t tail_ = 0;
    uint32_t tailLength_ = 1;
};

} // namespace overgrow
