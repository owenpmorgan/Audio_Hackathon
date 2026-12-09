#pragma once

#include "Filters.h"

namespace overgrow
{

/**
    A simple stereo EQ for the sample layers (field recordings and hits):
    low cut (12 dB/oct), low shelf (250 Hz), mid peak (1 kHz) and high shelf
    (5 kHz), each +-12 dB. Settings are smoothed per block (~40 ms) and the
    filters are retuned without resetting their state, so turning a knob does
    not click. Fixed size, no allocation, portable.
*/
class SampleEq
{
public:
    static constexpr float kLowCutOffHz = 20.0f; // the bottom of the Low Cut range: effectively off

    void Init (float sampleRate) noexcept;
    void Reset() noexcept;

    void SetLowCut (float hz) noexcept { lowCutTarget_ = Clamp (hz, kLowCutOffHz, 1000.0f); }
    void SetGains (float lowDb, float midDb, float highDb) noexcept;

    /** In place. */
    void Process (float* left, float* right, int numFrames) noexcept;

private:
    void Design() noexcept;

    float sampleRate_ = 48000.0f;
    float lowCut_ = kLowCutOffHz, low_ = 0.0f, mid_ = 0.0f, high_ = 0.0f;
    float lowCutTarget_ = kLowCutOffHz, lowTarget_ = 0.0f, midTarget_ = 0.0f, highTarget_ = 0.0f;
    Biquad cut_[2], lowShelf_[2], peak_[2], highShelf_[2];
};

} // namespace overgrow
