#include "TapeWear.h"

#include <algorithm>
#include <cmath>

namespace overgrow
{
namespace
{
constexpr float kWowHz = 0.55f;
constexpr float kFlutterHz = 6.8f;
constexpr float kWowMs = 2.2f;      // at amount 1: ~0.75 % (13 cent) pitch sway
constexpr float kFlutterMs = 0.06f;
constexpr float kDriftMs = 1.2f;
constexpr float kDriftSec = 0.7f;   // new drift target this often (smoothed)
constexpr float kMaxHold = 3.5f;    // sample-rate divisor at amount 1 (48 k -> ~14 k)
constexpr float kCrushBlend = 0.7f;
constexpr float kDropoutsPerSec = 0.18f;
constexpr float kAmountSmoothingSec = 0.05f;
} // namespace

void TapeWear::Init (float sampleRate, uint32_t seed)
{
    sampleRate_ = sampleRate > 0.0f ? sampleRate : 48000.0f;
    rng_.Seed (seed);

    baseDelay_ = std::max (4u, static_cast<uint32_t> (kBaseDelayMs * 0.001f * sampleRate_));
    wowDepth_ = kWowMs * 0.001f * sampleRate_;
    flutterDepth_ = kFlutterMs * 0.001f * sampleRate_;
    driftDepth_ = kDriftMs * 0.001f * sampleRate_;

    const float maxDelay = static_cast<float> (baseDelay_) + wowDepth_ + flutterDepth_ + driftDepth_ + 4.0f;
    uint32_t size = 16;
    while (static_cast<float> (size) < maxDelay)
        size <<= 1;
    bufL_.assign (size, 0.0f);
    bufR_.assign (size, 0.0f);
    mask_ = size - 1;

    wowRotCos_ = std::cos (2.0f * kPi * kWowHz / sampleRate_);
    wowRotSin_ = std::sin (2.0f * kPi * kWowHz / sampleRate_);
    flutRotCos_ = std::cos (2.0f * kPi * kFlutterHz / sampleRate_);
    flutRotSin_ = std::sin (2.0f * kPi * kFlutterHz / sampleRate_);
    driftCoeff_ = OnePoleCoeff (kDriftSec * 1000.0f, sampleRate_);

    Reset();
}

void TapeWear::Reset() noexcept
{
    std::fill (bufL_.begin(), bufL_.end(), 0.0f);
    std::fill (bufR_.begin(), bufR_.end(), 0.0f);
    write_ = 0;
    wowCos_ = flutCos_ = 1.0f;
    wowSin_ = flutSin_ = 0.0f;
    drift_ = driftTarget_ = 0.0f;
    driftCountdown_ = 0;
    holdPhase_ = 0.0f;
    heldL_ = heldR_ = 0.0f;
    toneL_.Reset();
    toneR_.Reset();
    dropoutCountdown_ = static_cast<uint32_t> (sampleRate_);
    dropoutAge_ = dropoutLength_ = 0;
    amount_ = target_;
    toneAmount_ = -1.0f;
    active_ = false;
}

void TapeWear::UpdateTone() noexcept
{
    // Worn tape loses top end: 18 kHz at a touch of wear, ~8 kHz at full.
    const float cutoff = std::min (18000.0f - 10000.0f * amount_, 0.45f * sampleRate_);
    const Biquad lp = Biquad::Lowpass (cutoff, sampleRate_);
    toneL_.b0 = toneR_.b0 = lp.b0;
    toneL_.b1 = toneR_.b1 = lp.b1;
    toneL_.b2 = toneR_.b2 = lp.b2;
    toneL_.a1 = toneR_.a1 = lp.a1;
    toneL_.a2 = toneR_.a2 = lp.a2;
    toneAmount_ = amount_;
}

void TapeWear::Process (float* left, float* right, int numFrames) noexcept
{
    if (bufL_.empty())
        return;

    // Block-rate amount smoothing.
    const float k = 1.0f - std::exp (-static_cast<float> (numFrames) / (kAmountSmoothingSec * sampleRate_));
    amount_ += (target_ - amount_) * k;
    if (std::fabs (target_ - amount_) < 1.0e-4f)
        amount_ = target_;

    const float a = amount_;
    if (a > 0.0f && ! active_)
    {
        // Coming out of pass-through: start the worn path from a clean state.
        toneL_.Reset();
        toneR_.Reset();
        heldL_ = heldR_ = 0.0f;
        holdPhase_ = 1.0f;
    }
    active_ = a > 0.0f;
    if (a > 0.0f && std::fabs (a - toneAmount_) > 0.01f)
        UpdateTone();

    const float holdStep = 1.0f / (1.0f + (kMaxHold - 1.0f) * a);
    const float levels = std::exp2 (11.0f - 4.0f * a); // 12 -> 8 bits
    const float crush = kCrushBlend * a;

    for (int i = 0; i < numFrames; ++i)
    {
        bufL_[write_] = left[i];
        bufR_[write_] = right[i];
        write_ = (write_ + 1) & mask_;

        float yl, yr;

        if (a <= 0.0f)
        {
            // Exact pass-through (delayed).
            yl = bufL_[(write_ - baseDelay_) & mask_];
            yr = bufR_[(write_ - baseDelay_) & mask_];
        }
        else
        {
            // Transport: wow + flutter + drift on the read position.
            float c = wowCos_;
            wowCos_ = c * wowRotCos_ - wowSin_ * wowRotSin_;
            wowSin_ = wowSin_ * wowRotCos_ + c * wowRotSin_;
            c = flutCos_;
            flutCos_ = c * flutRotCos_ - flutSin_ * flutRotSin_;
            flutSin_ = flutSin_ * flutRotCos_ + c * flutRotSin_;

            if (driftCountdown_-- == 0)
            {
                driftTarget_ = rng_.NextBipolar();
                driftCountdown_ = static_cast<uint32_t> (kDriftSec * sampleRate_);
            }
            drift_ = driftTarget_ + driftCoeff_ * (drift_ - driftTarget_);

            const float mod = a * (wowDepth_ * wowSin_ + flutterDepth_ * flutSin_ + driftDepth_ * drift_);
            const float delay = static_cast<float> (baseDelay_) + mod;
            const auto whole = static_cast<uint32_t> (delay);
            const float frac = delay - static_cast<float> (whole);
            const uint32_t i0 = (write_ - whole) & mask_;
            const uint32_t i1 = (write_ - whole - 1) & mask_;
            yl = bufL_[i0] + frac * (bufL_[i1] - bufL_[i0]);
            yr = bufR_[i0] + frac * (bufR_[i1] - bufR_[i0]);

            // Lossy: sample-and-hold at a lower rate + fewer bits, blended in.
            holdPhase_ += holdStep;
            if (holdPhase_ >= 1.0f)
            {
                holdPhase_ -= 1.0f;
                heldL_ = std::round (yl * levels) / levels;
                heldR_ = std::round (yr * levels) / levels;
            }
            yl += crush * (heldL_ - yl);
            yr += crush * (heldR_ - yr);

            yl = toneL_.Process (yl);
            yr = toneR_.Process (yr);

            // Occasional soft dropouts.
            if (dropoutLength_ > 0)
            {
                const float t = static_cast<float> (dropoutAge_) / static_cast<float> (dropoutLength_);
                const float dip = 1.0f - dropoutDepth_ * SinQuarter (kHalfPi * (1.0f - std::fabs (2.0f * t - 1.0f)));
                yl *= dip;
                yr *= dip;
                if (++dropoutAge_ >= dropoutLength_)
                    dropoutLength_ = dropoutAge_ = 0;
            }
            else if (dropoutCountdown_-- == 0)
            {
                dropoutLength_ = static_cast<uint32_t> ((0.04f + 0.11f * rng_.Next01()) * sampleRate_);
                dropoutDepth_ = a * (0.35f + 0.3f * rng_.Next01());
                dropoutAge_ = 0;
                ++dropouts_;
                const float gap = sampleRate_ / (kDropoutsPerSec * a) * (0.5f + rng_.Next01());
                dropoutCountdown_ = static_cast<uint32_t> (std::min (gap, 1.0e9f));
            }
        }

        left[i] = yl;
        right[i] = yr;
    }

    // Keep the oscillators on the unit circle.
    float norm = 1.0f / std::sqrt (wowCos_ * wowCos_ + wowSin_ * wowSin_);
    wowCos_ *= norm;
    wowSin_ *= norm;
    norm = 1.0f / std::sqrt (flutCos_ * flutCos_ + flutSin_ * flutSin_);
    flutCos_ *= norm;
    flutSin_ *= norm;
}

} // namespace overgrow
