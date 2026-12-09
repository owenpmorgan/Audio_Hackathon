#pragma once

#include <cmath>
#include <cstdint>

namespace overgrow
{

constexpr float kPi = 3.14159265358979323846f;
constexpr float kHalfPi = 1.57079632679489661923f;

inline float Clamp (float x, float lo, float hi) noexcept { return x < lo ? lo : (x > hi ? hi : x); }
inline float Clamp01 (float x) noexcept { return Clamp (x, 0.0f, 1.0f); }

inline float DbToGain (float db) noexcept { return std::pow (10.0f, db * 0.05f); }

inline float GainToDb (float gain, float floorDb = -120.0f) noexcept
{
    const float floorGain = DbToGain (floorDb);
    return gain > floorGain ? 20.0f * std::log10 (gain) : floorDb;
}

/** One-pole smoothing coefficient for a time constant in milliseconds. */
inline float OnePoleCoeff (float timeMs, float sampleRate) noexcept
{
    const float samples = timeMs * 0.001f * sampleRate;
    return samples <= 1.0f ? 0.0f : std::exp (-1.0f / samples);
}

/** sin(x) for x in [0, pi/2]; 7th-order Taylor, max error ~1.6e-4. Cheap on MCUs without an FPU sin. */
inline float SinQuarter (float x) noexcept
{
    const float x2 = x * x;
    return x * (1.0f - x2 * (1.0f / 6.0f - x2 * (1.0f / 120.0f - x2 * (1.0f / 5040.0f))));
}

/** Equal-power crossfade gains for t in [0, 1]: fadeOut = cos(t*pi/2), fadeIn = sin(t*pi/2). */
inline void EqualPowerGains (float t, float& fadeOut, float& fadeIn) noexcept
{
    t = Clamp01 (t);
    fadeIn = SinQuarter (t * kHalfPi);
    fadeOut = SinQuarter ((1.0f - t) * kHalfPi);
}

/** Small, fast, deterministic PRNG (xorshift32). Not for cryptography. */
class Rng
{
public:
    explicit Rng (uint32_t seed = 0x9E3779B9u) noexcept { Seed (seed); }

    void Seed (uint32_t seed) noexcept { state_ = seed != 0 ? seed : 0x9E3779B9u; }

    uint32_t NextU32() noexcept
    {
        uint32_t x = state_;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        return state_ = x;
    }

    /** Uniform in [0, 1). */
    float Next01() noexcept { return static_cast<float> (NextU32() >> 8) * (1.0f / 16777216.0f); }

    /** Uniform in [-1, 1). */
    float NextBipolar() noexcept { return Next01() * 2.0f - 1.0f; }

    /** Uniform integer in [0, n). n must be > 0. */
    uint32_t NextInt (uint32_t n) noexcept { return static_cast<uint32_t> ((static_cast<uint64_t> (NextU32()) * n) >> 32); }

private:
    uint32_t state_ = 0x9E3779B9u;
};

} // namespace overgrow
