#pragma once

#include "DspMath.h"
#include "Filters.h"

#include <cstdint>
#include <vector>

namespace overgrow
{

/**
    Soft, dark hall for the texture bus: an 8-line feedback delay network.

        in -> high/low-pass -> pre-delay -> 4 allpass diffusers (per side)
           -> 8 modulated delay lines, damped, Hadamard feedback -> out

    Compared with a Freeverb-style comb bank it has no metallic ring: the
    lines are long and mutually prime, slowly modulated, and mixed by an
    orthogonal matrix, so the tail is smooth and diffuse. The input band-pass
    keeps the low end and the pick click out of the tail.

    Wet only. Init() allocates; Process() is realtime-safe.
*/
class SpaceReverb
{
public:
    static constexpr int kLines = 8;
    static constexpr int kDiffusers = 4;

    void Init (float sampleRate);
    void Reset() noexcept;

    void SetDecaySec (float rt60) noexcept;
    void SetPreDelayMs (float ms) noexcept;
    void SetDampingHz (float hz) noexcept;
    void SetInputFilters (float highPassHz, float lowPassHz) noexcept;

    /** Writes (overwrites) the wet signal. Inputs and outputs must not alias. */
    void Process (const float* inL, const float* inR, float* outL, float* outR, int numFrames) noexcept;

    float DecaySec() const noexcept { return decaySec_; }

private:
    struct Delay
    {
        std::vector<float> buffer;
        uint32_t mask = 0;
        uint32_t write = 0;

        void Allocate (float maxSamples);
        void Clear() noexcept;
        void Push (float x) noexcept
        {
            buffer[write] = x;
            write = (write + 1) & mask;
        }
        /** delay >= 1 sample: 1 = most recent. */
        float Read (uint32_t delay) const noexcept { return buffer[(write - delay) & mask]; }
        float ReadFrac (float delay) const noexcept
        {
            const auto whole = static_cast<uint32_t> (delay);
            const float frac = delay - static_cast<float> (whole);
            const float a = buffer[(write - whole) & mask];
            const float b = buffer[(write - whole - 1) & mask];
            return a + frac * (b - a);
        }
    };

    struct Allpass
    {
        Delay delay;
        uint32_t length = 1;
        float gain = 0.6f;

        float Process (float x) noexcept
        {
            const float delayed = delay.Read (length);
            const float v = x + gain * delayed;
            delay.Push (v);
            return delayed - gain * v;
        }
    };

    void UpdateGains() noexcept;

    float sampleRate_ = 48000.0f;
    float decaySec_ = 4.0f;
    float dampingHz_ = 4200.0f;

    Biquad hpL_, hpR_, lpL_, lpR_;
    Delay preDelayL_, preDelayR_;
    uint32_t preDelay_ = 1;
    Allpass diffL_[kDiffusers], diffR_[kDiffusers];

    Delay lines_[kLines];
    float lengths_[kLines] {};
    float gains_[kLines] {};
    float damp_[kLines] {};
    float dampCoeff_ = 0.5f;

    // Quadrature LFOs (one per line) for slow delay modulation.
    float lfoCos_[kLines] {}, lfoSin_[kLines] {};
    float lfoRotCos_[kLines] {}, lfoRotSin_[kLines] {};
    float modDepth_ = 0.0f;
};

} // namespace overgrow
