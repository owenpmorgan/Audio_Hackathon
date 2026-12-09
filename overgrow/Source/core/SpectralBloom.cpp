#include "SpectralBloom.h"

#include <algorithm>
#include <cmath>

namespace overgrow
{
namespace
{
constexpr float kTwoPi = 2.0f * kPi;
constexpr float kOutputRms = 0.045f;    // ~ -24 dBFS per channel at level 1 (partials add up a little hotter than random phase)
constexpr float kMaxFreqDeviation = 2.0f; // bins
} // namespace

void SpectralBloom::Init (float sampleRate, int fftOrder, uint32_t seed)
{
    sampleRate_ = sampleRate > 0.0f ? sampleRate : 48000.0f;

    if (fftOrder <= 0)
        fftOrder = sampleRate_ <= 50000.0f ? 13 : (sampleRate_ <= 100000.0f ? 14 : 15);

    fft_.Init (fftOrder);
    size_ = fft_.Size();
    half_ = size_ / 2;
    hop_ = size_ / 4;
    mask_ = static_cast<uint32_t> (size_ - 1);
    rng_.Seed (seed);

    const auto n = static_cast<size_t> (size_);
    window_.assign (n, 0.0f);
    synthWindow_.assign (n, 0.0f);
    inRing_.assign (n, 0.0f);
    outRingL_.assign (n, 0.0f);
    outRingR_.assign (n, 0.0f);
    re_.assign (n, 0.0f);
    im_.assign (n, 0.0f);

    const auto h = static_cast<size_t> (half_);
    tilt_.assign (h, 0.0f);
    heldMag_.assign (h, 0.0f);
    heldFreq_.assign (h, 0.0f);
    prevPhase_.assign (h, 0.0f);
    phaseL_.assign (h, 0.0f);
    phaseR_.assign (h, 0.0f);
    shimPhaseL_.assign (h, 0.0f);
    shimPhaseR_.assign (h, 0.0f);
    synthMag_.assign (h, 0.0f);

    // Periodic Hann. Four overlapped Hann windows sum to 1.5 in power, so the
    // synthesis window is scaled to keep the overlap-add at unity power.
    const float synthScale = 1.0f / std::sqrt (1.5f);
    for (int i = 0; i < size_; ++i)
    {
        const float w = 0.5f - 0.5f * std::cos (kTwoPi * static_cast<float> (i) / static_cast<float> (size_));
        window_[static_cast<size_t> (i)] = w;
        synthWindow_[static_cast<size_t> (i)] = w * synthScale;
    }

    // Warm tilt: 2nd-order high-pass at 180 Hz, 1st-order low-pass at 3.5 kHz,
    // and a steeper roll-off above 9 kHz so the flutter never gets fizzy.
    for (int k = 0; k < half_; ++k)
    {
        const float f = static_cast<float> (k) * sampleRate_ / static_cast<float> (size_);
        const float hp = (f / 180.0f) * (f / 180.0f);
        const float hpGain = hp / std::sqrt (1.0f + hp * hp);
        const float lpGain = 1.0f / std::sqrt (1.0f + (f / 3500.0f) * (f / 3500.0f));
        const float air = (f / 9000.0f) * (f / 9000.0f);
        const float airGain = 1.0f / std::sqrt (1.0f + air * air);
        tilt_[static_cast<size_t> (k)] = hpGain * lpGain * airGain;
    }

    // Per-channel random-phase synthesis: frame power = 2 A^2 / N^2 per sample
    // for a unit-energy half spectrum scaled by A (IFFT includes 1/N).
    outputScale_ = kOutputRms * static_cast<float> (size_) / std::sqrt (2.0f);

    SetSwellTimes (1.0f, 3.0f);
    SetLearnTime (0.6f);
    Reset();
}

void SpectralBloom::Reset() noexcept
{
    std::fill (inRing_.begin(), inRing_.end(), 0.0f);
    std::fill (outRingL_.begin(), outRingL_.end(), 0.0f);
    std::fill (outRingR_.begin(), outRingR_.end(), 0.0f);
    std::fill (heldMag_.begin(), heldMag_.end(), 0.0f);
    std::fill (prevPhase_.begin(), prevPhase_.end(), 0.0f);

    for (int k = 0; k < half_; ++k)
    {
        const auto i = static_cast<size_t> (k);
        heldFreq_[i] = static_cast<float> (k);
        phaseL_[i] = RandomPhase();
        phaseR_[i] = RandomPhase();
        shimPhaseL_[i] = RandomPhase();
        shimPhaseR_[i] = RandomPhase();
    }

    inPos_ = 0;
    outPos_ = 0;
    hopCounter_ = 0;
    prevValid_ = false;
    learnedFrames_ = 0;
    samplesSinceOnset_ = int64_t (1) << 30;
    level1_ = level2_ = 0.0f;
}

void SpectralBloom::SetSwellTimes (float attackSec, float releaseSec) noexcept
{
    attackCoeff_ = OnePoleCoeff (std::max (attackSec, 0.001f) * 1000.0f, sampleRate_);
    releaseCoeff_ = OnePoleCoeff (std::max (releaseSec, 0.001f) * 1000.0f, sampleRate_);
}

void SpectralBloom::SetLearnTime (float seconds) noexcept
{
    const float hopSec = static_cast<float> (hop_ > 0 ? hop_ : 2048) / sampleRate_;
    learnAlpha_ = 1.0f - std::exp (-hopSec / std::max (seconds, hopSec));
}

void SpectralBloom::SetGate (float gateDb, float flutter) noexcept
{
    gateDb_ = Clamp (gateDb, -90.0f, 0.0f);
    flutter_ = Clamp01 (flutter);
}

void SpectralBloom::Chroma (float* out12, float minHz, float maxHz) const noexcept
{
    std::fill (out12, out12 + 12, 0.0f);
    if (learnedFrames_ == 0 || size_ == 0)
        return;

    const float binHz = sampleRate_ / static_cast<float> (size_);
    const int first = std::max (2, static_cast<int> (minHz / binHz));
    const int last = std::min (half_ - 2, static_cast<int> (maxHz / binHz) + 1);

    float peak = 0.0f;
    for (int k = first; k <= last; ++k)
        peak = std::max (peak, heldMag_[static_cast<size_t> (k)]);
    if (peak < 1.0e-3f)
        return;

    for (int k = first; k <= last; ++k)
    {
        const auto i = static_cast<size_t> (k);
        const float m = heldMag_[i];
        if (m < 0.05f * peak || m <= heldMag_[i - 1] || m < heldMag_[i + 1])
            continue; // local peaks only: partials, not their leakage
        const float hz = heldFreq_[i] * binHz;
        if (hz <= 0.0f)
            continue;
        const auto midi = static_cast<int> (std::lround (69.0f + 12.0f * std::log2 (hz / 440.0f)));
        out12[((midi % 12) + 12) % 12] += m;
    }
}

int SpectralBloom::TopPartials (float* outHz, int maxCount, float minHz, float maxHz) const noexcept
{
    if (learnedFrames_ == 0 || size_ == 0 || maxCount <= 0)
        return 0;

    const float binHz = sampleRate_ / static_cast<float> (size_);
    const int first = std::max (2, static_cast<int> (minHz / binHz));
    const int last = std::min (half_ - 2, static_cast<int> (maxHz / binHz) + 1);
    if (first > last)
        return 0;

    float peak = 0.0f;
    for (int k = first; k <= last; ++k)
        peak = std::max (peak, heldMag_[static_cast<size_t> (k)]);
    if (peak < 1.0e-3f)
        return 0;

    const float floor = 0.08f * peak; // ignore weak partials and leakage
    constexpr float kMinRatio = 1.045f; // a bit under a semitone
    int count = 0;

    for (int pass = 0; pass < maxCount; ++pass)
    {
        float best = floor;
        int bestBin = -1;

        for (int k = first; k <= last; ++k)
        {
            const auto i = static_cast<size_t> (k);
            const float m = heldMag_[i];
            if (m <= best || m <= heldMag_[i - 1] || m < heldMag_[i + 1])
                continue; // not stronger, or not a local peak

            const float hz = heldFreq_[i] * binHz;
            bool tooClose = false;
            for (int j = 0; j < count && ! tooClose; ++j)
            {
                const float ratio = hz > outHz[j] ? hz / outHz[j] : outHz[j] / hz;
                tooClose = ratio < kMinRatio;
            }
            if (tooClose)
                continue;

            best = m;
            bestBin = k;
        }

        if (bestBin < 0)
            break;
        outHz[count++] = heldFreq_[static_cast<size_t> (bestBin)] * binHz;
    }

    return count;
}

float SpectralBloom::WrapPi (float x) noexcept
{
    return x - kTwoPi * std::floor ((x + kPi) / kTwoPi);
}

void SpectralBloom::Process (const float* input, float learn, float* outL, float* outR, int numFrames) noexcept
{
    if (size_ == 0)
        return;

    for (int i = 0; i < numFrames; ++i)
    {
        inRing_[inPos_] = input[i];
        inPos_ = (inPos_ + 1) & mask_;

        // S-shaped swell: two cascaded one-poles.
        const float c1 = target_ > level1_ ? attackCoeff_ : releaseCoeff_;
        level1_ = target_ + c1 * (level1_ - target_);
        const float c2 = level1_ > level2_ ? attackCoeff_ : releaseCoeff_;
        level2_ = level1_ + c2 * (level2_ - level1_);

        outL[i] += outRingL_[outPos_] * level2_;
        outR[i] += outRingR_[outPos_] * level2_;
        outRingL_[outPos_] = 0.0f;
        outRingR_[outPos_] = 0.0f;
        outPos_ = (outPos_ + 1) & mask_;

        ++samplesSinceOnset_;

        if (++hopCounter_ >= hop_)
        {
            hopCounter_ = 0;
            Analyse (learn);
            Synthesise();
        }
    }

    if (target_ <= 0.0f && level2_ < 1.0e-7f)
        level1_ = level2_ = 0.0f;
}

void SpectralBloom::Analyse (float learnWeight) noexcept
{
    if (learnWeight <= 0.0f)
    {
        prevValid_ = false;
        return;
    }

    // Oldest sample first: the ring holds exactly one frame.
    for (int n = 0; n < size_; ++n)
    {
        const auto idx = static_cast<size_t> (n);
        re_[idx] = inRing_[(inPos_ + static_cast<uint32_t> (n)) & mask_] * window_[idx];
        im_[idx] = 0.0f;
    }

    fft_.Forward (re_.data(), im_.data());

    float energy = 0.0f;
    for (int k = 1; k < half_; ++k)
    {
        const auto i = static_cast<size_t> (k);
        energy += re_[i] * re_[i] + im_[i] * im_[i];
    }

    if (energy < 1.0e-12f)
    {
        prevValid_ = false;
        return;
    }

    // A pick attack inside the frame (weighted by where the window puts it)
    // reduces how much this frame is learned: the pad should hold the ringing
    // notes, not the pick noise.
    float onsetWeight = 1.0f;
    if (samplesSinceOnset_ < size_)
        onsetWeight = 1.0f - window_[static_cast<size_t> (size_ - 1 - samplesSinceOnset_)];

    const float alpha = learnAlpha_ * Clamp01 (learnWeight) * onsetWeight;
    const float invNorm = 1.0f / std::sqrt (energy);
    const float binsPerRadian = static_cast<float> (size_) / (kTwoPi * static_cast<float> (hop_));

    for (int k = 1; k < half_; ++k)
    {
        const auto i = static_cast<size_t> (k);
        const float mag = std::sqrt (re_[i] * re_[i] + im_[i] * im_[i]) * invNorm;
        const float phase = std::atan2 (im_[i], re_[i]);

        if (prevValid_ && alpha > 0.0f)
        {
            // Expected advance for bin k over one hop is k * 2pi/4: only k mod 4 matters.
            const float expected = static_cast<float> (k & 3) * kHalfPi;
            const float deviation = WrapPi (phase - prevPhase_[i] - expected);
            const float freq = static_cast<float> (k) + Clamp (deviation * binsPerRadian, -kMaxFreqDeviation, kMaxFreqDeviation);
            const float dominance = Clamp01 (2.0f * mag / (mag + heldMag_[i] + 1.0e-9f));
            heldFreq_[i] += alpha * dominance * (freq - heldFreq_[i]);
        }

        prevPhase_[i] = phase;
        heldMag_[i] += alpha * (mag - heldMag_[i]);
    }

    prevValid_ = true;
    if (alpha > 0.0f)
        ++learnedFrames_;
}

void SpectralBloom::Synthesise() noexcept
{
    if (learnedFrames_ == 0 || (target_ <= 0.0f && level2_ < 1.0e-6f))
        return; // silent: nothing to add

    float peak = 0.0f;
    for (int k = 1; k < half_; ++k)
    {
        const auto i = static_cast<size_t> (k);
        const float m = heldMag_[i] * tilt_[i];
        synthMag_[i] = m;
        peak = std::max (peak, m);
    }

    if (peak <= 0.0f)
        return;

    // Spectral gate with flutter: partials hovering around the threshold blink.
    const float gate = peak * DbToGain (gateDb_);
    float energy = 0.0f;

    for (int k = 1; k < half_; ++k)
    {
        const auto i = static_cast<size_t> (k);
        float m = synthMag_[i];
        if (m <= 0.0f)
            continue;

        if (flutter_ > 0.0f)
            m *= 1.0f + flutter_ * rng_.NextBipolar();

        const float ratio = m / gate;
        if (ratio < 1.0f)
            m *= ratio <= 0.5f ? 0.0f : (ratio - 0.5f) * 2.0f;

        synthMag_[i] = m;
        energy += m * m;
    }

    const int shimmerBins = half_ / 2;
    if (shimmer_ > 0.0f)
    {
        for (int j = 1; j < shimmerBins; ++j)
        {
            const auto k2 = static_cast<size_t> (std::min (half_ - 1, static_cast<int> (2.0f * heldFreq_[static_cast<size_t> (j)] + 0.5f)));
            const float sm = synthMag_[static_cast<size_t> (j)] * shimmer_ * tilt_[k2];
            energy += sm * sm;
        }
    }

    if (energy <= 0.0f)
        return;

    const float scale = outputScale_ / std::sqrt (energy);
    const float jitter = diffusion_ * kPi;

    std::fill (re_.begin(), re_.end(), 0.0f);
    std::fill (im_.begin(), im_.end(), 0.0f);

    // Pack L (real part) and R (imaginary part) into one complex IFFT:
    // Z[k] = XL[k] + i XR[k], Z[N-k] = conj(XL[k]) + i conj(XR[k]).
    auto addComponent = [this] (int k, float m, float phL, float phR) noexcept
    {
        const float cl = m * std::cos (phL), sl = m * std::sin (phL);
        const float cr = m * std::cos (phR), sr = m * std::sin (phR);
        const auto a = static_cast<size_t> (k);
        const auto b = static_cast<size_t> (size_ - k);
        re_[a] += cl - sr;
        im_[a] += sl + cr;
        re_[b] += cl + sr;
        im_[b] += -sl + cr;
    };

    for (int k = 1; k < half_; ++k)
    {
        const auto i = static_cast<size_t> (k);
        const float advance = heldFreq_[i] * kHalfPi; // 2pi * freq * hop / N
        phaseL_[i] = WrapPi (phaseL_[i] + advance + jitter * rng_.NextBipolar());
        phaseR_[i] = WrapPi (phaseR_[i] + advance + jitter * rng_.NextBipolar());

        const float m = synthMag_[i] * scale;
        if (m > 0.0f)
            addComponent (k, m, phaseL_[i], phaseR_[i]);
    }

    if (shimmer_ > 0.0f)
    {
        for (int j = 1; j < shimmerBins; ++j)
        {
            const auto i = static_cast<size_t> (j);
            const float freq2 = 2.0f * heldFreq_[i];
            const int k2 = std::min (half_ - 1, std::max (1, static_cast<int> (freq2 + 0.5f)));
            const float advance = freq2 * kHalfPi;
            shimPhaseL_[i] = WrapPi (shimPhaseL_[i] + advance + jitter * rng_.NextBipolar());
            shimPhaseR_[i] = WrapPi (shimPhaseR_[i] + advance + jitter * rng_.NextBipolar());

            const float m = synthMag_[i] * shimmer_ * tilt_[static_cast<size_t> (k2)] * scale;
            if (m > 0.0f)
                addComponent (k2, m, shimPhaseL_[i], shimPhaseR_[i]);
        }
    }

    fft_.Inverse (re_.data(), im_.data());

    for (int n = 0; n < size_; ++n)
    {
        const auto idx = static_cast<size_t> (n);
        const uint32_t pos = (outPos_ + static_cast<uint32_t> (n)) & mask_;
        outRingL_[pos] += re_[idx] * synthWindow_[idx];
        outRingR_[pos] += im_[idx] * synthWindow_[idx];
    }
}

} // namespace overgrow
