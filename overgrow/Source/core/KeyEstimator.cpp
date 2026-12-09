#include "KeyEstimator.h"

#include <algorithm>
#include <cmath>

namespace overgrow
{
namespace
{
constexpr float kMajorProfile[12] = { 6.35f, 2.23f, 3.48f, 2.33f, 4.38f, 4.09f, 2.52f, 5.19f, 2.39f, 3.66f, 2.29f, 2.88f };
constexpr float kMinorProfile[12] = { 6.33f, 2.68f, 3.52f, 5.38f, 2.60f, 3.53f, 2.54f, 4.75f, 3.98f, 2.69f, 3.34f, 3.17f };
constexpr int kScales[2][7] = { { 0, 2, 4, 5, 7, 9, 11 }, { 0, 2, 3, 5, 7, 8, 10 } };
constexpr float kForgetSec = 20.0f;
constexpr float kMinEvidence = 3.0f;     // about four clear notes before we trust it
constexpr float kOutOfScalePenalty = 3.0f; // a key whose scale misses notes you play is unlikely
constexpr float kSwitchMargin = 0.08f;   // hysteresis between keys

float Correlation (const float* x, const float* profile, int rotation) noexcept
{
    float mx = 0.0f, mp = 0.0f;
    for (int i = 0; i < 12; ++i)
    {
        mx += x[i];
        mp += profile[i];
    }
    mx /= 12.0f;
    mp /= 12.0f;

    float sxy = 0.0f, sxx = 0.0f, spp = 0.0f;
    for (int i = 0; i < 12; ++i)
    {
        const float a = x[(i + rotation) % 12] - mx;
        const float b = profile[i] - mp;
        sxy += a * b;
        sxx += a * a;
        spp += b * b;
    }
    return sxx > 0.0f && spp > 0.0f ? sxy / std::sqrt (sxx * spp) : 0.0f;
}
/** Profile correlation, minus a penalty for the share of the histogram outside the key's scale. */
float KeyScore (const float* histogram, int root, bool minor) noexcept
{
    float total = 0.0f, outside = 0.0f;
    for (int pc = 0; pc < 12; ++pc)
    {
        total += histogram[pc];
        const int rel = (pc - root + 12) % 12;
        bool inScale = false;
        for (int d = 0; d < 7; ++d)
            inScale = inScale || kScales[minor ? 1 : 0][d] == rel;
        if (! inScale)
            outside += histogram[pc];
    }
    const float penalty = total > 0.0f ? kOutOfScalePenalty * outside / total : 0.0f;
    return Correlation (histogram, minor ? kMinorProfile : kMajorProfile, root) - penalty;
}

} // namespace

void KeyEstimator::Reset() noexcept
{
    std::fill (histogram_, histogram_ + 12, 0.0f);
    evidence_ = 0.0f;
    known_ = false;
    root_ = 0;
    minor_ = false;
    confidence_ = 0.0f;
}

void KeyEstimator::AddNote (float midi, float weight) noexcept
{
    if (weight <= 0.0f || ! (midi > 0.0f))
        return;
    const int pc = ((static_cast<int> (std::lround (midi)) % 12) + 12) % 12;
    histogram_[pc] += weight;
    evidence_ += weight;
}

void KeyEstimator::AddChroma (const float* chroma, float weight) noexcept
{
    float total = 0.0f;
    for (int i = 0; i < 12; ++i)
        total += std::max (0.0f, chroma[i]);
    if (total <= 0.0f || weight <= 0.0f)
        return;
    for (int i = 0; i < 12; ++i)
        histogram_[i] += weight * std::max (0.0f, chroma[i]) / total;
    evidence_ += weight;
}

void KeyEstimator::Update (float seconds) noexcept
{
    const float keep = std::exp (-std::max (0.0f, seconds) / kForgetSec);
    for (float& h : histogram_)
        h *= keep;
    evidence_ *= keep;

    if (evidence_ < kMinEvidence)
    {
        known_ = false;
        return;
    }

    float best = -1.0e9f;
    int bestRoot = 0;
    bool bestMinor = false;
    for (int mode = 0; mode < 2; ++mode)
        for (int root = 0; root < 12; ++root)
        {
            const float score = KeyScore (histogram_, root, mode == 1);
            if (score > best)
            {
                best = score;
                bestRoot = root;
                bestMinor = mode == 1;
            }
        }

    // Hysteresis: keep the current key unless the new one is clearly better.
    if (known_ && (bestRoot != root_ || bestMinor != minor_))
    {
        const float current = KeyScore (histogram_, root_, minor_);
        if (best - current < kSwitchMargin)
        {
            confidence_ = current;
            return;
        }
    }

    known_ = best > 0.3f;
    root_ = bestRoot;
    minor_ = bestMinor;
    confidence_ = best;
}

bool KeyEstimator::InScale (int pitchClass) const noexcept
{
    return Degree (pitchClass) >= 0;
}

int KeyEstimator::Degree (int pitchClass) const noexcept
{
    const int rel = (((pitchClass - root_) % 12) + 12) % 12;
    const int* scale = kScales[minor_ ? 1 : 0];
    for (int d = 0; d < 7; ++d)
        if (scale[d] == rel)
            return d;
    return -1;
}

float KeyEstimator::TuningRatio (float hz, int root, bool minor) noexcept
{
    if (! (hz > 0.0f) || root < 0 || root > 11)
        return 1.0f;

    const int* scale = kScales[minor ? 1 : 0];
    const float note = 69.0f + 12.0f * std::log2 (hz / 440.0f);
    const float octaveBase = static_cast<float> (root) + 12.0f * std::floor ((note - static_cast<float> (root)) / 12.0f);
    float best = 1.0e9f;
    for (const float octave : { -12.0f, 0.0f, 12.0f })
        for (int d = 0; d < 7; ++d)
        {
            const float move = octaveBase + octave + static_cast<float> (scale[d]) - note;
            if (std::fabs (move) < std::fabs (best))
                best = move;
        }
    return std::exp2 (best / 12.0f);
}

} // namespace overgrow
