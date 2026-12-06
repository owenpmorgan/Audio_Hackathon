#include "KeyResonator.h"

#include <algorithm>
#include <cmath>

namespace overgrow
{
namespace
{
constexpr float kGlideSec = 0.04f;
constexpr float kFadeSec = 0.12f;
constexpr float kOutputTrim = 3.0f; // short pings (clicks, bubbles) ring at roughly half their input peak
constexpr float kMaxRingRatio = 0.7f; // output never exceeds this fraction of the input envelope
constexpr float kLimiterAttackMs = 0.5f;
constexpr float kLimiterReleaseMs = 80.0f;
constexpr float kMaxModeHz = 9000.0f; // modes above this are left out (and above 0.45 x the rate)

struct BodyMode
{
    float ratio, gain, decayScale;
};

struct BodyRecipe
{
    float decayScale; // relative to SetDecaySec()
    int count;
    BodyMode modes[KeyResonator::kMaxModes];
};

// Overtone ratios of real objects; upper modes quieter and shorter-lived.
constexpr BodyRecipe kBodies[] = {
    { 1.0f, 1, { { 1.0f, 1.0f, 1.0f } } },                                                               // Pure
    { 2.5f, 3, { { 1.0f, 1.0f, 1.0f }, { 6.27f, 0.28f, 0.3f }, { 17.55f, 0.08f, 0.12f } } },              // Kalimba (clamped tine)
    { 1.4f, 3, { { 1.0f, 1.0f, 1.0f }, { 3.99f, 0.35f, 0.4f }, { 10.65f, 0.12f, 0.18f } } },              // Marimba (tuned bar)
    { 2.0f, 4, { { 1.0f, 1.0f, 1.0f }, { 2.76f, 0.45f, 0.7f }, { 5.40f, 0.25f, 0.45f }, { 8.93f, 0.12f, 0.3f } } }, // Glass (free bar)
};
} // namespace

void KeyResonator::Init (float sampleRate) noexcept
{
    sampleRate_ = sampleRate > 0.0f ? sampleRate : 48000.0f;
    limiterAttack_ = OnePoleCoeff (kLimiterAttackMs, sampleRate_);
    limiterRelease_ = OnePoleCoeff (kLimiterReleaseMs, sampleRate_);
    SetDecaySec (1.2f);
    Reset();
}

void KeyResonator::Reset() noexcept
{
    for (auto& b : bands_)
    {
        std::fill (std::begin (b.reL), std::end (b.reL), 0.0f);
        std::fill (std::begin (b.imL), std::end (b.imL), 0.0f);
        std::fill (std::begin (b.reR), std::end (b.reR), 0.0f);
        std::fill (std::begin (b.imR), std::end (b.imR), 0.0f);
        b.gain = b.gainTarget = 0.0f;
    }
    activeBands_ = 0;
    inputEnv_ = 0.0f;
    limiterGain_ = 1.0f;
}

void KeyResonator::SetDecaySec (float seconds) noexcept
{
    decaySec_ = std::max (0.02f, seconds);
    UpdateModes();
}

void KeyResonator::SetBody (ResonatorBody body) noexcept
{
    if (body == body_)
        return;
    body_ = body;
    UpdateModes();
}

void KeyResonator::UpdateModes() noexcept
{
    const BodyRecipe& recipe = kBodies[static_cast<int> (body_)];
    modeCount_ = recipe.count;

    float energy = 0.0f;
    for (int k = 0; k < modeCount_; ++k)
        energy += recipe.modes[k].gain * recipe.modes[k].gain;
    const float normalise = 1.0f / std::sqrt (std::max (energy, 1.0e-6f));

    float longestRadius = 0.0f;
    for (int k = 0; k < kMaxModes; ++k)
    {
        Mode& m = modes_[k];
        if (k >= modeCount_)
        {
            m = Mode {};
            continue;
        }
        const BodyMode& spec = recipe.modes[k];
        m.ratio = spec.ratio;
        m.gain = spec.gain * normalise;
        m.radius = std::exp (-1.0f / (decaySec_ * recipe.decayScale * spec.decayScale * sampleRate_));
        m.inputScale = 1.0f - m.radius;                  // unity gain at resonance
        m.makeup = std::sqrt (4.0f / (1.0f - m.radius)); // white noise in -> about the same power out
        longestRadius = std::max (longestRadius, m.radius);
    }
    envRelease_ = longestRadius; // the input envelope releases like the longest ring
}

void KeyResonator::SetFrequencies (const float* hz, int count) noexcept
{
    count = std::max (0, std::min (count, kMaxBands));
    const float nyquistGuard = 0.45f * sampleRate_;

    for (int i = 0; i < kMaxBands; ++i)
    {
        Band& b = bands_[i];
        if (i < count && hz[i] > 20.0f && hz[i] < nyquistGuard)
        {
            b.target = hz[i];
            if (b.gain < 1.0e-3f)
                b.freq = b.target; // silent band: jump straight to the new note
            b.gainTarget = 1.0f;
        }
        else
        {
            b.gainTarget = 0.0f;
        }
    }
    activeBands_ = count;
}

void KeyResonator::Process (const float* inL, const float* inR, float* outL, float* outR, int numFrames) noexcept
{
    std::fill (outL, outL + numFrames, 0.0f);
    std::fill (outR, outR + numFrames, 0.0f);

    const auto n = static_cast<float> (numFrames);
    const float glide = 1.0f - std::exp (-n / (kGlideSec * sampleRate_));
    const float fade = 1.0f - std::exp (-n / (kFadeSec * sampleRate_));
    const float bandNorm = kOutputTrim / std::sqrt (static_cast<float> (std::max (1, activeBands_)));
    const float maxModeHz = std::min (kMaxModeHz, 0.45f * sampleRate_);
    constexpr float tiny = 1.0e-9f; // ~-180 dBFS

    for (auto& b : bands_)
    {
        if (b.gainTarget <= 0.0f && b.gain < 1.0e-5f)
        {
            b.gain = 0.0f;
            Band cleared;
            cleared.freq = b.freq;
            cleared.target = b.target;
            b = cleared;
            continue;
        }

        b.freq += (b.target - b.freq) * glide;
        const float g0 = b.gain;
        b.gain += (b.gainTarget - b.gain) * fade;
        const float gStep = (b.gain - g0) / n;

        for (int k = 0; k < modeCount_; ++k)
        {
            const Mode& m = modes_[k];
            const float modeHz = b.freq * m.ratio;
            if (modeHz >= maxModeHz)
            {
                b.reL[k] = b.imL[k] = b.reR[k] = b.imR[k] = 0.0f;
                continue;
            }

            const float w = 2.0f * kPi * modeHz / sampleRate_;
            const float rc = m.radius * std::cos (w);
            const float rs = m.radius * std::sin (w);
            const float outScale = m.gain * m.makeup * bandNorm;

            float reL = b.reL[k], imL = b.imL[k], reR = b.reR[k], imR = b.imR[k];
            float g = g0;
            for (int i = 0; i < numFrames; ++i)
            {
                const float nreL = rc * reL - rs * imL + inL[i] * m.inputScale;
                imL = rs * reL + rc * imL;
                reL = nreL;
                const float nreR = rc * reR - rs * imR + inR[i] * m.inputScale;
                imR = rs * reR + rc * imR;
                reR = nreR;

                g += gStep;
                outL[i] += imL * g * outScale;
                outR[i] += imR * g * outScale;
            }

            // Rings decay towards denormals: settle them to exact zero.
            b.reL[k] = std::fabs (reL) < tiny ? 0.0f : reL;
            b.imL[k] = std::fabs (imL) < tiny ? 0.0f : imL;
            b.reR[k] = std::fabs (reR) < tiny ? 0.0f : reR;
            b.imR[k] = std::fabs (imR) < tiny ? 0.0f : imR;
        }
    }

    // Limit the ring to a fraction of how hard the bank was hit.
    for (int i = 0; i < numFrames; ++i)
    {
        const float x = std::max (std::fabs (inL[i]), std::fabs (inR[i]));
        inputEnv_ = std::max (x, inputEnv_ * envRelease_);

        const float y = std::max (std::fabs (outL[i]), std::fabs (outR[i]));
        const float allowed = kMaxRingRatio * inputEnv_;
        const float target = y > allowed ? (y > 0.0f ? allowed / y : 0.0f) : 1.0f;
        const float coeff = target < limiterGain_ ? limiterAttack_ : limiterRelease_;
        limiterGain_ = target + coeff * (limiterGain_ - target);

        outL[i] *= limiterGain_;
        outR[i] *= limiterGain_;
    }
    if (inputEnv_ < 1.0e-12f)
        inputEnv_ = 0.0f;
}

} // namespace overgrow
