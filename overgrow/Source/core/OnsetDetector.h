#pragma once

#include <cstdint>

namespace overgrow
{

/**
    Detects note onsets from an amplitude envelope.

    The detector keeps a slow reference of the incoming envelope. An onset is
    flagged when the envelope

      - is above an absolute threshold (the "sensitivity" gate), and
      - jumps at least `riseDb` above the slow reference, and
      - the detector is re-armed (envelope settled back near the reference), and
      - at least `minIntervalMs` passed since the previous onset.

    After a candidate is found, the detector measures the envelope peak over a
    short window and reports it as the onset strength, so velocity reflects how
    hard the note was played rather than where the threshold was crossed.

    Portable: no allocation, no dependencies.
*/
class OnsetDetector
{
public:
    void Init (float sampleRate) noexcept;
    void Reset() noexcept;

    void SetThresholdDb (float db) noexcept;
    void SetRiseDb (float db) noexcept;
    void SetMinIntervalMs (float ms) noexcept;

    /** Feed one envelope sample. Returns true on the sample at which an onset is
        confirmed and writes the measured peak envelope into `strength`. */
    inline bool Process (float env, float& strength) noexcept
    {
        bool fired = false;

        if (holdoff_ > 0)
            --holdoff_;

        if (measuring_ > 0)
        {
            if (env > peak_)
                peak_ = env;

            if (--measuring_ == 0)
            {
                strength = peak_;
                fired = true;
            }
        }
        else if (armed_)
        {
            if (holdoff_ == 0 && env > threshold_ && env > reference_ * riseRatio_)
            {
                armed_ = false;
                peak_ = env;
                measuring_ = peakWindow_;
                holdoff_ = minInterval_;
            }
        }
        else if (env < reference_ * rearmRatio_ || env < threshold_)
        {
            armed_ = true;
        }

        reference_ = env + referenceCoeff_ * (reference_ - env);
        return fired;
    }

private:
    void UpdateDerived() noexcept;

    float sampleRate_ = 48000.0f;
    float thresholdDb_ = -45.0f;
    float riseDb_ = 3.0f;
    float minIntervalMs_ = 70.0f;
    float referenceMs_ = 60.0f;
    float peakWindowMs_ = 10.0f;
    float rearmDb_ = 1.0f;

    float threshold_ = 0.0f;
    float riseRatio_ = 1.0f;
    float rearmRatio_ = 1.0f;
    float referenceCoeff_ = 0.0f;
    int32_t minInterval_ = 0;
    int32_t peakWindow_ = 1;

    float reference_ = 0.0f;
    float peak_ = 0.0f;
    int32_t holdoff_ = 0;
    int32_t measuring_ = 0;
    bool armed_ = true;
};

} // namespace overgrow
