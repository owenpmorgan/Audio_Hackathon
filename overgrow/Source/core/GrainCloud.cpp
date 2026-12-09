#include "GrainCloud.h"

#include <algorithm>
#include <cmath>

namespace overgrow
{
namespace
{
constexpr float kMinGrainSec = 0.07f;
constexpr float kMaxGrainSec = 0.22f;
constexpr float kReverseChance = 0.35f;
constexpr float kMaxPan = 0.8f;
} // namespace

void GrainCloud::Init (float sampleRate, float maxLookbackSec, uint32_t seed)
{
    sampleRate_ = sampleRate > 0.0f ? sampleRate : 48000.0f;
    rng_.Seed (seed);
    maxLookback_ = static_cast<uint32_t> (std::max (0.3f, maxLookbackSec) * sampleRate_);

    // Oldest read: maxLookback behind the head at spawn time, plus the grain's own
    // duration during which the head keeps moving.
    const uint64_t needed = static_cast<uint64_t> (maxLookback_) + static_cast<uint64_t> (kMaxGrainSec * sampleRate_) + 4096ull;
    uint64_t size = 1;
    while (size < needed)
        size <<= 1;
    ring_.assign (static_cast<size_t> (size), 0.0f);
    mask_ = static_cast<uint32_t> (size - 1);

    hpL_ = hpR_ = Biquad::Highpass (250.0f, sampleRate_);
    lpL_ = lpR_ = Biquad::Lowpass (6500.0f, sampleRate_);
    tailLength_ = static_cast<uint32_t> (0.05f * sampleRate_) + 1;
    Reset();
}

void GrainCloud::Reset() noexcept
{
    std::fill (ring_.begin(), ring_.end(), 0.0f);
    written_ = 0;
    for (auto& g : grains_)
        g.active = false;
    phase_ = 0.0;
    nextSpawn_ = 0.0;
    tail_ = 0;
    hpL_.Reset();
    hpR_.Reset();
    lpL_.Reset();
    lpR_.Reset();
}

void GrainCloud::Spawn() noexcept
{
    Grain* slot = nullptr;
    for (auto& g : grains_)
        if (! g.active)
        {
            slot = &g;
            break;
        }
    if (slot == nullptr)
        return;

    const float r = rng_.Next01();
    // Octaves only: an octave of a note in the key is always in the key. (A fifth
    // up is not: above the 7th degree of a major scale it lands outside it.)
    const double ratio = r < 0.55f ? 2.0 : (r < 0.85f ? 1.0 : 0.5);
    const auto length = static_cast<uint32_t> ((kMinGrainSec + (kMaxGrainSec - kMinGrainSec) * rng_.Next01()) * sampleRate_);
    const double span = ratio * static_cast<double> (length); // input samples the grain reads

    const double minBack = span + 64.0;
    const auto maxBack = static_cast<double> (maxLookback_);
    if (minBack >= maxBack || static_cast<double> (written_) < maxBack + span)
        return; // not enough history yet

    // Random start position within the lookback window. Forward grains start at
    // least `span` behind the head, so they can never overtake it.
    const double back = minBack + static_cast<double> (rng_.Next01()) * (maxBack - minBack);
    const bool reverse = rng_.Next01() < kReverseChance;
    const double start = static_cast<double> (written_) - back;

    Grain& g = *slot;
    g.active = true;
    g.length = std::max (2u, length);
    g.age = 0;
    g.step = reverse ? -ratio : ratio;
    g.position = reverse ? start + span : start;

    const float amp = gain_ * (0.5f + 0.5f * rng_.Next01());
    const float pan = rng_.NextBipolar() * kMaxPan;
    const float angle = (pan + 1.0f) * 0.5f * kHalfPi;
    g.gainL = amp * SinQuarter (kHalfPi - angle);
    g.gainR = amp * SinQuarter (angle);

    const float w = 2.0f * kPi / static_cast<float> (g.length);
    g.envCos = 1.0f;
    g.envSin = 0.0f;
    g.rotCos = std::cos (w);
    g.rotSin = std::sin (w);

    ++started_;
}

void GrainCloud::Process (const float* input, float* outL, float* outR, int numFrames) noexcept
{
    if (ring_.empty())
        return;

    for (int i = 0; i < numFrames; ++i)
    {
        ring_[static_cast<uint32_t> (written_) & mask_] = input[i];
        ++written_;

        // The spacing is measured in grain periods at the *current* density, so a
        // grain scheduled during a quiet moment does not block the cloud for
        // seconds once the playing (and the density) comes back.
        if (density_ > 0.0f)
        {
            phase_ += static_cast<double> (density_) / static_cast<double> (sampleRate_);
            if (phase_ >= nextSpawn_)
            {
                phase_ -= nextSpawn_;
                Spawn();
                // Jittered spacing: loose, never metronomic.
                nextSpawn_ = 0.4 + 1.2 * static_cast<double> (rng_.Next01());
            }
        }

        float l = 0.0f, r = 0.0f;
        bool any = false;

        for (auto& g : grains_)
        {
            if (! g.active)
                continue;

            const double floorPos = std::floor (g.position);
            const auto index = static_cast<uint64_t> (floorPos);
            const auto frac = static_cast<float> (g.position - floorPos);
            const float a = ring_[static_cast<uint32_t> (index) & mask_];
            const float b = ring_[static_cast<uint32_t> (index + 1) & mask_];
            const float env = 0.5f - 0.5f * g.envCos;
            const float x = (a + frac * (b - a)) * env;

            l += x * g.gainL;
            r += x * g.gainR;
            any = true;

            const float c = g.envCos;
            g.envCos = c * g.rotCos - g.envSin * g.rotSin;
            g.envSin = g.envSin * g.rotCos + c * g.rotSin;
            g.position += g.step;

            if (++g.age >= g.length)
                g.active = false;
        }

        if (any)
            tail_ = tailLength_;

        if (any || tail_ > 0)
        {
            outL[i] += lpL_.Process (hpL_.Process (l));
            outR[i] += lpR_.Process (hpR_.Process (r));

            if (! any && --tail_ == 0)
            {
                hpL_.Reset();
                hpR_.Reset();
                lpL_.Reset();
                lpR_.Reset();
            }
        }
    }
}

int GrainCloud::ActiveGrains() const noexcept
{
    int n = 0;
    for (const auto& g : grains_)
        if (g.active)
            ++n;
    return n;
}

} // namespace overgrow
