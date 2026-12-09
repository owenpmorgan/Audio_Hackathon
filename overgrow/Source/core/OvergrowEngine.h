#pragma once

#include "BedPlayer.h"
#include "CounterMelody.h"
#include "DspMath.h"
#include "EnvelopeFollower.h"
#include "Filters.h"
#include "GrainCloud.h"
#include "KeyResonator.h"
#include "OneShotPool.h"
#include "OnsetDetector.h"
#include "PitchTracker.h"
#include "ReverseSwell.h"
#include "Sample.h"
#include "SampleEq.h"
#include "SpaceReverb.h"
#include "SpectralBloom.h"
#include "SpscQueue.h"
#include "TapeWear.h"

#include <atomic>
#include <cmath>
#include <cstdint>

namespace overgrow
{

/** Host-facing controls, read once per block. */
struct EngineParams
{
    float macro = 0.5f;           // the "Overgrow" knob, 0..1
    float bloomAmount = 0.7f;     // guitar-grown spectral pad ("Pad"), 0..1
    float natureAmount = 0.5f;    // field recordings + one-shots level, 0..1 (0.5 = unity, 1 = +6 dB)
    float wildlifeAmount = 0.5f;  // birdsong / frogs / crickets calling on their own: how often and how loud, 0..1
    float swellAmount = 0.5f;     // reverse swells, 0..1
    float grainAmount = 0.4f;     // granular cloud from recent playing, 0..1
    float tuneAmount = 0.5f;      // one-shots ring briefly in key (short resonators), 0..1
    ResonatorBody tuneBody = ResonatorBody::Kalimba; // what each tuned note sounds like
    float whistleAmount = 0.5f;   // whistled counter-melody answering the guitar, 0..1 (0.5 = nominal)
    float wearAmount = 0.25f;     // lossy tape character on the wet layer, 0..1
    float spaceAmount = 0.5f;     // reverb return, 0..1
    float guitarSend = 0.1f;      // guitar into the reverb, 0..1 (the dry guitar is never touched)
    float thresholdDb = -45.0f;   // onset gate; also the floor of the bed/bloom envelope range
    float attackMs = 3.0f;        // envelope follower that opens the bed and the bloom
    float releaseMs = 300.0f;
    float bedIntervalSec = 40.0f; // time between bed changes
    float crossfadeSec = 4.0f;    // bed crossfade length
    float textureGainDb = 0.0f;   // trim on the whole wet layer

    // EQ on the sample layers (field recordings + one-shots)
    float eqLowCutHz = SampleEq::kLowCutOffHz;
    float eqLowDb = 0.0f;
    float eqMidDb = 0.0f;
    float eqHighDb = 0.0f;
};

/** What the single "Overgrow" knob controls. Kept in one place so it is easy to retune. */
struct MacroMapping
{
    /** Base chance that a picked note fires a one-shot (further weighted by how hard it was picked). */
    static float TriggerProbability (float m) noexcept { return Clamp01 (m); }

    /** Minimum time between one-shots: sparse and calm at low settings. */
    static float OneShotMinGapSec (float m) noexcept { return 0.2f + 0.6f * (1.0f - Clamp01 (m)); }

    /** Ceiling of the bed gain (reached when playing loud). */
    static float BedMaxGain (float m) noexcept { m = Clamp01 (m); return 0.4f * m * std::sqrt (m); }

    /** Bloom pad level (before the Bloom amount): comes in early, it is the glue. */
    static float BloomLevel (float m) noexcept { return std::pow (Clamp01 (m), 0.75f); }

    /** Chance that a picked note becomes a reverse swell (before the Swell amount and spacing). */
    static float SwellProbability (float m) noexcept { return 0.25f + 0.75f * Clamp01 (m); }

    /** Counter-melody whistle level (before the Whistles amount). */
    static float WhistleLevel (float m) noexcept { return std::pow (Clamp01 (m), 0.75f); }

    /** Grains per second while playing (before the Grains amount). */
    static float GrainDensity (float m) noexcept { return 1.5f + 10.0f * Clamp01 (m); }

    /** Reverb return (before the Space amount, which scales 0..2x around its default of 0.5). */
    static float ReverbMix (float m) noexcept { return 0.9f * Clamp01 (m); }

    /** Wildlife calls per second while you play (before the Wildlife amount). */
    static float CallRate (float m) noexcept { return 0.9f * (0.25f + 0.75f * Clamp01 (m)); }

    /** Master fade of the whole wet layer at the very bottom of the knob: 0 is exactly dry. */
    static float WetMaster (float m) noexcept { return Clamp01 (m * 10.0f); }
};

/** Loader -> audio thread messages. */
struct EngineCommand
{
    enum class Type : uint8_t
    {
        AddSample, // hand `sample` to the pool; ownership moves to the engine
        ClearPool  // drop every sample of `pool` (they are retired once silent)
    };

