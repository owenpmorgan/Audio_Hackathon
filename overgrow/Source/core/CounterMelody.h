#pragma once

#include "DspMath.h"
#include "Filters.h"
#include "KeyEstimator.h"

#include <cstdint>

namespace overgrow
{

/**
    A whistled counter-melody that answers the guitar.

    The line complements your rhythm: while you play busily it holds long
    notes (it moves at most every ~0.9 s, unless your note clashes with it),
    and when you hold a note it moves into the gap, like an answer. The next
    note is chosen deterministically by simple counterpoint rules, never at
    random:
      - only notes of the key (KeyEstimator), preferring the current chord
        (the pad's harmony),
      - consonant against your note (thirds and sixths best, then fifths and
        octaves; seconds, sevenths and tritones avoided, and forced away from),
      - contrary or oblique motion to your melody, no parallel fifths/octaves,
      - mostly stepwise, a leap is followed by a step back,
      - in a whistling register about an octave above what you play.
    When you stop playing it resolves to a note of the tonic chord, holds it,
    then fades out. It stays silent until it has heard enough to know the key.

    The voice: a sine with a touch of second harmonic and band-passed breath,
    gliding between notes (~50 ms portamento) with a delayed vibrato, like a
    person whistling.

    Fixed size, no allocation, portable.
*/
class CounterMelody
{
public:
    void Init (float sampleRate, uint32_t seed = 0x3157AB1Eu) noexcept;
    void Reset() noexcept;

    /** Output level (0 = silent; 1 = nominal). Smoothed. */
    void SetLevel (float level) noexcept { levelTarget_ = level > 0.0f ? level : 0.0f; }

    /** Current harmony as a 12-bin pitch-class profile (index 0 = C). `keyWeight` > 0
        also lets it inform the key estimate (use 0 when nothing is being played). */
    void SetHarmony (const float* chroma, float keyWeight) noexcept;

    /** A note the guitar just played (MIDI number, may be fractional), velocity 0..1. */
    void OnMelodyNote (float midi, float velocity) noexcept;

    /** Adds the whistle into the outputs. */
    void Process (float* outL, float* outR, int numFrames) noexcept;

    int CurrentNote() const noexcept { return state_ == State::Silent ? -1 : note_; }
    uint32_t Moves() const noexcept { return moves_; }
    const KeyEstimator& Key() const noexcept { return key_; }

private:
    enum class State : uint8_t { Silent, Singing, Cadence, Releasing };

    int RegisterCentre() const noexcept;
    int ChooseStart (int melody) const noexcept;
    int ChooseNext (int melody, int melodyMotion) const noexcept;
    int ChooseCadence() const noexcept;
    void MoveTo (int note) noexcept;

    float sampleRate_ = 48000.0f;
    KeyEstimator key_;
    float harmony_[12] {}; // 0..1, strongest = 1

    // Line
    State state_ = State::Silent;
    int note_ = -1;
    int lastLeap_ = 0;
    float lastMelody_ = -1.0f;
    float melodyAverage_ = -1.0f;
    int64_t samplesSinceMelody_ = 0;
    int64_t samplesSinceMove_ = 0;
    bool filledGap_ = false; // already answered the current held note
    uint32_t moves_ = 0;

    // Voice
    float level_ = 0.0f, levelTarget_ = 0.0f;
    float amp_ = 0.0f, ampTarget_ = 0.0f;
    float logHz_ = 9.0f, targetLogHz_ = 9.0f; // log2(Hz)
    double phase_ = 0.0;
    float vibCos_ = 1.0f, vibSin_ = 0.0f, vibRotCos_ = 1.0f, vibRotSin_ = 0.0f;
    float vibDepth_ = 0.0f; // semitones
    float attackCoeff_ = 0.0f, releaseCoeff_ = 0.0f, fadeCoeff_ = 0.0f, glideCoeff_ = 0.0f, vibRampCoeff_ = 0.0f;
    Biquad breath_;
    Rng rng_;
};

} // namespace overgrow
