#pragma once

#include "DspMath.h"

#include <cstdint>

namespace overgrow
{

/**
    A bank of ringing resonators tuned to the notes you are playing.

    The botanica trick of pitching unpitched sounds: pinging resonant filters
    (or a vocoder) with clicks, bubbles and noise so they ring in key. Each
    note is a small modal "body" (Chromaphone-style): a few modes at the
    overtone ratios of a real object, the upper ones quieter and shorter,
        Pure     one mode (a sine ring)
        Kalimba  clamped tine        1, 6.27, 17.55
        Marimba  tuned wooden bar    1, 3.99, 10.65
        Glass    free bar, bell-like 1, 2.76, 5.40, 8.93
    Each mode is a complex one-pole resonator (z <- r e^{jw} z + x), which stays
    numerically clean even with second-long rings at low frequencies.

    Frequencies come from outside (Overgrow uses the strongest partials the
    bloom has learned). Bands glide to new targets over ~40 ms and fade in/out
    when the number of notes changes, so retuning never clicks.

    Gain: the makeup is set so short broadband pings (clicks, bubbles, noise)
    ring at a useful level. A tonal input that lands exactly on a band would
    then be amplified enormously, so the output is limited to a fraction of the
    input's own envelope (which releases as slowly as the ring decays): a ping
    can never ring louder than it was hit.

    Fixed size, no allocation, portable.
*/
enum class ResonatorBody : uint8_t
{
    Pure = 0,
    Kalimba,
    Marimba,
    Glass
};

class KeyResonator
{
public:
    static constexpr int kMaxBands = 8;
    static constexpr int kMaxModes = 4;

    void Init (float sampleRate) noexcept;
    void Reset() noexcept;

    /** Ring time constant of a Pure body: how long a ping keeps singing. Other
        bodies scale it (a kalimba tine rings longer than a wooden bar). */
    void SetDecaySec (float seconds) noexcept;

    /** Which object each note sounds like. Default: Pure. */
    void SetBody (ResonatorBody body) noexcept;
    ResonatorBody Body() const noexcept { return body_; }

    /** New target frequencies (Hz). Bands beyond `count` fade out. */
    void SetFrequencies (const float* hz, int count) noexcept;

    /** Writes (overwrites) the resonated signal. Inputs and outputs must not alias. */
    void Process (const float* inL, const float* inR, float* outL, float* outR, int numFrames) noexcept;

    int ActiveBands() const noexcept { return activeBands_; }
    float BandFrequency (int band) const noexcept { return bands_[band].freq; }

private:
    struct Band
    {
        float freq = 440.0f;
        float target = 440.0f;
        float gain = 0.0f;
        float gainTarget = 0.0f;
        float reL[kMaxModes] {}, imL[kMaxModes] {}, reR[kMaxModes] {}, imR[kMaxModes] {};
    };

    struct Mode
    {
        float ratio = 1.0f;
        float gain = 0.0f;   // output weight (energy-normalised over the body)
        float radius = 0.0f;
        float inputScale = 0.0f;
        float makeup = 0.0f;
    };

    void UpdateModes() noexcept;

    Band bands_[kMaxBands];
    Mode modes_[kMaxModes];
    int modeCount_ = 1;
    ResonatorBody body_ = ResonatorBody::Pure;
    float decaySec_ = 1.2f;
    float sampleRate_ = 48000.0f;
    int activeBands_ = 0;

    // Envelope limiter (linked stereo).
    float inputEnv_ = 0.0f;
    float envRelease_ = 0.0f;
    float limiterGain_ = 1.0f;
    float limiterAttack_ = 0.0f;
    float limiterRelease_ = 0.0f;
};

} // namespace overgrow