    Type type = Type::AddSample;
    PoolId pool = PoolId::OneShots;
    Sample* sample = nullptr;
};

/** Lock-free readouts for a UI. Written by the audio thread once per block. */
struct EngineTelemetry
{
    std::atomic<float> envelope { 0.0f };
    std::atomic<float> bedGain { 0.0f };
    std::atomic<float> bloomLevel { 0.0f };
    std::atomic<uint32_t> onsets { 0 };
    std::atomic<uint32_t> triggers { 0 };
    std::atomic<uint32_t> swells { 0 };
    std::atomic<uint32_t> grains { 0 };
    std::atomic<int> tuneCount { 0 };                          // notes the resonators are tuned to
    std::atomic<float> tuneHz[KeyResonator::kMaxBands] {};     // strongest first
    std::atomic<int> keyRoot { -1 };                           // 0 = C ... 11 = B, -1 = not known yet
    std::atomic<bool> keyMinor { false };
    std::atomic<int> whistleNote { -1 };                       // MIDI note of the counter-melody, -1 = silent
    std::atomic<uint32_t> whistleMoves { 0 };
    std::atomic<uint32_t> bedChanges { 0 };
    std::atomic<uint32_t> currentBedId { 0 };                  // first bed layer
    std::atomic<uint32_t> secondBedId { 0 };                   // second bed layer
    std::atomic<int> bedKind[2] {};                            // BedKind of each layer's loop
    std::atomic<float> bedLayerGain[2] {};                     // effective gain of each layer
    std::atomic<uint32_t> calls { 0 };                         // wildlife calls started
    std::atomic<uint32_t> lastCallId { 0 };                    // Sample::id of the last call started
    std::atomic<float> lastCallPan { 0.0f };                   // -1 left .. 1 right
    std::atomic<float> lastCallDistance { 0.0f };              // 0 close .. 1 far
    std::atomic<float> activity { 0.0f };                      // 0..1: how much you have been playing lately
    std::atomic<int> poolSize[kNumPools] {};                   // sounds loaded per pool (index = PoolId)
    // Per pool (index = PoolId): fresh / stock / spent sounds in it (see Sample::Staleness),
    // and how many sounds with a play budget (generated) it has received so far.
    std::atomic<int> freshCount[kNumPools] {};
    std::atomic<int> stockCount[kNumPools] {};
    std::atomic<int> spentCount[kNumPools] {};
    std::atomic<uint32_t> budgetedReceived[kNumPools] {};
    std::atomic<uint32_t> blocks { 0 }; // Process() calls, so a loader can tell the audio is running
    std::atomic<int> activeVoices { 0 };
};

/**
    Overgrow's realtime core, independent of any plugin framework.

        guitar (mono)
          |-> fast envelope -> OnsetDetector -> one-shots (palette, accent-weighted, spaced)
          |                                 -> reverse swells (spaced, accent-weighted)
          |                                 -> duck pulse (the space breathes around each pick)
          |-> smooth envelope -> bed gain (two layers of field recordings breathe with the playing)
          |                   -> activity -> wildlife calls (birdsong, frogs...: random times,
          |                      places and distances, more of them while you play)
          |                   -> bloom swell (spectral-freeze pad learned from the guitar)
          |                   -> grain density (granular cloud from the last 2.5 s)
          |-> PitchTracker (just after each onset) -> CounterMelody: a whistled line that
          |      answers your notes in the key it has learned, following the bloom's harmony
          |-> bloom's strongest partials -> KeyResonator (Tune): one-shots knock in key
          '-> reverb send (Guitar Space)

        one-shots, calls and beds pass through a SampleEq (low cut, low/mid/high);
        tonal one-shots and calls are played onto the nearest note of the learned key.
        wet = TapeWear( one-shots + tune + beds + calls + bloom + swells + grains + whistle
                        + SpaceReverb(sends) )

    Process() writes only the wet layer; the host adds it to the untouched dry
    guitar. With the Overgrow knob at 0 the wet layer is exactly zero.

    Threading contract:
      - Init() and ReleaseAll() must not run concurrently with Process().
        Init() allocates (bloom/swell/reverb buffers).
      - Process() / SetParams() run on the audio thread; they never allocate,
        lock, or free memory.
      - Samples arrive through Commands() (single producer: the loader thread)
        and leave through Retired() (single consumer: the loader thread), which
        frees them. A sample removed from a pool is only retired once no voice
        or deck is still reading it.
*/
class OvergrowEngine
{
public:
    static constexpr int kMaxChunk = 256;
    static constexpr int kGraveyardSize = 256;
    static constexpr int kMaxCommandsPerBlock = 16;

    using CommandQueue = SpscQueue<EngineCommand, 512>;
    using RetireQueue = SpscQueue<Sample*, 1024>;
    using ReleaseFn = void (*) (Sample*, void* context);

    OvergrowEngine() = default;
    OvergrowEngine (const OvergrowEngine&) = delete;
    OvergrowEngine& operator= (const OvergrowEngine&) = delete;

