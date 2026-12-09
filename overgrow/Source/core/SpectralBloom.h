#pragma once

#include "DspMath.h"
#include "Fft.h"

#include <cstdint>
#include <vector>

namespace overgrow
{

/**
    "Bloom": a spectral-freeze pad grown from the guitar itself.

    While you play, short-time spectra of the guitar are averaged into a held
    spectrum (magnitudes plus per-bin frequencies, phase-vocoder style). The
    held spectrum is resynthesised continuously with slowly drifting phases,
    so it rings on as a soft pad in whatever key/chord you are playing - the
    printed "reverb freeze" pad that botanica tracks swell in under the lead.

    Character:
      - spectral tilt (high-pass ~180 Hz, gentle low-pass ~3.5 kHz): warm, out of the way
      - spectral gate with per-bin flutter: partials near the gate blink, giving
        the lossy, glinting texture of the genre (amount set by SetGate)
      - optional octave-up layer for air (SetShimmer)
      - independent phase walks for L and R: wide but mono-compatible
      - output follows an S-shaped swell envelope (two cascaded one-poles), so
        it breathes in slowly after you play and fades over seconds when you stop

    Init() allocates; everything else is realtime-safe and allocation-free.
*/
class SpectralBloom
{
public:
    /** fftOrder 0 picks ~170 ms frames for the sample rate (8192 at 44.1/48 kHz). */
    void Init (float sampleRate, int fftOrder = 0, uint32_t seed = 0x5EEDB10Fu);
    void Reset() noexcept;

    /** Swell envelope: attack/release time constants of each of the two smoothing stages. */
    void SetSwellTimes (float attackSec, float releaseSec) noexcept;

    /** How quickly a new harmony replaces the held one while playing. */
    void SetLearnTime (float seconds) noexcept;

    /** Spectral gate threshold relative to the strongest bin (e.g. -32 dB), and
        per-bin flutter 0..1 that makes partials near the threshold twinkle. */
    void SetGate (float gateDb, float flutter) noexcept;

    /** Octave-up layer, 0..1 relative to the main layer. */
    void SetShimmer (float amount) noexcept { shimmer_ = Clamp01 (amount); }

    /** Phase jitter per hop, 0 (glassy, static) .. 1 (washy, noisy). */
    void SetDiffusion (float amount) noexcept { diffusion_ = Clamp01 (amount); }

    /** Level the pad swells towards (linear, 0..1). At 1 the pad sits around -24 dBFS RMS per channel. */
    void SetTarget (float level) noexcept { target_ = level > 0.0f ? level : 0.0f; }

    /** Call when a note is picked: frames dominated by the pick attack are learned less. */
    void NoteOnset() noexcept { samplesSinceOnset_ = 0; }

    /** `input` is the mono guitar. `learn` (0..1) scales how much the current playing
        is learned (0 while silent, so the last harmony is held). Adds into outL/outR. */
    void Process (const float* input, float learn, float* outL, float* outR, int numFrames) noexcept;

    /** Current output gain of the swell envelope (0..1). */
    float Level() const noexcept { return level2_; }
    /** True once something has been learned. */
    bool HasSpectrum() const noexcept { return learnedFrames_ > 0; }
    int FftSize() const noexcept { return size_; }

    /** Pitch-class profile (12 bins, index 0 = C) of the held partials between
        minHz and maxHz: what the current harmony is made of. All zeros if
        nothing has been learned. */
    void Chroma (float* out12, float minHz, float maxHz) const noexcept;

    /** Up to `maxCount` strongest held partials (spectral peaks) between minHz and
        maxHz, strongest first, at least ~a semitone apart. Writes Hz into `outHz`
        and returns how many were found (0 before anything was learned). */
    int TopPartials (float* outHz, int maxCount, float minHz, float maxHz) const noexcept;
    uint32_t LearnedFrames() const noexcept { return learnedFrames_; }

private:
    void Analyse (float learnWeight) noexcept;
    void Synthesise() noexcept;
    float RandomPhase() noexcept { return rng_.NextBipolar() * kPi; }

    static float WrapPi (float x) noexcept;

    Fft fft_;
    Rng rng_;
    float sampleRate_ = 48000.0f;
    int size_ = 0;
    int half_ = 0;
    int hop_ = 0;
    uint32_t mask_ = 0;

    std::vector<float> window_;      // analysis Hann
    std::vector<float> synthWindow_; // Hann scaled so overlapped windows sum to unity power
    std::vector<float> tilt_;        // per-bin spectral weighting
    std::vector<float> inRing_;
    std::vector<float> outRingL_, outRingR_;
    std::vector<float> re_, im_;
    std::vector<float> heldMag_, heldFreq_; // freq in bins
    std::vector<float> prevPhase_;
    std::vector<float> phaseL_, phaseR_, shimPhaseL_, shimPhaseR_;
    std::vector<float> synthMag_;

    uint32_t inPos_ = 0;
    uint32_t outPos_ = 0;
    int hopCounter_ = 0;
    bool prevValid_ = false;
    uint32_t learnedFrames_ = 0;
    int64_t samplesSinceOnset_ = 1 << 30;

    float learnAlpha_ = 0.1f;
    float gateDb_ = -32.0f;
    float flutter_ = 0.3f;
    float shimmer_ = 0.0f;
    float diffusion_ = 0.15f;
    float outputScale_ = 1.0f;

    float target_ = 0.0f;
    float level1_ = 0.0f;
    float level2_ = 0.0f;
    float attackCoeff_ = 0.0f;
    float releaseCoeff_ = 0.0f;
};

} // namespace overgrow
