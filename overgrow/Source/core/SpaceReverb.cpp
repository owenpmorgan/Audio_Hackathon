#include "SpaceReverb.h"

#include <algorithm>
#include <cmath>

namespace overgrow
{
namespace
{
// Mutually prime-ish lengths (ms): long enough for a smooth hall, no flutter.
constexpr float kLineMs[SpaceReverb::kLines] = { 43.7f, 51.1f, 58.3f, 64.9f, 71.9f, 79.3f, 86.1f, 97.7f };
constexpr float kLfoHz[SpaceReverb::kLines] = { 0.13f, 0.21f, 0.17f, 0.29f, 0.11f, 0.23f, 0.19f, 0.31f };
constexpr float kDiffMsL[SpaceReverb::kDiffusers] = { 4.1f, 5.9f, 8.3f, 11.7f };
constexpr float kDiffMsR[SpaceReverb::kDiffusers] = { 4.5f, 6.3f, 7.9f, 12.3f };
constexpr float kDiffGain = 0.62f;
constexpr float kModDepthMs = 0.6f;
constexpr float kMaxPreDelayMs = 150.0f;
constexpr float kInjectGain = 0.5f;
constexpr float kOutputGain = 0.6f;

inline void Hadamard8 (float* x) noexcept
{
    for (int span = 1; span < 8; span <<= 1)
        for (int i = 0; i < 8; i += span << 1)
            for (int j = i; j < i + span; ++j)
            {
                const float a = x[j];
                const float b = x[j + span];
                x[j] = a + b;
                x[j + span] = a - b;
            }

    constexpr float norm = 0.35355339059327373f; // 1/sqrt(8)
    for (int i = 0; i < 8; ++i)
        x[i] *= norm;
}
} // namespace

void SpaceReverb::Delay::Allocate (float maxSamples)
{
    uint32_t size = 4;
    while (static_cast<float> (size) < maxSamples + 4.0f)
        size <<= 1;
    buffer.assign (size, 0.0f);
    mask = size - 1;
    write = 0;
}

void SpaceReverb::Delay::Clear() noexcept
{
    std::fill (buffer.begin(), buffer.end(), 0.0f);
    write = 0;
}

void SpaceReverb::Init (float sampleRate)
{
    sampleRate_ = sampleRate > 0.0f ? sampleRate : 48000.0f;
    const float msToSamples = sampleRate_ * 0.001f;

    preDelayL_.Allocate (kMaxPreDelayMs * msToSamples);
    preDelayR_.Allocate (kMaxPreDelayMs * msToSamples);

    for (int i = 0; i < kDiffusers; ++i)
    {
        diffL_[i].length = std::max (1u, static_cast<uint32_t> (kDiffMsL[i] * msToSamples));
        diffR_[i].length = std::max (1u, static_cast<uint32_t> (kDiffMsR[i] * msToSamples));
        diffL_[i].delay.Allocate (static_cast<float> (diffL_[i].length));
        diffR_[i].delay.Allocate (static_cast<float> (diffR_[i].length));
        diffL_[i].gain = diffR_[i].gain = kDiffGain;
    }

    modDepth_ = kModDepthMs * msToSamples;

    for (int i = 0; i < kLines; ++i)
    {
        lengths_[i] = kLineMs[i] * msToSamples;
        lines_[i].Allocate (lengths_[i] + 2.0f * modDepth_ + 2.0f);

        const float w = 2.0f * kPi * kLfoHz[i] / sampleRate_;
        lfoRotCos_[i] = std::cos (w);
        lfoRotSin_[i] = std::sin (w);
    }

    SetInputFilters (250.0f, 5000.0f);
    SetPreDelayMs (45.0f);
    SetDampingHz (dampingHz_);
    SetDecaySec (decaySec_);
    Reset();
}

void SpaceReverb::Reset() noexcept
{
    hpL_.Reset();
    hpR_.Reset();
    lpL_.Reset();
    lpR_.Reset();
    preDelayL_.Clear();
    preDelayR_.Clear();

    for (int i = 0; i < kDiffusers; ++i)
    {
        diffL_[i].delay.Clear();
        diffR_[i].delay.Clear();
    }

    for (int i = 0; i < kLines; ++i)
    {
        lines_[i].Clear();
        damp_[i] = 0.0f;
        // Spread the LFO phases so the lines never move together.
        const float phase = 2.0f * kPi * static_cast<float> (i) / static_cast<float> (kLines);
        lfoCos_[i] = std::cos (phase);
        lfoSin_[i] = std::sin (phase);
    }
}

void SpaceReverb::SetDecaySec (float rt60) noexcept
{
    decaySec_ = Clamp (rt60, 0.3f, 30.0f);
    UpdateGains();
}

void SpaceReverb::SetPreDelayMs (float ms) noexcept
{
    const float samples = Clamp (ms, 0.0f, kMaxPreDelayMs) * sampleRate_ * 0.001f;
    preDelay_ = std::max (1u, static_cast<uint32_t> (samples));
}

void SpaceReverb::SetDampingHz (float hz) noexcept
{
    dampingHz_ = Clamp (hz, 200.0f, 0.45f * sampleRate_);
    dampCoeff_ = std::exp (-2.0f * kPi * dampingHz_ / sampleRate_);
}

void SpaceReverb::SetInputFilters (float highPassHz, float lowPassHz) noexcept
{
    hpL_ = hpR_ = Biquad::Highpass (highPassHz, sampleRate_);
    lpL_ = lpR_ = Biquad::Lowpass (lowPassHz, sampleRate_);
}

void SpaceReverb::UpdateGains() noexcept
{
    // Each pass through line i must lose 60 dB over rt60 seconds.
    for (int i = 0; i < kLines; ++i)
        gains_[i] = std::pow (10.0f, -3.0f * lengths_[i] / (decaySec_ * sampleRate_));
}

void SpaceReverb::Process (const float* inL, const float* inR, float* outL, float* outR, int numFrames) noexcept
{
    float y[kLines];
    float f[kLines];

    for (int n = 0; n < numFrames; ++n)
    {
        // Input conditioning and pre-delay.
        preDelayL_.Push (lpL_.Process (hpL_.Process (inL[n])));
        preDelayR_.Push (lpR_.Process (hpR_.Process (inR[n])));
        float xl = preDelayL_.Read (preDelay_);
        float xr = preDelayR_.Read (preDelay_);

        for (int d = 0; d < kDiffusers; ++d)
        {
            xl = diffL_[d].Process (xl);
            xr = diffR_[d].Process (xr);
        }

        // Read the (slowly modulated) lines, damp, scale by the decay gain.
        for (int i = 0; i < kLines; ++i)
        {
            const float c = lfoCos_[i];
            const float s = lfoSin_[i];
            lfoCos_[i] = c * lfoRotCos_[i] - s * lfoRotSin_[i];
            lfoSin_[i] = s * lfoRotCos_[i] + c * lfoRotSin_[i];

            y[i] = lines_[i].ReadFrac (lengths_[i] + modDepth_ * (1.0f + s));
            damp_[i] = y[i] + dampCoeff_ * (damp_[i] - y[i]);
            f[i] = damp_[i] * gains_[i];
        }

        Hadamard8 (f);

        for (int i = 0; i < kLines; ++i)
            lines_[i].Push (f[i] + ((i & 1) == 0 ? xl : xr) * kInjectGain);

        outL[n] = kOutputGain * 0.5f * (y[0] - y[2] + y[4] - y[6]);
        outR[n] = kOutputGain * 0.5f * (y[1] - y[3] + y[5] - y[7]);
    }

    // Keep the quadrature oscillators on the unit circle (float drift).
    for (int i = 0; i < kLines; ++i)
    {
        const float norm = 1.0f / std::sqrt (lfoCos_[i] * lfoCos_[i] + lfoSin_[i] * lfoSin_[i]);
        lfoCos_[i] *= norm;
        lfoSin_[i] *= norm;
    }
}

} // namespace overgrow
