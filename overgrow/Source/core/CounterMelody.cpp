#include "CounterMelody.h"

#include <algorithm>
#include <cmath>

namespace overgrow
{
namespace
{
// Line
constexpr float kMinMoveSec = 0.9f;     // while you play, the whistle moves at most this often
constexpr float kFillAfterSec = 0.5f;   // you hold a note this long: the whistle answers in the gap
constexpr float kPhraseEndSec = 1.1f;   // no note for this long: resolve
constexpr float kCadenceHoldSec = 1.4f; // hold the resolution, then fade
constexpr float kLongNoteSec = 2.5f;    // a held note starts wanting to move
constexpr int kRegisterLow = 72;        // C5
constexpr int kRegisterHigh = 93;       // A6
constexpr int kMaxStep = 7;

// Voice
constexpr float kAttackMs = 80.0f;
constexpr float kReleaseMs = 140.0f;   // note-level (unused while gliding legato)
constexpr float kFadeMs = 600.0f;      // phrase fade-out
constexpr float kGlideMs = 45.0f;
constexpr float kVibratoHz = 5.3f;
constexpr float kVibratoSemitones = 0.16f;
constexpr float kVibratoDelaySec = 0.25f;
constexpr float kVibratoRampMs = 400.0f;
constexpr float kVoiceGain = 0.07f;
constexpr float kSecondHarmonic = 0.03f;
constexpr float kBreath = 0.35f;
constexpr float kPanLeft = 0.83f, kPanRight = 0.56f; // a little left of centre

int PitchClass (int midi) noexcept { return ((midi % 12) + 12) % 12; }
int Sign (int x) noexcept { return (x > 0) - (x < 0); }

/** How good an interval (whistle above/below the melody, mod 12) sounds. */
float Consonance (int intervalClass) noexcept
{
    constexpr float table[12] = {
        0.0f,  // unison / octave: fine but bland, just doubles the guitar
        -2.0f, // minor second
        -0.7f, // major second
        1.0f,  // minor third
        1.0f,  // major third
        0.0f,  // fourth
        -1.5f, // tritone
        0.5f,  // fifth
        0.9f,  // minor sixth
        0.9f,  // major sixth
        -0.6f, // minor seventh
        -1.8f, // major seventh
    };
    return table[intervalClass];
}

bool Clashes (int intervalClass) noexcept
{
    return intervalClass == 1 || intervalClass == 6 || intervalClass == 11;
}

float MidiToLogHz (int midi) noexcept
{
    return std::log2 (440.0f) + (static_cast<float> (midi) - 69.0f) / 12.0f;
}
} // namespace

void CounterMelody::Init (float sampleRate, uint32_t seed) noexcept
{
    sampleRate_ = sampleRate > 0.0f ? sampleRate : 48000.0f;
    rng_.Seed (seed);
    attackCoeff_ = OnePoleCoeff (kAttackMs, sampleRate_);
    releaseCoeff_ = OnePoleCoeff (kReleaseMs, sampleRate_);
    fadeCoeff_ = OnePoleCoeff (kFadeMs, sampleRate_);
    glideCoeff_ = OnePoleCoeff (kGlideMs, sampleRate_);
    vibRampCoeff_ = OnePoleCoeff (kVibratoRampMs, sampleRate_);
    vibRotCos_ = std::cos (2.0f * kPi * kVibratoHz / sampleRate_);
    vibRotSin_ = std::sin (2.0f * kPi * kVibratoHz / sampleRate_);
    Reset();
}

void CounterMelody::Reset() noexcept
{
    key_.Reset();
    std::fill (harmony_, harmony_ + 12, 0.0f);
    state_ = State::Silent;
    note_ = -1;
    lastLeap_ = 0;
    lastMelody_ = melodyAverage_ = -1.0f;
    samplesSinceMelody_ = samplesSinceMove_ = int64_t (1) << 40;
    level_ = levelTarget_;
    amp_ = ampTarget_ = 0.0f;
    phase_ = 0.0;
    vibCos_ = 1.0f;
    vibSin_ = 0.0f;
    vibDepth_ = 0.0f;
    breath_.Reset();
}

void CounterMelody::SetHarmony (const float* chroma, float keyWeight) noexcept
{
    float peak = 0.0f;
    for (int i = 0; i < 12; ++i)
        peak = std::max (peak, chroma[i]);
    if (peak <= 0.0f)
        return;
    for (int i = 0; i < 12; ++i)
        harmony_[i] = std::max (0.0f, chroma[i]) / peak;
    if (keyWeight > 0.0f)
        key_.AddChroma (chroma, keyWeight);
}

int CounterMelody::RegisterCentre() const noexcept
{
    // About an octave above what you play, kept in a comfortable whistling range.
    const int centre = static_cast<int> (std::lround (melodyAverage_)) + 12;
    return std::clamp (centre, kRegisterLow + 5, kRegisterHigh - 5);
}

int CounterMelody::ChooseStart (int melody) const noexcept
{
    const int centre = RegisterCentre();
    int best = -1;
    float bestScore = -1.0e9f;
    for (int distance = 0; distance <= 6; ++distance)
        for (int side = -1; side <= 1; side += 2)
        {
            const int n = centre + side * distance;
            if ((distance == 0 && side > 0) || ! key_.InScale (PitchClass (n)))
                continue;
            const int degree = key_.Degree (PitchClass (n));
            float score = Consonance (PitchClass (n - melody)) + 0.8f * harmony_[PitchClass (n)]
                        - 0.05f * static_cast<float> (distance);
            if (degree == 0 || degree == 2 || degree == 4)
                score += 0.3f; // start from the tonic chord when in doubt
            if (score > bestScore)
            {
                bestScore = score;
                best = n;
            }
        }
    return best;
}

int CounterMelody::ChooseNext (int melody, int melodyMotion) const noexcept
{
    const int centre = RegisterCentre();
    const float onNoteSec = static_cast<float> (samplesSinceMove_) / sampleRate_;
    int best = note_;
    float bestScore = -1.0e9f;

    // Candidates ordered by distance, so ties keep the smaller move.
    for (int distance = 0; distance <= kMaxStep; ++distance)
        for (int side = -1; side <= 1; side += 2)
        {
            if (distance == 0 && side > 0)
                continue;
            const int d = side * distance;
            const int n = note_ + d;
            if (n < kRegisterLow || n > kRegisterHigh || ! key_.InScale (PitchClass (n)))
                continue;

            const int interval = PitchClass (n - melody);
            float score = Consonance (interval) + 0.8f * harmony_[PitchClass (n)];
            if (n == melody)
                score -= 0.5f; // never just double the guitar

            // Motion against the melody.
            if (melodyMotion != 0)
            {
                if (d == 0)
                    score += 0.2f; // oblique
                else if (Sign (d) != Sign (melodyMotion))
                    score += 0.45f; // contrary
                else if (interval == 0 || interval == 7)
                    score -= 1.0f; // parallel octaves / fifths
            }

            // Shape of the line itself.
            switch (distance)
            {
                case 0: score += onNoteSec > kLongNoteSec ? -0.45f : 0.15f; break;
                case 1:
                case 2: score += 0.55f; break;
                case 3:
                case 4: score += 0.15f; break;
                case 5: score -= 0.2f; break;
                case 6: score -= 1.0f; break; // tritone leap
                default: score -= 0.4f; break;
            }
            if (std::abs (lastLeap_) >= 3 && distance > 0 && distance <= 2 && Sign (d) == -Sign (lastLeap_))
                score += 0.4f; // recover from a leap by step

            // The leading tone wants to rise to the tonic (major keys).
            if (! key_.Minor() && key_.Degree (PitchClass (note_)) == 6 && d == 1)
                score += 0.4f;

            score -= 0.04f * static_cast<float> (std::abs (n - centre));

            if (score > bestScore)
            {
                bestScore = score;
                best = n;
            }
        }
    return best;
}

int CounterMelody::ChooseCadence() const noexcept
{
    int best = -1;
    float bestScore = -1.0e9f;
    for (int distance = 0; distance <= 4; ++distance)
        for (int side = -1; side <= 1; side += 2)
        {
            if (distance == 0 && side > 0)
                continue;
            const int n = note_ + side * distance;
            const int degree = key_.Degree (PitchClass (n));
            if (n < kRegisterLow || n > kRegisterHigh || (degree != 0 && degree != 2 && degree != 4))
                continue;
            const float score = (degree == 0 ? 0.6f : (degree == 2 ? 0.4f : 0.3f)) - 0.25f * static_cast<float> (distance)
                              + 0.3f * harmony_[PitchClass (n)];
            if (score > bestScore)
            {
                bestScore = score;
                best = n;
            }
        }
    return best;
}

void CounterMelody::MoveTo (int note) noexcept
{
    if (note == note_)
        return;
    lastLeap_ = note_ >= 0 ? note - note_ : 0;
    note_ = note;
    targetLogHz_ = MidiToLogHz (note);
    samplesSinceMove_ = 0;
    vibDepth_ = 0.0f;
    ++moves_;
}

void CounterMelody::OnMelodyNote (float midi, float velocity) noexcept
{
    if (! (midi > 0.0f))
        return;

    key_.AddNote (midi, 0.5f + Clamp01 (velocity));
    melodyAverage_ = melodyAverage_ < 0.0f ? midi : melodyAverage_ + 0.2f * (midi - melodyAverage_);
    const int melody = static_cast<int> (std::lround (midi));
    const int motion = lastMelody_ < 0.0f ? 0 : melody - static_cast<int> (std::lround (lastMelody_));
    lastMelody_ = midi;
    samplesSinceMelody_ = 0;
    filledGap_ = false;

    if (! key_.Known())
        return; // listen first

    if (state_ == State::Silent || state_ == State::Releasing || note_ < 0)
    {
        const int start = ChooseStart (melody);
        if (start < 0)
            return;
        const bool fromSilence = amp_ < 1.0e-3f;
        MoveTo (start);
        if (fromSilence)
            logHz_ = targetLogHz_; // no glide in from an old pitch
        state_ = State::Singing;
        ampTarget_ = 1.0f;
        return;
    }

    state_ = State::Singing;
    ampTarget_ = 1.0f;
    // Step away from a harsh interval, or from a second/seventh that is not a chord tone.
    const int interval = PitchClass (note_ - melody);
    const bool soft = (interval == 2 || interval == 10) && harmony_[PitchClass (note_)] < 0.5f;
    const bool clash = Clashes (interval) || soft || ! key_.InScale (PitchClass (note_));
    if (clash || samplesSinceMove_ >= static_cast<int64_t> (kMinMoveSec * sampleRate_))
        MoveTo (ChooseNext (melody, motion));
}

void CounterMelody::Process (float* outL, float* outR, int numFrames) noexcept
{
    key_.Update (static_cast<float> (numFrames) / sampleRate_);
    samplesSinceMelody_ += numFrames;

    // You are holding a note: answer in the gap (once), moving against the held note.
    if (state_ == State::Singing && ! filledGap_ && lastMelody_ > 0.0f
        && samplesSinceMelody_ > static_cast<int64_t> (kFillAfterSec * sampleRate_)
        && samplesSinceMove_ > static_cast<int64_t> (kFillAfterSec * sampleRate_))
    {
        filledGap_ = true;
        MoveTo (ChooseNext (static_cast<int> (std::lround (lastMelody_)), 0));
    }

    // Phrase end: resolve, hold, fade.
    const auto phraseEnd = static_cast<int64_t> (kPhraseEndSec * sampleRate_);
    if (state_ == State::Singing && samplesSinceMelody_ > phraseEnd)
    {
        const int cadence = ChooseCadence();
        if (cadence >= 0)
            MoveTo (cadence);
        state_ = State::Cadence;
    }
    if (state_ == State::Cadence && samplesSinceMelody_ > phraseEnd + static_cast<int64_t> (kCadenceHoldSec * sampleRate_))
    {
        state_ = State::Releasing;
        ampTarget_ = 0.0f;
    }

    const float levelStep = (levelTarget_ - level_) / static_cast<float> (numFrames);
    const bool muted = levelTarget_ <= 0.0f && level_ <= 0.0f;

    if (state_ == State::Silent || muted || (state_ == State::Releasing && amp_ < 1.0e-5f))
    {
        if (state_ == State::Releasing && amp_ < 1.0e-5f)
        {
            state_ = State::Silent;
            note_ = -1;
            amp_ = 0.0f;
            phase_ = 0.0;
            breath_.Reset();
        }
        level_ = levelTarget_;
        samplesSinceMove_ += numFrames;
        return;
    }

    // Breath noise follows the pitch (retuned per block).
    breath_.SetCoefficients (Biquad::Bandpass (std::exp2 (logHz_), sampleRate_, 6.0f));
    const float ampCoeff = ampTarget_ > amp_ ? attackCoeff_ : (state_ == State::Releasing ? fadeCoeff_ : releaseCoeff_);
    const auto vibratoDelay = static_cast<int64_t> (kVibratoDelaySec * sampleRate_);
    const double invRate = 1.0 / static_cast<double> (sampleRate_);

    for (int i = 0; i < numFrames; ++i)
    {
        level_ += levelStep;
        amp_ = ampTarget_ + ampCoeff * (amp_ - ampTarget_);
        logHz_ = targetLogHz_ + glideCoeff_ * (logHz_ - targetLogHz_);

        if (samplesSinceMove_ + i > vibratoDelay)
            vibDepth_ = kVibratoSemitones + vibRampCoeff_ * (vibDepth_ - kVibratoSemitones);
        const float c = vibCos_;
        vibCos_ = c * vibRotCos_ - vibSin_ * vibRotSin_;
        vibSin_ = vibSin_ * vibRotCos_ + c * vibRotSin_;

        const float hz = std::exp2 (logHz_ + vibDepth_ * vibSin_ / 12.0f);
        phase_ += static_cast<double> (hz) * invRate;
        if (phase_ >= 1.0)
            phase_ -= 1.0;

        const float p = 2.0f * kPi * static_cast<float> (phase_);
        const float tone = std::sin (p) + kSecondHarmonic * std::sin (2.0f * p);
        const float air = breath_.Process (rng_.NextBipolar());
        const float y = amp_ * level_ * kVoiceGain * (tone + kBreath * air);

        outL[i] += y * kPanLeft;
        outR[i] += y * kPanRight;
    }

    samplesSinceMove_ += numFrames;
    level_ = levelTarget_;

    // Keep the vibrato oscillator on the unit circle.
    const float norm = 1.0f / std::sqrt (vibCos_ * vibCos_ + vibSin_ * vibSin_);
    vibCos_ *= norm;
    vibSin_ *= norm;
}

} // namespace overgrow
