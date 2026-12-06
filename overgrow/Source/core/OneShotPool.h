#pragma once

#include "DspMath.h"
#include "SamplePool.h"

#include <cstdint>

namespace overgrow
{

/**
    Polyphonic one-shot player fed from a SamplePool.

    Trigger() picks a sample from a small working "palette" drawn from the
    pool (none of the last few played when there is a choice; fresh sounds
    first, used-up ones dropped as soon as something fresher exists), so a
    passage keeps a coherent sound world instead of jumping between every
    sample in the folder. RotatePalette() swaps one palette entry at a time,
    letting the sound world drift slowly. A little random pan and a very small
    playback-rate variation keep repeats organic. Tonal samples (pitchHz > 0)
    are played onto the nearest note of the key set with SetKey(). A voice can
    be placed at a distance: part of it then goes to the "far" outputs (which
    the engine filters and sends mostly to the reverb). When too many voices
    sound at once the oldest is faded out quickly instead of being cut.

    Portable: fixed voice array, no allocation.
*/
class OneShotPool
{
public:
    static constexpr int kNumVoices = 12; // voice slots (includes room for fading-out voices)
    static constexpr int kMaxActive = 8;  // audible polyphony before stealing
    static constexpr int kMaxPalette = 8;

    void Init (float sampleRate) noexcept;

    SamplePool& Pool() noexcept { return pool_; }
    const SamplePool& Pool() const noexcept { return pool_; }

    /** Pan spread (0..1) and playback-rate spread (fraction, e.g. 0.05 = +/-5%). */
    void SetVariation (float panSpread, float rateSpread) noexcept;

    /** Palette size: how many pool samples are in play at once (0 = the whole pool). */
    void SetPaletteSize (int size) noexcept;

    /** Replaces one palette entry with another sample from the pool. */
    void RotatePalette (Rng& rng) noexcept;

    /** Key that tonal samples are tuned to (root 0 = C ... 11 = B, -1 = unknown: play as recorded).
        Applies to voices started afterwards. */
    void SetKey (int root, bool minor) noexcept { keyRoot_ = root; keyMinor_ = minor; }

    /** Starts a palette sample at `gain`, `distance` 0 (close) .. 1 (far away). Returns false if the pool is empty. */
    bool Trigger (float gain, Rng& rng, float distance = 0.0f) noexcept;

    /** Adds all sounding voices into outL/outR (and their distant part into farL/farR, if given). */
    void Process (float* outL, float* outR, int numFrames, float* farL = nullptr, float* farR = nullptr) noexcept;

    /** Pan (-1..1) of the last voice started, e.g. for a UI. */
    float LastPan() const noexcept { return lastPan_; }
    const Sample* LastSample() const noexcept { return last_; }

    /** Stops every voice immediately and releases its sample reference. */
    void StopAll() noexcept;

    int ActiveVoices() const noexcept;

private:
    struct Voice
    {
        const Sample* sample = nullptr;
        double position = 0.0;
        double rate = 1.0;
        float gainL = 0.0f;
        float gainR = 0.0f;
        float far = 0.0f; // share of the voice that goes to the far outputs
        float fade = 1.0f;
        float fadeStep = 0.0f; // < 0 while being stolen
        uint32_t order = 0;
    };

    void StartVoice (Voice& voice, const Sample* sample, float gain, float distance, Rng& rng) noexcept;
    bool RecentlyPlayed (const Sample* sample) const noexcept;
    const Sample* PickSample (Rng& rng) noexcept;
    void PrunePalette() noexcept;
    bool InPalette (const Sample* sample) const noexcept;
    static void EndVoice (Voice& voice) noexcept;

    SamplePool pool_;
    Voice voices_[kNumVoices];
    float sampleRate_ = 48000.0f;
    float stealFadeStep_ = 0.01f;
    float panSpread_ = 0.6f;
    float rateSpread_ = 0.006f;
    uint32_t counter_ = 0;
    const Sample* last_ = nullptr; // compared only, never dereferenced
    float lastPan_ = 0.0f;
    int keyRoot_ = -1;
    bool keyMinor_ = false;

    // The last few samples played (compared only): avoided while the palette has others.
    static constexpr int kMaxHistory = 4;
    const Sample* recent_[kMaxHistory] {};
    int recentNext_ = 0;

    // Entries are only used after pool_.Contains() confirms they are still pooled.
    Sample* palette_[kMaxPalette] {};
    int paletteCount_ = 0;
    int paletteSize_ = 4;
};

} // namespace overgrow