    /** (Re)initialise for a sample rate (allocates). If the rate changed, pooled samples are retired. */
    void Init (float sampleRate, uint32_t seed = 0xB07A41F1u);

    /** Pool sizes. Call before the first Init(). */
    void SetPoolCapacities (int oneShots, int beds, int calls) noexcept;

    void SetParams (const EngineParams& params) noexcept;

    /** `input` is the mono guitar. Writes (overwrites) the stereo wet layer. Any block size. */
    void Process (const float* input, float* wetL, float* wetR, int numFrames) noexcept;

    float SampleRate() const noexcept { return sampleRate_; }

    CommandQueue& Commands() noexcept { return commands_; }
    RetireQueue& Retired() noexcept { return retired_; }
    const EngineTelemetry& Telemetry() const noexcept { return telemetry_; }

    /** Shutdown helper (not realtime): stops playback and hands every sample the
        engine owns or has queued to `fn` (pools, retire backlog, pending commands). */
    void ReleaseAll (ReleaseFn fn, void* context) noexcept;

private:
    enum Bus
    {
        // Layers (cleared every chunk; keep before kSendL)
        kOneL, kOneR, kBedL, kBedR, kBloomL, kBloomR, kSwellL, kSwellR,
        kGrainL, kGrainR, kTuneL, kTuneR, kWhistleL, kWhistleR,
        kCallL, kCallR, kCallFarL, kCallFarR,
        // Mix
        kSendL, kSendR, kRevL, kRevR, kDuck, kNumBuses
    };

    SamplePool& PoolFor (PoolId pool) noexcept;
    void HandleCommands() noexcept;
    void Bury (Sample* sample) noexcept;
    void SweepGraveyard() noexcept;
    void RetireWholePool (SamplePool& pool) noexcept;
    void ProcessChunk (const float* input, float* wetL, float* wetR, int numFrames) noexcept;
    void PublishTelemetry() noexcept;

    float sampleRate_ = 0.0f;
    EngineParams params_;
    float macroSmoothed_ = 0.5f;
    float textureGain_ = 1.0f;
    float textureGainTarget_ = 1.0f;
    float guitarSend_ = 0.1f;
    float spaceMix_ = 0.0f;

    EnvelopeFollower envelope_;          // user attack/release: opens bed and bloom
    EnvelopeFollower transientEnvelope_; // fast and fixed: feeds onset detection
    OnsetDetector onsets_;
    OneShotPool oneShots_;
    OneShotPool calls_;       // wildlife, calling on their own
    SamplePool bedPool_;      // shared by the two bed layers
    BedPlayer bed_, bedB_;    // two layers: e.g. a stream and a breeze
    SpectralBloom bloom_;
    ReverseSwell swell_;
    GrainCloud grains_;
    KeyResonator tuneRes_;    // short rings: one-shots knock in key
    PitchTracker pitch_;
    CounterMelody whistle_;
    SampleEq oneShotEq_, bedEq_, callEq_, callFarEq_; // distant calls get the same EQ as close ones
    Biquad callFarLpL_, callFarLpR_; // distant calls lose their highs
    bool pitchPending_ = false;  // a pitch estimate is due shortly after the last onset
    int64_t pitchCountdown_ = 0;
    float pitchVelocity_ = 0.0f;
    TapeWear wear_;
    SpaceReverb reverb_;
    Biquad bedHpL_, bedHpR_;
    Rng rng_;

    float duck_ = 0.0f;         // onset pulse, decays
    float duckSmoothed_ = 0.0f; // de-clicked
    float duckDecay_ = 0.0f;
    float duckSmoothCoeff_ = 0.0f;
    int64_t samplesSinceOneShot_ = 0;
    int64_t samplesSinceCall_ = 0;
    float activity_ = 0.0f;
    float callLevel_ = 0.0f;
    float lastCallDistance_ = 0.0f;
    uint32_t lastCallId_ = 0;
    int64_t samplesSinceSwell_ = 0;
    int64_t samplesUntilPaletteRotation_ = 0;
    int64_t samplesUntilCallRotation_ = 0;
    float swellPanSign_ = 1.0f;
    float tuneHz_[KeyResonator::kMaxBands] {};
    int tuneCount_ = 0;
    int64_t samplesUntilRetune_ = 0;
    float tuneMix_ = 0.0f;
    float natureLevel_ = 1.0f;
    bool wearIdle_ = false;

    float buses_[kNumBuses][kMaxChunk] {};

    CommandQueue commands_;
    RetireQueue retired_;
    Sample* graveyard_[kGraveyardSize] {};
    int graveyardCount_ = 0;

    uint32_t onsetCount_ = 0;
    uint32_t triggerCount_ = 0;
    uint32_t callCount_ = 0;
    uint32_t budgetedReceived_[kNumPools] {};
    uint32_t swellCount_ = 0;

    EngineTelemetry telemetry_;
};

} // namespace overgrow
