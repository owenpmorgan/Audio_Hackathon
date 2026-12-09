#include "ReverseSwell.h"

#include <algorithm>

namespace overgrow
{
namespace
{
constexpr float kSkipAttackSec = 0.03f; // leave the pick out of the swell
constexpr float kFadeInPortion = 0.25f;  // extra fade-in on top of the natural reversed rise
constexpr float kFadeOutPortion = 0.16f; // soft landing instead of the reversed pick snap
} // namespace

void ReverseSwell::Init (float sampleRate, float maxLengthSec)
{
    sampleRate_ = sampleRate > 0.0f ? sampleRate : 48000.0f;
    maxLength_ = static_cast<uint32_t> (std::max (0.1f, maxLengthSec) * sampleRate_);
    skip_ = static_cast<uint32_t> (kSkipAttackSec * sampleRate_);

    // A voice reads its segment until 2 * length after the trigger, so the
    // ring must hold more than that.
    const uint64_t needed = 2ull * maxLength_ + skip_ + 1024ull;
    uint64_t size = 1;
    while (size < needed)
        size <<= 1;

    ring_.assign (static_cast<size_t> (size), 0.0f);
    mask_ = static_cast<uint32_t> (size - 1);

    hpL_ = hpR_ = Biquad::Highpass (200.0f, sampleRate_);
    lpL_ = lpR_ = Biquad::Lowpass (4500.0f, sampleRate_);

    tailLength_ = static_cast<uint32_t> (0.05f * sampleRate_) + 1;

    SetLengthSec (1.5f);
    Reset();
}

void ReverseSwell::Reset() noexcept
{
    std::fill (ring_.begin(), ring_.end(), 0.0f);
    written_ = 0;
    tail_ = 0;
    for (auto& v : voices_)
        v = Voice {};
    hpL_.Reset();
    hpR_.Reset();
    lpL_.Reset();
    lpR_.Reset();
}

void ReverseSwell::SetLengthSec (float seconds) noexcept
{
    const auto samples = static_cast<uint32_t> (std::max (0.1f, seconds) * sampleRate_);
    length_ = std::min (samples, maxLength_);
}

bool ReverseSwell::Trigger (float gain, float pan, uint32_t offset) noexcept
{
    for (auto& v : voices_)
    {
        if (v.active)
            continue;

        pan = Clamp (pan, -1.0f, 1.0f);
        const float angle = (pan + 1.0f) * 0.5f * kHalfPi;

        v.active = true;
        v.start = written_ + offset + skip_;
        v.length = length_;
        v.played = 0;
        v.gainL = gain * SinQuarter (kHalfPi - angle);
        v.gainR = gain * SinQuarter (angle);
        return true;
    }
    return false;
}

float ReverseSwell::Envelope (uint32_t played, uint32_t length) const noexcept
{
    const float t = static_cast<float> (played) / static_cast<float> (length);
    float g = 1.0f;

    if (t < kFadeInPortion)
    {
        const float x = t / kFadeInPortion;
        g = x * x;
    }

    if (t > 1.0f - kFadeOutPortion)
    {
        const float x = (1.0f - t) / kFadeOutPortion; // 1 -> 0
        g *= SinQuarter (Clamp01 (x) * kHalfPi);
    }

    return g;
}

void ReverseSwell::Process (const float* input, float* outL, float* outR, int numFrames) noexcept
{
    if (ring_.empty())
        return;

    for (int i = 0; i < numFrames; ++i)
    {
        ring_[static_cast<uint32_t> (written_) & mask_] = input[i];
        ++written_;

        float l = 0.0f, r = 0.0f;
        bool any = false;

        for (auto& v : voices_)
        {
            if (! v.active || written_ < v.start + v.length)
                continue; // inactive, or still capturing the segment

            // Reverse read: last captured sample first.
            const uint64_t index = v.start + v.length - 1 - v.played;
            const float x = ring_[static_cast<uint32_t> (index) & mask_] * Envelope (v.played, v.length);
            l += x * v.gainL;
            r += x * v.gainR;
            any = true;

            if (++v.played >= v.length)
                v.active = false;
        }

        if (any)
            tail_ = tailLength_;

        if (any || tail_ > 0)
        {
            outL[i] += lpL_.Process (hpL_.Process (l));
            outR[i] += lpR_.Process (hpR_.Process (r));

            if (! any && --tail_ == 0)
            {
                // Filter ring-out finished: settle to exact zero (no denormal tails).
                hpL_.Reset();
                hpR_.Reset();
                lpL_.Reset();
                lpR_.Reset();
            }
        }
    }
}

int ReverseSwell::ActiveVoices() const noexcept
{
    int n = 0;
    for (const auto& v : voices_)
        if (v.active)
            ++n;
    return n;
}

} // namespace overgrow
