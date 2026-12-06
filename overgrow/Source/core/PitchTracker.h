#pragma once

#include "DspMath.h"
#include "Fft.h"
#include "Filters.h"

#include <cstdint>

namespace overgrow
{

/**
    Pitch of the guitar, two ways.

    The input is low-passed and decimated (to ~22-24 kHz) into a fixed ring.

    Estimate() runs YIN over the newest ~40 ms: right for one clean note, but
    with strings ringing underneath (a drone, open strings, a held bass note)
    it finds the strongest periodicity, which is usually the low one.

    MarkOnset() + EstimateNewNote() find the note you just played instead:
    the spectrum just before the pick is compared with the spectrum after it,
    and only the partials that appeared are kept; the fundamental that best
    explains them is the new note (weighted harmonic sum, then octave checks).
    Sustained notes and drones cancel out.

    Range ~70 Hz - 2 kHz (guitar fundamentals and harmonics). Fixed size,
    allocation only in Init(), portable. Meant to be called a few times a
    second (around each onset), not every block.
*/
class PitchTracker
{
public:
    static constexpr int kWindow = 1024;   // YIN window, decimated samples (~43 ms)
    static constexpr int kMaxLag = 400;    // ~60 Hz
    static constexpr int kNoteWindow = 2048; // new-note spectra, decimated samples (~85 ms)
    static constexpr int kFftOrder = 12;   // 4096: the note window zero-padded 2x
    static constexpr int kRingSize = 8192; // power of two, holds a before window, guard and a host block

    void Init (float sampleRate);
    void Reset() noexcept;

    void Push (const float* input, int numFrames) noexcept;

    /** YIN over the newest window. True if a pitch was found; `clarity` is 1 - aperiodicity (1 = pure tone). */
    bool Estimate (float& hz, float& clarity) const noexcept;

    /** A note started `samplesAgo` input samples ago (0 = at the end of the last Push): keep the spectrum before it. */
    void MarkOnset (int samplesAgo) noexcept;

    /** Input samples to wait after the onset before EstimateNewNote() (its window must lie after the pick). */
    int NoteDelaySamples() const noexcept { return (kNoteWindow + guardAfter_) * decimation_; }

    /**
        Pitch of the note marked by MarkOnset(), from the partials that appeared since.
        `salience` (0..1) is how much of the new energy that pitch explains; low for noise,
        muted hits and strums of many notes.
    */
    bool EstimateNewNote (float& hz, float& salience) noexcept;

private:
    void Spectrum (uint32_t end, float* magnitudes) noexcept;
    float PeakNear (float hz, float tolerance) const noexcept;
    float HarmonicSum (float f0) const noexcept;

    static constexpr int kBins = (1 << kFftOrder) / 2 + 1;

    float ring_[kRingSize] {};
    uint32_t write_ = 0;
    uint32_t filled_ = 0;
    int decimation_ = 2;
    int phase_ = 0;
    float decimatedRate_ = 24000.0f;
    int minLag_ = 16;
    int guardBefore_ = 240, guardAfter_ = 120;
    Biquad antiAlias_;

    Fft fft_;
    float hann_[kNoteWindow] {};
    float re_[1 << kFftOrder] {};
    float im_[1 << kFftOrder] {};
    float before_[kBins] {};
    float added_[kBins] {}; // after - before, positive part
    bool haveBefore_ = false;
    float binHz_ = 24000.0f / (1 << kFftOrder);
};

} // namespace overgrow
