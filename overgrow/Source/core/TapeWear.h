#pragma once

#include "DspMath.h"
#include "Filters.h"

#include <cstdint>
#include <vector>

namespace overgrow
{

/**
    Lossy, worn-tape character for the wet layer.

        - wow (0.55 Hz), flutter (6.8 Hz) and slow random drift on a short
          modulated delay: the pitch sways like an old cassette
        - sample-rate reduction (hold) + bit reduction, blended in: the
          slightly aliased, lossy sheen of bitcrushed/MP3'd botanica textures
        - a gentle tone roll-off and occasional soft dropouts

    Amount 0 is an exact pass-through delayed by kBaseDelayMs. L and R share one
    "transport", so the stereo image stays stable. Init() allocates.
*/
class TapeWear
{
public:
    static constexpr float kBaseDelayMs = 6.0f;

    void Init (float sampleRate, uint32_t seed = 0x7A9EC0DEu);
    void Reset() noexcept;

    void SetAmount (float amount) noexcept { target_ = Clamp01 (amount); }

    /** In place. */
    void Process (float* left, float* right, int numFrames) noexcept;

    /** Latency of the wet layer through the wear stage. */
    uint32_t BaseDelaySamples() const noexcept { return baseDelay_ - 1; }
    uint32_t Dropouts() const noexcept { return dropouts_; }

private:
    void UpdateTone() noexcept;

    std::vector<float> bufL_, bufR_;
    uint32_t mask_ = 0;
    uint32_t write_ = 0;
    uint32_t baseDelay_ = 1;

    Rng rng_;
    float sampleRate_ = 48000.0f;
    float amount_ = 0.0f;
    float target_ = 0.0f;
    float toneAmount_ = -1.0f;
    bool active_ = false;

    // Quadrature LFOs
    float wowCos_ = 1.0f, wowSin_ = 0.0f, wowRotCos_ = 1.0f, wowRotSin_ = 0.0f;
    float flutCos_ = 1.0f, flutSin_ = 0.0f, flutRotCos_ = 1.0f, flutRotSin_ = 0.0f;
    float drift_ = 0.0f, driftTarget_ = 0.0f, driftCoeff_ = 0.0f;
    uint32_t driftCountdown_ = 0;

    float wowDepth_ = 0.0f, flutterDepth_ = 0.0f, driftDepth_ = 0.0f; // samples at amount 1

    float holdPhase_ = 0.0f;
    float heldL_ = 0.0f, heldR_ = 0.0f;
    Biquad toneL_, toneR_;

    uint32_t dropoutCountdown_ = 0;
    uint32_t dropoutAge_ = 0;
    uint32_t dropoutLength_ = 0;
    float dropoutDepth_ = 0.0f;
    uint32_t dropouts_ = 0;
};

} // namespace overgrow
