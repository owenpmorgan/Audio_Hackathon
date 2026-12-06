#pragma once

namespace overgrow
{

/**
    Peak envelope follower with separate attack and release smoothing.

        env += (|x| - env) * (1 - coeff),   coeff = attack or release

    Portable: no allocation, no dependencies.
*/
class EnvelopeFollower
{
public:
    void Init (float sampleRate) noexcept;
    void SetAttackMs (float ms) noexcept;
    void SetReleaseMs (float ms) noexcept;
    void Reset (float value = 0.0f) noexcept { env_ = value; }

    inline float Process (float x) noexcept
    {
        const float rect = x < 0.0f ? -x : x;
        const float coeff = rect > env_ ? attackCoeff_ : releaseCoeff_;
        env_ = rect + coeff * (env_ - rect);

        if (env_ < 1.0e-12f) // keep denormals out without relying on FTZ
            env_ = 0.0f;

        return env_;
    }

    void Process (const float* input, float* envelopeOut, int numFrames) noexcept;

    float Value() const noexcept { return env_; }

private:
    void UpdateCoefficients() noexcept;

    float sampleRate_ = 48000.0f;
    float attackMs_ = 3.0f;
    float releaseMs_ = 300.0f;
    float attackCoeff_ = 0.0f;
    float releaseCoeff_ = 0.0f;
    float env_ = 0.0f;
};

} // namespace overgrow
