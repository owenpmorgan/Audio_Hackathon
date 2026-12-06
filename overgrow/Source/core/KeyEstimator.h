#pragma once

#include <cstdint>

namespace overgrow
{

/**
    Which key is the guitar in? A leaky pitch-class histogram (notes you play
    plus the pad's harmony) correlated against the Krumhansl-Kessler major and
    minor key profiles. Forgets slowly (~20 s), so a modulation is followed.
    Fixed size, no allocation, portable.
*/
class KeyEstimator
{
public:
    void Reset() noexcept;

    /** A played note (MIDI number, fractional allowed) with a weight (e.g. velocity). */
    void AddNote (float midi, float weight) noexcept;

    /** A 12-bin pitch-class profile (index 0 = C) with an overall weight. */
    void AddChroma (const float* chroma, float weight) noexcept;

    /** Ages the histogram by `seconds` (time constant ~20 s) and re-estimates the key. */
    void Update (float seconds) noexcept;

    bool Known() const noexcept { return known_; }
    int Root() const noexcept { return root_; }          // 0 = C ... 11 = B
    bool Minor() const noexcept { return minor_; }
    float Confidence() const noexcept { return confidence_; }

    /** Is this pitch class (0..11) in the current key's scale (natural minor for minor keys)? */
    bool InScale (int pitchClass) const noexcept;

    /** Scale degree of a pitch class (0 = tonic, 2 = third, 4 = fifth...), or -1 if out of the scale. */
    int Degree (int pitchClass) const noexcept;

    float Evidence() const noexcept { return evidence_; }

    /** Playback-rate factor that moves a tonal sound at `hz` onto the nearest note of a key
        (root 0 = C ... 11 = B; natural minor for minor keys). At most a semitone either way;
        1 when the sound is not tonal (hz <= 0) or the key is not known (root < 0). */
    static float TuningRatio (float hz, int root, bool minor) noexcept;

private:
    float histogram_[12] {};
    float evidence_ = 0.0f; // total recent weight
    bool known_ = false;
    int root_ = 0;
    bool minor_ = false;
    float confidence_ = 0.0f;
};

} // namespace overgrow
