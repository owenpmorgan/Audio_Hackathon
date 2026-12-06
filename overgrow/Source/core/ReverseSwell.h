#pragma once

#include "DspMath.h"
#include "Filters.h"

#include <cstdint>
#include <vector>

namespace overgrow
{

/**
    Reverse swells: the botanica "reversed tail" move, done live.

    The guitar is recorded continuously. Trigger() marks a note: once the next
    `length` seconds of it have been captured (skipping the pick attack), that
    segment is played back reversed. A reversed decay is a natural swell - it
    rises from nothing and peaks where the note was loudest - and a soft
    fade at the end keeps the reversed pick from snapping. The result is a
    swell of what you just played, arriving one segment later, like a
    reversed echo blooming back.

    Output is band-limited (high-pass ~200 Hz, low-pass ~4.5 kHz) so swells sit
    behind the guitar. Meant to be sent heavily into the reverb.

    Init() allocates; everything else is realtime-safe.
*/
class ReverseSwell
{
public:
    static constexpr int kMaxVoices = 3;

    void Init (float sampleRate, float maxLengthSec = 2.5f);
    void Reset() noexcept;

    /** Segment length (= swell duration), clamped to the Init() maximum. */
    void SetLengthSec (float seconds) noexcept;

    /** Starts capturing a note picked `offset` samples into the next Process() call.
        `pan` in [-1, 1]. Returns false if all voices are busy. */
    bool Trigger (float gain, float pan, uint32_t offset = 0) noexcept;

    /** Records `input` (mono guitar) and adds the swells into outL/outR. */
    void Process (const float* input, float* outL, float* outR, int numFrames) noexcept;

    int ActiveVoices() const noexcept;
    float LengthSec() const noexcept { return static_cast<float> (length_) / sampleRate_; }

private:
    struct Voice
    {
        bool active = false;
        uint64_t start = 0;   // absolute sample index of the segment start
        uint32_t length = 0;
        uint32_t played = 0;  // samples output so far (0 while still capturing)
        float gainL = 0.0f;
        float gainR = 0.0f;
    };

    float Envelope (uint32_t played, uint32_t length) const noexcept;

    std::vector<float> ring_;
    uint32_t mask_ = 0;
    uint64_t written_ = 0;

    Voice voices_[kMaxVoices];
    float sampleRate_ = 48000.0f;
    uint32_t maxLength_ = 0;
    uint32_t length_ = 0;
    uint32_t skip_ = 0;
    uint32_t tail_ = 0;
    uint32_t tailLength_ = 1;

    Biquad hpL_, hpR_, lpL_, lpR_;
};

} // namespace overgrow
