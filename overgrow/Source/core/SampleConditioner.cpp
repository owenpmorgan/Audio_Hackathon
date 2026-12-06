#include "SampleConditioner.h"

#include "DspMath.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace overgrow
{
namespace
{

struct Biquad
{
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    float z1 = 0, z2 = 0;

    float Process (float x) noexcept
    {
        const float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

// RBJ cookbook low-pass.
Biquad MakeLowpass (float cutoffHz, float sampleRate, float q)
{
    const float w0 = 2.0f * kPi * cutoffHz / sampleRate;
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

// 4-point, 3rd-order Hermite resampler. `step` = source frames per output frame.
std::vector<float> ResampleHermite (const std::vector<float>& in, double step)
{
    const auto n = static_cast<int64_t> (in.size());
    const auto outLen = static_cast<int64_t> (std::floor (static_cast<double> (n - 1) / step)) + 1;
    std::vector<float> out (static_cast<size_t> (std::max<int64_t> (outLen, 0)));

    auto at = [&] (int64_t i) { return in[static_cast<size_t> (std::clamp<int64_t> (i, 0, n - 1))]; };

    for (int64_t i = 0; i < outLen; ++i)
    {
        const double pos = static_cast<double> (i) * step;
        const auto idx = static_cast<int64_t> (pos);
        const auto t = static_cast<float> (pos - static_cast<double> (idx));

        const float xm1 = at (idx - 1), x0 = at (idx), x1 = at (idx + 1), x2 = at (idx + 2);
        const float c1 = 0.5f * (x1 - xm1);
        const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
        const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
        out[static_cast<size_t> (i)] = ((c3 * t + c2) * t + c1) * t + x0;
    }

    return out;
}

void Fail (const char** error, const char* message)
{
    if (error != nullptr)
        *error = message;
}

} // namespace

std::unique_ptr<Sample> ConditionSound (const float* const* channels,
                                        int numChannels,
                                        int64_t numFrames,
                                        float sourceSampleRate,
                                        const ConditionSettings& settings,
                                        const char** error)
{
    const int nch = std::min (numChannels, 2);
    if (channels == nullptr || nch < 1 || numFrames < 2 || sourceSampleRate <= 0.0f || settings.targetSampleRate <= 0.0f)
    {
        Fail (error, "empty or invalid audio");
        return nullptr;
    }

    // --- Peak -------------------------------------------------------------
    float peak = 0.0f;
    for (int c = 0; c < nch; ++c)
        for (int64_t i = 0; i < numFrames; ++i)
            peak = std::max (peak, std::fabs (channels[c][i]));

    if (peak < DbToGain (-100.0f))
    {
        Fail (error, "silent");
        return nullptr;
    }

    // --- Trim leading / trailing silence -----------------------------------
    const float threshold = std::max (peak * DbToGain (settings.trimThresholdDb), DbToGain (settings.trimFloorDb));

    auto frameIsAudible = [&] (int64_t i)
    {
        for (int c = 0; c < nch; ++c)
            if (std::fabs (channels[c][i]) > threshold)
                return true;
        return false;
    };

    int64_t first = 0;
    while (first < numFrames && ! frameIsAudible (first))
        ++first;

    int64_t last = numFrames - 1;
    while (last > first && ! frameIsAudible (last))
        --last;

    const auto preRoll = static_cast<int64_t> (settings.trimPreRollMs * 0.001f * sourceSampleRate);
    const auto tail = static_cast<int64_t> (settings.trimTailMs * 0.001f * sourceSampleRate);
    const int64_t start = std::max<int64_t> (0, first - preRoll);
    int64_t end = std::min<int64_t> (numFrames, last + 1 + tail);

    // --- Truncate overly long material --------------------------------------
    const auto maxSourceFrames = static_cast<int64_t> (settings.maxSeconds * sourceSampleRate);
    bool truncated = false;
    if (end - start > maxSourceFrames)
    {
        end = start + maxSourceFrames;
        truncated = true;
    }

    std::vector<float> work[2];
    for (int c = 0; c < nch; ++c)
        work[c].assign (channels[c] + start, channels[c] + end);

    // --- Resample to the engine rate ----------------------------------------
    const double step = static_cast<double> (sourceSampleRate) / static_cast<double> (settings.targetSampleRate);
    if (std::fabs (step - 1.0) > 1.0e-6)
    {
        for (int c = 0; c < nch; ++c)
        {
            if (step > 1.0) // downsampling: band-limit first (4th-order Butterworth)
            {
                const float cutoff = 0.45f * settings.targetSampleRate;
                Biquad a = MakeLowpass (cutoff, sourceSampleRate, 0.5412f);
                Biquad b = MakeLowpass (cutoff, sourceSampleRate, 1.3066f);
                for (auto& x : work[c])
                    x = b.Process (a.Process (x));
            }
            work[c] = ResampleHermite (work[c], step);
        }
    }

    const float rate = settings.targetSampleRate;
    auto length = static_cast<int64_t> (work[0].size());

    const float minSeconds = settings.pool == PoolId::Beds ? std::max (settings.minSeconds, 0.5f) : settings.minSeconds;
    if (length < static_cast<int64_t> (minSeconds * rate) || length < 4)
    {
        Fail (error, "too short after trimming");
        return nullptr;
    }

    if (settings.pool == PoolId::Beds)
    {
        // --- Make the bed loop seamlessly: crossfade the tail into the head -----
        const int64_t xf = std::min (static_cast<int64_t> (settings.bedLoopCrossfadeSec * rate), length / 4);
        const int64_t newLength = length - xf;

        for (int c = 0; c < nch; ++c)
        {
            auto& x = work[c];
            for (int64_t i = 0; i < xf; ++i)
            {
                float fadeOut, fadeIn;
                EqualPowerGains ((static_cast<float> (i) + 0.5f) / static_cast<float> (xf), fadeOut, fadeIn);
                x[static_cast<size_t> (i)] = x[static_cast<size_t> (i)] * fadeIn + x[static_cast<size_t> (newLength + i)] * fadeOut;
            }
            x.resize (static_cast<size_t> (newLength));
        }
        length = newLength;

        // --- Loudness normalisation with a peak ceiling --------------------------
        double sumSquares = 0.0;
        float bedPeak = 0.0f;
        for (int c = 0; c < nch; ++c)
            for (float v : work[c])
            {
                sumSquares += static_cast<double> (v) * v;
                bedPeak = std::max (bedPeak, std::fabs (v));
            }

        const auto rms = static_cast<float> (std::sqrt (sumSquares / static_cast<double> (length * nch)));
        float gain = DbToGain (settings.bedRmsDb) / std::max (rms, 1.0e-9f);
        gain = std::min (gain, DbToGain (settings.bedPeakCeilingDb) / std::max (bedPeak, 1.0e-9f));

        for (int c = 0; c < nch; ++c)
            for (auto& v : work[c])
                v *= gain;
    }
    else
    {
        // --- Peak normalisation ---------------------------------------------------
        float shotPeak = 0.0f;
        for (int c = 0; c < nch; ++c)
            for (float v : work[c])
                shotPeak = std::max (shotPeak, std::fabs (v));

        const float gain = DbToGain (settings.oneShotPeakDb) / std::max (shotPeak, 1.0e-9f);

        // --- Edge fades: tiny fade-in, short fade-out (longer if truncated) ---------
        const auto fadeIn = std::min<int64_t> (static_cast<int64_t> (0.0005f * rate) + 1, length / 2);
        const auto fadeOutWanted = static_cast<int64_t> ((truncated ? 0.3f : 0.005f) * rate) + 1;
        const auto fadeOut = std::min<int64_t> (fadeOutWanted, length / 2);

        for (int c = 0; c < nch; ++c)
        {
            auto& x = work[c];
            for (int64_t i = 0; i < length; ++i)
            {
                float g = gain;
                if (i < fadeIn)
                    g *= static_cast<float> (i) / static_cast<float> (fadeIn);
                const int64_t fromEnd = length - 1 - i;
                if (fromEnd < fadeOut)
                    g *= static_cast<float> (fromEnd) / static_cast<float> (fadeOut);
                x[static_cast<size_t> (i)] *= g;
            }
        }
    }

    // --- Pack into a Sample ---------------------------------------------------------
    auto sample = std::make_unique<Sample>();
    sample->numFrames = static_cast<uint32_t> (length);
    sample->numChannels = static_cast<uint32_t> (nch);
    sample->sampleRate = rate;
    sample->pool = settings.pool;
    sample->data.resize (static_cast<size_t> (length) * static_cast<size_t> (nch));

    for (int c = 0; c < nch; ++c)
        std::copy (work[c].begin(), work[c].end(), sample->data.begin() + static_cast<std::ptrdiff_t> (c) * length);

    return sample;
}

} // namespace overgrow
