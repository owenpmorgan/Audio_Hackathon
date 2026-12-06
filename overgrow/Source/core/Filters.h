#pragma once

#include "DspMath.h"

#include <cmath>

namespace overgrow
{

/** Direct-form-II-transposed biquad with RBJ cookbook designs. Portable, no allocation. */
struct Biquad
{
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    float z1 = 0.0f, z2 = 0.0f;

    inline float Process (float x) noexcept
    {
        const float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }

    void Reset() noexcept { z1 = z2 = 0.0f; }

    static Biquad Lowpass (float cutoffHz, float sampleRate, float q = 0.7071f) noexcept
    {
        const float w0 = 2.0f * kPi * Clamp (cutoffHz, 10.0f, 0.49f * sampleRate) / sampleRate;
        const float cw = std::cos (w0);
        const float alpha = std::sin (w0) / (2.0f * q);
        const float a0 = 1.0f + alpha;

        Biquad f;
        f.b0 = (1.0f - cw) * 0.5f / a0;
        f.b1 = (1.0f - cw) / a0;
        f.b2 = f.b0;
        f.a1 = -2.0f * cw / a0;
        f.a2 = (1.0f - alpha) / a0;
        return f;
    }

    static Biquad Highpass (float cutoffHz, float sampleRate, float q = 0.7071f) noexcept
    {
        const float w0 = 2.0f * kPi * Clamp (cutoffHz, 10.0f, 0.49f * sampleRate) / sampleRate;
        const float cw = std::cos (w0);
        const float alpha = std::sin (w0) / (2.0f * q);
        const float a0 = 1.0f + alpha;

        Biquad f;
        f.b0 = (1.0f + cw) * 0.5f / a0;
        f.b1 = -(1.0f + cw) / a0;
        f.b2 = f.b0;
        f.a1 = -2.0f * cw / a0;
        f.a2 = (1.0f - alpha) / a0;
        return f;
    }

    /** Band-pass with 0 dB gain at the centre. */
    static Biquad Bandpass (float centreHz, float sampleRate, float q) noexcept
    {
        const float w0 = 2.0f * kPi * Clamp (centreHz, 10.0f, 0.49f * sampleRate) / sampleRate;
        const float cw = std::cos (w0);
        const float alpha = std::sin (w0) / (2.0f * q);
        const float a0 = 1.0f + alpha;

        Biquad f;
        f.b0 = alpha / a0;
        f.b1 = 0.0f;
        f.b2 = -alpha / a0;
        f.a1 = -2.0f * cw / a0;
        f.a2 = (1.0f - alpha) / a0;
        return f;
    }

    /** Peaking EQ: `gainDb` at `centreHz`, 0 dB elsewhere. */
    static Biquad Peak (float centreHz, float sampleRate, float q, float gainDb) noexcept
    {
        const float A = std::pow (10.0f, gainDb / 40.0f);
        const float w0 = 2.0f * kPi * Clamp (centreHz, 10.0f, 0.49f * sampleRate) / sampleRate;
        const float cw = std::cos (w0);
        const float alpha = std::sin (w0) / (2.0f * q);
        const float a0 = 1.0f + alpha / A;

        Biquad f;
        f.b0 = (1.0f + alpha * A) / a0;
        f.b1 = -2.0f * cw / a0;
        f.b2 = (1.0f - alpha * A) / a0;
        f.a1 = f.b1;
        f.a2 = (1.0f - alpha / A) / a0;
        return f;
    }

    /** Low shelf (slope 1): `gainDb` below `cornerHz`. */
    static Biquad LowShelf (float cornerHz, float sampleRate, float gainDb) noexcept
    {
        const float A = std::pow (10.0f, gainDb / 40.0f);
        const float w0 = 2.0f * kPi * Clamp (cornerHz, 10.0f, 0.49f * sampleRate) / sampleRate;
        const float cw = std::cos (w0);
        const float beta = 2.0f * std::sqrt (A) * std::sin (w0) / 2.0f * 1.41421356f;
        const float a0 = (A + 1.0f) + (A - 1.0f) * cw + beta;

        Biquad f;
        f.b0 = A * ((A + 1.0f) - (A - 1.0f) * cw + beta) / a0;
        f.b1 = 2.0f * A * ((A - 1.0f) - (A + 1.0f) * cw) / a0;
        f.b2 = A * ((A + 1.0f) - (A - 1.0f) * cw - beta) / a0;
        f.a1 = -2.0f * ((A - 1.0f) + (A + 1.0f) * cw) / a0;
        f.a2 = ((A + 1.0f) + (A - 1.0f) * cw - beta) / a0;
        return f;
    }

    /** High shelf (slope 1): `gainDb` above `cornerHz`. */
    static Biquad HighShelf (float cornerHz, float sampleRate, float gainDb) noexcept
    {
        const float A = std::pow (10.0f, gainDb / 40.0f);
        const float w0 = 2.0f * kPi * Clamp (cornerHz, 10.0f, 0.49f * sampleRate) / sampleRate;
        const float cw = std::cos (w0);
        const float beta = 2.0f * std::sqrt (A) * std::sin (w0) / 2.0f * 1.41421356f;
        const float a0 = (A + 1.0f) - (A - 1.0f) * cw + beta;

        Biquad f;
        f.b0 = A * ((A + 1.0f) + (A - 1.0f) * cw + beta) / a0;
        f.b1 = -2.0f * A * ((A - 1.0f) + (A + 1.0f) * cw) / a0;
        f.b2 = A * ((A + 1.0f) + (A - 1.0f) * cw - beta) / a0;
        f.a1 = 2.0f * ((A - 1.0f) - (A + 1.0f) * cw) / a0;
        f.a2 = ((A + 1.0f) - (A - 1.0f) * cw - beta) / a0;
        return f;
    }

    /** Takes another filter's coefficients and keeps this one's state (for smooth retuning). */
    void SetCoefficients (const Biquad& other) noexcept
    {
        b0 = other.b0;
        b1 = other.b1;
        b2 = other.b2;
        a1 = other.a1;
        a2 = other.a2;
    }
};

} // namespace overgrow
