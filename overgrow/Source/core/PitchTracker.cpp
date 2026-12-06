#include "PitchTracker.h"

#include <algorithm>
#include <cmath>

namespace overgrow
{
namespace
{
constexpr float kMaxHz = 1500.0f;   // YIN
constexpr float kThreshold = 0.15f; // YIN absolute threshold

// New-note estimate
constexpr float kNoteMinHz = 70.0f;
constexpr float kNoteMaxHz = 2000.0f;
constexpr float kBandLowHz = 60.0f, kBandHighHz = 5000.0f;
constexpr int kStepsPerOctave = 48;    // candidate grid: quarter semitones
constexpr int kMaxHarmonics = 12;
constexpr float kTolerance = 0.02f;    // partial search window, +-2 %
constexpr float kBeforeScale = 1.2f;   // a partial must grow by more than this to count as new
constexpr float kMinNewPeak = 0.05f;   // ~-80 dBFS: below this nothing new was played
constexpr float kOddRatio = 0.2f;      // odd partials this weak: the note is an octave higher
constexpr float kBetweenRatio = 0.35f; // partials between the harmonics this strong: the note is lower
constexpr float kFineCents = 40.0f, kFineStepCents = 2.5f;
} // namespace

void PitchTracker::Init (float sampleRate)
{
    const float rate = sampleRate > 0.0f ? sampleRate : 48000.0f;
    decimation_ = std::max (1, static_cast<int> (std::lround (rate / 24000.0f)));
    decimatedRate_ = rate / static_cast<float> (decimation_);
    minLag_ = std::max (2, static_cast<int> (decimatedRate_ / kMaxHz));
    antiAlias_ = Biquad::Lowpass (std::min (0.4f * decimatedRate_, 0.45f * rate), rate);
    guardBefore_ = static_cast<int> (0.010f * decimatedRate_);
    guardAfter_ = static_cast<int> (0.005f * decimatedRate_);

    fft_.Init (kFftOrder);
    binHz_ = decimatedRate_ / static_cast<float> (1 << kFftOrder);
    for (int i = 0; i < kNoteWindow; ++i)
        hann_[i] = 0.5f - 0.5f * std::cos (2.0f * kPi * static_cast<float> (i) / static_cast<float> (kNoteWindow));
    Reset();
}

void PitchTracker::Reset() noexcept
{
    std::fill (ring_, ring_ + kRingSize, 0.0f);
    write_ = filled_ = 0;
    phase_ = 0;
    haveBefore_ = false;
    antiAlias_.Reset();
}

void PitchTracker::Push (const float* input, int numFrames) noexcept
{
    for (int i = 0; i < numFrames; ++i)
    {
        const float y = antiAlias_.Process (input[i]);
        if (++phase_ < decimation_)
            continue;
        phase_ = 0;
        ring_[write_] = y;
        write_ = (write_ + 1) & (kRingSize - 1);
        if (filled_ < kRingSize)
            ++filled_;
    }
}

//==============================================================================
bool PitchTracker::Estimate (float& hz, float& clarity) const noexcept
{
    hz = 0.0f;
    clarity = 0.0f;
    if (filled_ < static_cast<uint32_t> (kWindow + kMaxLag))
        return false;

    // Newest kWindow + kMaxLag samples, oldest first.
    float x[kWindow + kMaxLag];
    const uint32_t start = write_ - static_cast<uint32_t> (kWindow + kMaxLag);
    float energy = 0.0f;
    for (int i = 0; i < kWindow + kMaxLag; ++i)
    {
        x[i] = ring_[(start + static_cast<uint32_t> (i)) & (kRingSize - 1)];
        energy += x[i] * x[i];
    }
    if (energy < 1.0e-7f)
        return false;

    // Difference function and its cumulative-mean normalisation.
    float d[kMaxLag + 1];
    d[0] = 1.0f;
    float running = 0.0f;
    for (int lag = 1; lag <= kMaxLag; ++lag)
    {
        float sum = 0.0f;
        for (int j = 0; j < kWindow; ++j)
        {
            const float diff = x[j] - x[j + lag];
            sum += diff * diff;
        }
        running += sum;
        d[lag] = running > 0.0f ? sum * static_cast<float> (lag) / running : 1.0f;
    }

    // First dip under the threshold (then its local minimum); else the global minimum.
    int best = -1;
    for (int lag = minLag_; lag < kMaxLag; ++lag)
        if (d[lag] < kThreshold)
        {
            while (lag + 1 < kMaxLag && d[lag + 1] < d[lag])
                ++lag;
            best = lag;
            break;
        }
    if (best < 0)
    {
        best = minLag_;
        for (int lag = minLag_ + 1; lag < kMaxLag; ++lag)
            if (d[lag] < d[best])
                best = lag;
    }

    // Parabolic refinement.
    float lag = static_cast<float> (best);
    if (best > 1 && best < kMaxLag)
    {
        const float a = d[best - 1], b = d[best], c = d[best + 1];
        const float denom = a - 2.0f * b + c;
        if (std::fabs (denom) > 1.0e-9f)
            lag += Clamp (0.5f * (a - c) / denom, -0.5f, 0.5f);
    }

    hz = decimatedRate_ / lag;
    clarity = Clamp01 (1.0f - d[best]);
    return d[best] < 0.35f;
}

//==============================================================================
void PitchTracker::Spectrum (uint32_t end, float* magnitudes) noexcept
{
    constexpr int size = 1 << kFftOrder;
    const uint32_t start = end - static_cast<uint32_t> (kNoteWindow);
    for (int i = 0; i < kNoteWindow; ++i)
        re_[i] = ring_[(start + static_cast<uint32_t> (i)) & (kRingSize - 1)] * hann_[i];
    std::fill (re_ + kNoteWindow, re_ + size, 0.0f);
    std::fill (im_, im_ + size, 0.0f);
    fft_.Forward (re_, im_);
    for (int k = 0; k < kBins; ++k)
        magnitudes[k] = std::sqrt (re_[k] * re_[k] + im_[k] * im_[k]);
}

void PitchTracker::MarkOnset (int samplesAgo) noexcept
{
    const int ago = std::max (0, samplesAgo) / decimation_;
    Spectrum (write_ - static_cast<uint32_t> (ago + guardBefore_), before_);
    haveBefore_ = true;
}

float PitchTracker::PeakNear (float hz, float tolerance) const noexcept
{
    const float centre = hz / binHz_;
    const int k0 = std::max (1, std::min (static_cast<int> (centre * (1.0f - tolerance)), static_cast<int> (centre) - 1));
    const int k1 = std::min (kBins - 2, std::max (static_cast<int> (std::ceil (centre * (1.0f + tolerance))), static_cast<int> (centre) + 2));
    float peak = 0.0f;
    for (int k = k0; k <= k1; ++k)
        peak = std::max (peak, added_[k]);
    return peak;
}

float PitchTracker::HarmonicSum (float f0) const noexcept
{
    // Lower harmonics count more; the weights (after Klapuri) keep sub-octaves from
    // winning just by collecting every other partial.
    float sum = 0.0f;
    for (int h = 1; h <= kMaxHarmonics; ++h)
    {
        const float f = static_cast<float> (h) * f0;
        if (f > kBandHighHz)
            break;
        sum += (f0 + 50.0f) / (f + 300.0f) * PeakNear (f, kTolerance);
    }
    return sum;
}

bool PitchTracker::EstimateNewNote (float& hz, float& salience) noexcept
{
    hz = 0.0f;
    salience = 0.0f;
    if (! haveBefore_)
        return false;
    haveBefore_ = false;

    // What appeared: the newest window's spectrum minus the one before the pick.
    Spectrum (write_, added_);
    for (int k = 0; k < kBins; ++k)
        added_[k] = std::max (0.0f, added_[k] - kBeforeScale * before_[k]);

    const int kLow = std::max (1, static_cast<int> (kBandLowHz / binHz_));
    const int kHigh = std::min (kBins - 2, static_cast<int> (kBandHighHz / binHz_));
    float total = 0.0f, loudest = 0.0f;
    for (int k = kLow; k <= kHigh; ++k)
        if (added_[k] > added_[k - 1] && added_[k] >= added_[k + 1])
        {
            total += added_[k];
            loudest = std::max (loudest, added_[k]);
        }
    if (loudest < kMinNewPeak)
        return false;

    // Weighted harmonic sum over a quarter-semitone grid.
    float f0 = 0.0f, bestScore = 0.0f;
    const int steps = static_cast<int> (static_cast<float> (kStepsPerOctave) * std::log2 (kNoteMaxHz / kNoteMinHz));
    for (int j = 0; j <= steps; ++j)
    {
        const float candidate = kNoteMinHz * std::exp2 (static_cast<float> (j) / static_cast<float> (kStepsPerOctave));
        const float score = HarmonicSum (candidate);
        if (score > bestScore)
        {
            bestScore = score;
            f0 = candidate;
        }
    }
    if (! (bestScore > 0.0f))
        return false;

    // Octave checks: odd partials missing -> an octave up; partials between the harmonics -> an octave down.
    auto partialSum = [this] (float base, int first, int step, int count)
    {
        float sum = 0.0f;
        for (int h = first, n = 0; n < count; h += step, ++n)
        {
            const float f = static_cast<float> (h) * base;
            if (f > kBandHighHz)
                break;
            sum += PeakNear (f, kTolerance);
        }
        return sum;
    };
    if (2.0f * f0 <= kNoteMaxHz && partialSum (f0, 1, 2, 3) < kOddRatio * partialSum (f0, 2, 2, 3))
        f0 *= 2.0f;
    // Partials at multiples of f0/m that are not multiples of f0 mean the note is f0/m. This also
    // catches a note whose lowest partials are hidden under a string already ringing at that pitch.
    auto between = [this] (float base, int m)
    {
        float sum = 0.0f;
        for (int h = 1; h <= 3 * m && static_cast<float> (h) * base <= kBandHighHz; ++h)
            if (h % m != 0)
                sum += PeakNear (static_cast<float> (h) * base, kTolerance);
        return sum;
    };
    for (int pass = 0; pass < 3; ++pass)
    {
        const float on = partialSum (f0, 1, 1, 6);
        if (0.5f * f0 >= kNoteMinHz && between (0.5f * f0, 2) > kBetweenRatio * on)
            f0 *= 0.5f;
        else if (f0 / 3.0f >= kNoteMinHz && between (f0 / 3.0f, 3) > kBetweenRatio * on)
            f0 /= 3.0f;
        else
            break;
    }

    // Refine: the pitch whose harmonics line up best with the new partials (all of them vote,
    // so one partial bent by a ringing string does not pull the result).
    auto aligned = [this] (float f)
    {
        float sum = 0.0f;
        for (int h = 1; h <= 8 && static_cast<float> (h) * f <= kBandHighHz; ++h)
        {
            const float position = static_cast<float> (h) * f / binHz_;
            const int k = static_cast<int> (position);
            if (k + 1 >= kBins)
                break;
            const float frac = position - static_cast<float> (k);
            sum += added_[k] + frac * (added_[k + 1] - added_[k]);
        }
        return sum;
    };
    float fine = f0, fineScore = -1.0f;
    for (float c = -kFineCents; c <= kFineCents; c += kFineStepCents)
    {
        const float f = f0 * std::exp2 (c / 1200.0f);
        const float score = aligned (f);
        if (score > fineScore)
        {
            fineScore = score;
            fine = f;
        }
    }
    f0 = fine;

    hz = f0;
    salience = total > 0.0f ? Clamp01 (partialSum (f0, 1, 1, kMaxHarmonics) / total) : 0.0f;
    return true;
}

} // namespace overgrow
