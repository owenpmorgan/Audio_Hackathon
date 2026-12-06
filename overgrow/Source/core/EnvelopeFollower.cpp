#include "EnvelopeFollower.h"

#include "DspMath.h"

namespace overgrow
{

void EnvelopeFollower::Init (float sampleRate) noexcept
{
    sampleRate_ = sampleRate > 0.0f ? sampleRate : 48000.0f;
    env_ = 0.0f;
    UpdateCoefficients();
}

void EnvelopeFollower::SetAttackMs (float ms) noexcept
{
    if (ms != attackMs_)
    {
        attackMs_ = ms;
        UpdateCoefficients();
    }
}

void EnvelopeFollower::SetReleaseMs (float ms) noexcept
{
    if (ms != releaseMs_)
    {
        releaseMs_ = ms;
        UpdateCoefficients();
    }
}

void EnvelopeFollower::Process (const float* input, float* envelopeOut, int numFrames) noexcept
{
    for (int i = 0; i < numFrames; ++i)
        envelopeOut[i] = Process (input[i]);
}

void EnvelopeFollower::UpdateCoefficients() noexcept
{
    attackCoeff_ = OnePoleCoeff (attackMs_, sampleRate_);
    releaseCoeff_ = OnePoleCoeff (releaseMs_, sampleRate_);
}

} // namespace overgrow
