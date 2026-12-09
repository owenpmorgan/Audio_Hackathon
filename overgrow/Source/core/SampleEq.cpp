#include "SampleEq.h"

#include <cmath>

namespace overgrow
{
namespace
{
constexpr float kLowShelfHz = 250.0f;
constexpr float kMidHz = 1000.0f;
constexpr float kMidQ = 0.7f;
constexpr float kHighShelfHz = 5000.0f;
constexpr float kSmoothingSec = 0.04f;
constexpr float kMaxDb = 12.0f;
} // namespace

void SampleEq::Init (float sampleRate) noexcept
{
    sampleRate_ = sampleRate > 0.0f ? sampleRate : 48000.0f;
    Reset();
}

void SampleEq::Reset() noexcept
{
    lowCut_ = lowCutTarget_;
    low_ = lowTarget_;
    mid_ = midTarget_;
    high_ = highTarget_;
    for (int ch = 0; ch < 2; ++ch)
    {
        cut_[ch].Reset();
        lowShelf_[ch].Reset();
        peak_[ch].Reset();
        highShelf_[ch].Reset();
    }
    Design();
}

void SampleEq::SetGains (float lowDb, float midDb, float highDb) noexcept
{
    lowTarget_ = Clamp (lowDb, -kMaxDb, kMaxDb);
    midTarget_ = Clamp (midDb, -kMaxDb, kMaxDb);
    highTarget_ = Clamp (highDb, -kMaxDb, kMaxDb);
}

void SampleEq::Design() noexcept
{
    const Biquad cut = Biquad::Highpass (lowCut_, sampleRate_);
    const Biquad ls = Biquad::LowShelf (kLowShelfHz, sampleRate_, low_);
    const Biquad pk = Biquad::Peak (kMidHz, sampleRate_, kMidQ, mid_);
    const Biquad hs = Biquad::HighShelf (kHighShelfHz, sampleRate_, high_);
    for (int ch = 0; ch < 2; ++ch)
    {
        cut_[ch].SetCoefficients (cut);
        lowShelf_[ch].SetCoefficients (ls);
        peak_[ch].SetCoefficients (pk);
        highShelf_[ch].SetCoefficients (hs);
    }
}

void SampleEq::Process (float* left, float* right, int numFrames) noexcept
{
    // Block-rate smoothing (Low Cut in the log domain), then retune if anything moved.
    const float k = 1.0f - std::exp (-static_cast<float> (numFrames) / (kSmoothingSec * sampleRate_));
    bool changed = false;
    auto approach = [&] (float& value, float target, float epsilon)
    {
        const float diff = target - value;
        if (std::fabs (diff) <= 0.0f)
            return;
        changed = true;
        value = std::fabs (diff) < epsilon ? target : value + diff * k;
    };
    const float logCut = std::log2 (lowCut_);
    const float cutDiff = std::log2 (lowCutTarget_) - logCut;
    if (std::fabs (cutDiff) > 0.0f)
    {
        changed = true;
        lowCut_ = std::fabs (cutDiff) < 1.0e-3f ? lowCutTarget_ : std::exp2 (logCut + cutDiff * k);
    }
    approach (low_, lowTarget_, 0.01f);
    approach (mid_, midTarget_, 0.01f);
    approach (high_, highTarget_, 0.01f);
    if (changed)
        Design();

    float* channels[2] = { left, right };
    for (int ch = 0; ch < 2; ++ch)
    {
        float* x = channels[ch];
        for (int i = 0; i < numFrames; ++i)
            x[i] = highShelf_[ch].Process (peak_[ch].Process (lowShelf_[ch].Process (cut_[ch].Process (x[i]))));
    }
}

} // namespace overgrow
