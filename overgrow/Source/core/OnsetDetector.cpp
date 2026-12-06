#include "OnsetDetector.h"

#include "DspMath.h"

namespace overgrow
{

void OnsetDetector::Init (float sampleRate) noexcept
{
    sampleRate_ = sampleRate > 0.0f ? sampleRate : 48000.0f;
    UpdateDerived();
    Reset();
}

void OnsetDetector::Reset() noexcept
{
    reference_ = 0.0f;
    peak_ = 0.0f;
    holdoff_ = 0;
    measuring_ = 0;
    armed_ = true;
}

void OnsetDetector::SetThresholdDb (float db) noexcept
{
    if (db != thresholdDb_)
    {
        thresholdDb_ = db;
        UpdateDerived();
    }
}

void OnsetDetector::SetRiseDb (float db) noexcept
{
    if (db != riseDb_)
    {
        riseDb_ = db;
        UpdateDerived();
    }
}

void OnsetDetector::SetMinIntervalMs (float ms) noexcept
{
    if (ms != minIntervalMs_)
    {
        minIntervalMs_ = ms;
        UpdateDerived();
    }
}

void OnsetDetector::UpdateDerived() noexcept
{
    threshold_ = DbToGain (thresholdDb_);
    riseRatio_ = DbToGain (riseDb_);
    rearmRatio_ = DbToGain (rearmDb_);
    referenceCoeff_ = OnePoleCoeff (referenceMs_, sampleRate_);
    minInterval_ = static_cast<int32_t> (minIntervalMs_ * 0.001f * sampleRate_);

    const int32_t window = static_cast<int32_t> (peakWindowMs_ * 0.001f * sampleRate_);
    peakWindow_ = window > 1 ? window : 1;
}

} // namespace overgrow
