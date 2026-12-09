#include "OvergrowEngine.h"

#include <algorithm>
#include <cmath>

namespace overgrow
{
namespace
{
constexpr float kVelocityTopDb = -6.0f;   // onset strength that maps to full velocity
constexpr float kOpenTopDb = -12.0f;      // envelope level that opens bed and bloom fully
constexpr float kMacroSmoothingSec = 0.03f;
constexpr float kTransientAttackMs = 0.5f;
constexpr float kTransientReleaseMs = 20.0f;
constexpr float kTextureGainSmoothingSec = 0.02f;

// One-shots: quieter and further back than v1, mostly heard through the space.
constexpr float kOneShotLevel = 0.4f;
constexpr int kPaletteSize = 4;
constexpr float kPaletteRotateSec = 24.0f;

// Wildlife calls: on their own, at random places and distances, more while you play.
constexpr float kCallLevel = 0.35f;
constexpr int kCallPaletteSize = 6;
constexpr float kCallPaletteRotateSec = 15.0f;
constexpr float kCallMinGapSec = 0.5f;
constexpr float kActivityRiseSec = 1.5f;  // calls pick up soon after you start playing...
constexpr float kActivityFallSec = 10.0f; // ...and trail off for a while after you stop
constexpr float kCallFarLowpassHz = 3200.0f;

// Two bed layers share one pool; the second sits a little behind the first.
constexpr float kBedLayerAGain = 0.85f, kBedLayerBGain = 0.6f;
constexpr float kBedMaxLoops = 2.0f;

// Reverse swells.
constexpr float kSwellLevel = 0.9f;
constexpr float kSwellLengthSec = 1.6f;
constexpr float kSwellMinGapSec = 2.5f;

// The bed breathes slowly with the playing.
constexpr float kBedAttackMs = 1200.0f;
constexpr float kBedReleaseMs = 4500.0f;
constexpr float kBedHighPassHz = 140.0f;

// Bloom pad.
constexpr float kBloomAttackSec = 0.7f;  // per stage: ~1.5 s to swell in fully
constexpr float kBloomReleaseSec = 2.2f; // per stage: rings on for several seconds
constexpr float kBloomLearnSec = 0.6f;

// Grains.
constexpr float kGrainGain = 1.4f;

// Key resonators (Tune): the bloom's strongest partials, retuned a few times a
// second, pinged by the one-shots. They ring briefly: a pitched knock, gone in
// well under a second.
constexpr float kRetuneSec = 0.2f;
constexpr int kTuneBands = 6;
constexpr float kTuneLowHz = 150.0f;
constexpr float kTuneHighHz = 1500.0f;
constexpr float kTuneDecaySec = 0.12f;
constexpr float kTunedDryDuck = 0.75f; // at full Tune the dry one-shot click is mostly replaced by its ring

// Counter-melody: each note's pitch comes from the partials it added (strings already
// ringing underneath are ignored), and is only trusted when one pitch explains most of them.
constexpr float kMinPitchSalience = 0.45f; // share of the new partials one pitch must explain
constexpr float kMinPitchHz = 70.0f, kMaxPitchHz = 2000.0f;
constexpr float kHarmonyKeyWeight = 0.15f; // how much the pad's harmony informs the key, per retune
constexpr float kChromaLowHz = 80.0f, kChromaHighHz = 2000.0f;

// Nature: 0.5 is unity, 1.0 is +6 dB on the field recordings and one-shots.
constexpr float kNatureMaxGain = 2.0f;

// Reverb.
constexpr float kReverbDecaySec = 5.5f; // nominal; the in-loop damping makes mids decay in ~3.5 s
constexpr float kReverbPreDelayMs = 45.0f;
constexpr float kReverbDampingHz = 5500.0f;

// Ducking: each pick dips the pad and the reverb return, which then bloom back.
constexpr float kDuckDecaySec = 0.35f;
constexpr float kDuckSmoothMs = 6.0f;
constexpr float kBloomDuckDepth = 0.45f;
constexpr float kReverbDuckDepth = 0.5f;

// Bus routing: direct level and reverb send per layer.
constexpr float kOneShotDirect = 0.55f, kOneShotSend = 0.8f;
constexpr float kBedDirect = 1.0f, kBedSend = 0.12f;
constexpr float kBloomDirect = 1.0f, kBloomSend = 0.35f;
constexpr float kSwellDirect = 0.5f, kSwellSend = 1.0f;
constexpr float kGrainDirect = 0.6f, kGrainSend = 0.8f;
constexpr float kTuneDirect = 0.7f, kTuneSend = 0.8f;
constexpr float kWhistleDirect = 0.7f, kWhistleSend = 0.8f;
constexpr float kCallDirect = 0.6f, kCallSend = 0.35f;
constexpr float kCallFarDirect = 0.3f, kCallFarSend = 1.0f;
} // namespace

void OvergrowEngine::SetPoolCapacities (int oneShots, int beds, int calls) noexcept
{
    oneShots_.Pool().SetCapacity (oneShots);
    bedPool_.SetCapacity (beds);
    calls_.Pool().SetCapacity (calls);
}

SamplePool& OvergrowEngine::PoolFor (PoolId pool) noexcept
{
    return pool == PoolId::Beds ? bedPool_ : (pool == PoolId::Calls ? calls_.Pool() : oneShots_.Pool());
}

void OvergrowEngine::Init (float sampleRate, uint32_t seed)
{
    const bool rateChanged = sampleRate != sampleRate_;
    sampleRate_ = sampleRate > 0.0f ? sampleRate : 48000.0f;
    rng_.Seed (seed);

    envelope_.Init (sampleRate_);
    transientEnvelope_.Init (sampleRate_);
    transientEnvelope_.SetAttackMs (kTransientAttackMs);
    transientEnvelope_.SetReleaseMs (kTransientReleaseMs);
    onsets_.Init (sampleRate_);

    oneShots_.Init (sampleRate_); // stops voices -> releases references
    oneShots_.SetPaletteSize (kPaletteSize);
    oneShots_.SetVariation (0.5f, 0.006f);

    calls_.Init (sampleRate_);
    calls_.SetPaletteSize (kCallPaletteSize);
    calls_.SetVariation (0.9f, 0.01f);
    callFarLpL_ = callFarLpR_ = Biquad::Lowpass (kCallFarLowpassHz, sampleRate_);
    samplesSinceCall_ = int64_t (1) << 40;
    activity_ = 0.0f;
    callLevel_ = 0.0f;

    for (BedPlayer* layer : { &bed_, &bedB_ })
    {
        layer->SetPool (&bedPool_);
        layer->Init (sampleRate_);
        layer->SetGainSmoothingMs (kBedAttackMs, kBedReleaseMs);
        layer->SetMaxLoops (kBedMaxLoops);
    }
    bed_.SetPartner (&bedB_);
    bedB_.SetPartner (&bed_);
    bedHpL_ = bedHpR_ = Biquad::Highpass (kBedHighPassHz, sampleRate_);

    bloom_.Init (sampleRate_, 0, seed ^ 0x51u);
    bloom_.SetSwellTimes (kBloomAttackSec, kBloomReleaseSec);
    bloom_.SetLearnTime (kBloomLearnSec);
    bloom_.SetGate (-32.0f, 0.3f);
    bloom_.SetShimmer (0.0f);
    bloom_.SetDiffusion (0.12f);

    swell_.Init (sampleRate_, 2.5f);
    swell_.SetLengthSec (kSwellLengthSec);

    grains_.Init (sampleRate_, 1.5f, seed ^ 0x6A41u); // short: grains of the previous chord fade quickly
    tuneRes_.Init (sampleRate_);
    tuneRes_.SetDecaySec (kTuneDecaySec);
    pitch_.Init (sampleRate_);
    whistle_.Init (sampleRate_, seed ^ 0x3157u);
    pitchPending_ = false;
    oneShotEq_.Init (sampleRate_);
    bedEq_.Init (sampleRate_);
    callEq_.Init (sampleRate_);
    callFarEq_.Init (sampleRate_);
    wear_.Init (sampleRate_, seed ^ 0x7A9Eu);
    tuneCount_ = 0;
    samplesUntilRetune_ = 0;
    tuneMix_ = 0.0f;
    natureLevel_ = kNatureMaxGain * Clamp01 (params_.natureAmount);
    wearIdle_ = false;

    reverb_.Init (sampleRate_);
    reverb_.SetDecaySec (kReverbDecaySec);
    reverb_.SetPreDelayMs (kReverbPreDelayMs);
    reverb_.SetDampingHz (kReverbDampingHz);
    reverb_.SetInputFilters (250.0f, 5000.0f);

    duck_ = duckSmoothed_ = 0.0f;
    duckDecay_ = OnePoleCoeff (kDuckDecaySec * 1000.0f, sampleRate_);
    duckSmoothCoeff_ = OnePoleCoeff (kDuckSmoothMs, sampleRate_);
    samplesSinceOneShot_ = samplesSinceSwell_ = int64_t (1) << 40;
    samplesUntilPaletteRotation_ = static_cast<int64_t> (kPaletteRotateSec * sampleRate_);
    samplesUntilCallRotation_ = static_cast<int64_t> (kCallPaletteRotateSec * sampleRate_);
    swellPanSign_ = 1.0f;

    SweepGraveyard();

    if (rateChanged)
    {
        // Samples were conditioned for the old rate; the loader re-sends them.
        for (int p = 0; p < kNumPools; ++p)
            RetireWholePool (PoolFor (static_cast<PoolId> (p)));
        SweepGraveyard();
    }

    macroSmoothed_ = params_.macro;
    textureGainTarget_ = DbToGain (params_.textureGainDb);
    textureGain_ = textureGainTarget_;
    SetParams (params_);
    oneShotEq_.Reset(); // start at the current settings, no sweep
    bedEq_.Reset();
    callEq_.Reset();
    callFarEq_.Reset();
    guitarSend_ = Clamp01 (params_.guitarSend);
    spaceMix_ = MacroMapping::ReverbMix (macroSmoothed_) * 2.0f * Clamp01 (params_.spaceAmount);
    PublishTelemetry();
}

void OvergrowEngine::SetParams (const EngineParams& params) noexcept
{
    params_ = params;
    envelope_.SetAttackMs (Clamp (params.attackMs, 0.1f, 500.0f));
    envelope_.SetReleaseMs (Clamp (params.releaseMs, 1.0f, 5000.0f));
    onsets_.SetThresholdDb (params.thresholdDb);
    for (BedPlayer* layer : { &bed_, &bedB_ })
    {
        layer->SetChangeIntervalSec (params.bedIntervalSec);
        layer->SetCrossfadeSec (params.crossfadeSec);
    }
    textureGainTarget_ = DbToGain (params.textureGainDb);
    tuneRes_.SetBody (params.tuneBody);
    for (SampleEq* eq : { &oneShotEq_, &bedEq_, &callEq_, &callFarEq_ })
    {
        eq->SetLowCut (params.eqLowCutHz);
        eq->SetGains (params.eqLowDb, params.eqMidDb, params.eqHighDb);
    }
}

void OvergrowEngine::Process (const float* input, float* wetL, float* wetR, int numFrames) noexcept
{
    HandleCommands();

    for (int offset = 0; offset < numFrames; offset += kMaxChunk)
    {
        const int n = std::min (kMaxChunk, numFrames - offset);
        ProcessChunk (input + offset, wetL + offset, wetR + offset, n);
    }

    SweepGraveyard();
    PublishTelemetry();
}

void OvergrowEngine::ProcessChunk (const float* input, float* wetL, float* wetR, int numFrames) noexcept
{
    const auto n = static_cast<float> (numFrames);
    macroSmoothed_ += (params_.macro - macroSmoothed_) * (1.0f - std::exp (-n / (kMacroSmoothingSec * sampleRate_)));
    if (std::fabs (params_.macro - macroSmoothed_) < 1.0e-4f)
        macroSmoothed_ = params_.macro; // settle exactly, so Overgrow = 0 really means "dry"

    const float m = params_.macro;
    const float thresholdDb = params_.thresholdDb;
    const float velocityRange = std::max (kVelocityTopDb - thresholdDb, 6.0f);

    // --- Analysis: envelopes + onsets -> one-shots, swells, ducking ----------------
    const float oneShotChance = MacroMapping::TriggerProbability (m);
    const auto oneShotGap = static_cast<int64_t> (MacroMapping::OneShotMinGapSec (m) * sampleRate_);
    const float swellChance = Clamp01 (params_.swellAmount) * MacroMapping::SwellProbability (m) * (m > 0.0f ? 1.0f : 0.0f);
    const auto swellGap = static_cast<int64_t> (kSwellMinGapSec * sampleRate_);
    const float natureTarget = kNatureMaxGain * Clamp01 (params_.natureAmount);
    float* duckBus = buses_[kDuck];

    pitch_.Push (input, numFrames);

    for (int i = 0; i < numFrames; ++i)
    {
        envelope_.Process (input[i]);
        float strength = 0.0f;

        if (onsets_.Process (transientEnvelope_.Process (input[i]), strength))
        {
            ++onsetCount_;
            const float velocity = Clamp01 ((GainToDb (strength) - thresholdDb) / velocityRange);

            bloom_.NoteOnset();
            duck_ = std::max (duck_, 0.4f + 0.6f * velocity);

            // Read this note's pitch once its first ~85 ms are in, against what was ringing before.
            pitch_.MarkOnset (numFrames - i);
            pitchPending_ = true;
            pitchCountdown_ = static_cast<int64_t> (pitch_.NoteDelaySamples()) + i;
            pitchVelocity_ = velocity;

            // Accent-weighted and spaced: soft notes rarely trigger, hard ones usually do.
            if (oneShotChance > 0.0f && natureTarget > 0.0f && samplesSinceOneShot_ >= oneShotGap
                && rng_.Next01() < oneShotChance * (0.35f + 0.65f * velocity))
            {
                if (oneShots_.Trigger (kOneShotLevel * (0.4f + 0.6f * velocity), rng_))
                {
                    ++triggerCount_;
                    samplesSinceOneShot_ = 0;
                }
            }

            if (swellChance > 0.0f && samplesSinceSwell_ >= swellGap
                && rng_.Next01() < swellChance * (0.4f + 0.6f * velocity))
            {
                const float pan = swellPanSign_ * (0.2f + 0.25f * rng_.Next01());
                if (swell_.Trigger (kSwellLevel, pan, static_cast<uint32_t> (i)))
                {
                    ++swellCount_;
                    samplesSinceSwell_ = 0;
                    swellPanSign_ = -swellPanSign_;
                }
            }
        }

        ++samplesSinceOneShot_;
        ++samplesSinceSwell_;
        duck_ *= duckDecay_;
        duckBus[i] = duck_;
    }

    // --- The counter-melody hears each note ---------------------------------------------
    if (pitchPending_)
    {
        pitchCountdown_ -= numFrames;
        if (pitchCountdown_ <= 0)
        {
            pitchPending_ = false;
            float hz = 0.0f, salience = 0.0f;
            if (pitch_.EstimateNewNote (hz, salience) && salience >= kMinPitchSalience && hz >= kMinPitchHz && hz <= kMaxPitchHz)
                whistle_.OnMelodyNote (69.0f + 12.0f * std::log2 (hz / 440.0f), pitchVelocity_);
        }
    }

    samplesUntilPaletteRotation_ -= numFrames;
    if (samplesUntilPaletteRotation_ <= 0)
    {
        oneShots_.RotatePalette (rng_);
        samplesUntilPaletteRotation_ = static_cast<int64_t> (kPaletteRotateSec * sampleRate_);
    }
    samplesUntilCallRotation_ -= numFrames;
    if (samplesUntilCallRotation_ <= 0)
    {
        calls_.RotatePalette (rng_);
        samplesUntilCallRotation_ = static_cast<int64_t> (kCallPaletteRotateSec * sampleRate_);
    }

    // The bed and the bloom open with the (user-shaped) envelope.
    const float openRange = std::max (kOpenTopDb - thresholdDb, 6.0f);
    const float open = Clamp01 ((GainToDb (envelope_.Value()) - thresholdDb) / openRange);

    // --- Wildlife: calls at random times, places and distances --------------------------
    {
        const float chunkSec = n / sampleRate_;
        const float target = open > 0.05f ? 1.0f : 0.0f;
        const float tau = target > activity_ ? kActivityRiseSec : kActivityFallSec;
        activity_ += (target - activity_) * (1.0f - std::exp (-chunkSec / tau));

        const float wildlife = Clamp01 (params_.wildlifeAmount);
        const float rate = MacroMapping::CallRate (m) * std::pow (wildlife, 1.2f) * activity_ * (m > 0.0f ? 1.0f : 0.0f);
        samplesSinceCall_ += numFrames;
        if (rate > 0.0f && samplesSinceCall_ >= static_cast<int64_t> (kCallMinGapSec * sampleRate_)
            && rng_.Next01() < rate * chunkSec)
        {
            // Mostly somewhere in the trees, sometimes close by.
            const float distance = 0.1f + 0.9f * rng_.Next01() * rng_.Next01() + 0.3f * rng_.Next01();
            const float d = Clamp01 (distance);
            const float gain = kCallLevel * (1.0f - 0.45f * d) * (0.75f + 0.25f * rng_.Next01());
            if (calls_.Trigger (gain, rng_, d))
            {
                ++callCount_;
                samplesSinceCall_ = 0;
                lastCallDistance_ = d;
                lastCallId_ = calls_.LastSample()->id; // just started: its voice holds it
            }
        }
    }
    // --- Retune the resonators to what the bloom has learned -------------------------
    samplesUntilRetune_ -= numFrames;
    if (samplesUntilRetune_ <= 0)
    {
        samplesUntilRetune_ = static_cast<int64_t> (kRetuneSec * sampleRate_);
        int count = bloom_.TopPartials (tuneHz_, kTuneBands, kTuneLowHz, kTuneHighHz);

        // Thin harmony (a single note): add octaves above for a fuller ring.
        for (int i = 0, found = count; i < found && count < 4; ++i)
        {
            const float octave = tuneHz_[i] * 2.0f;
            bool present = octave >= 2.0f * kTuneHighHz;
            for (int j = 0; j < count && ! present; ++j)
                present = std::fabs (tuneHz_[j] / octave - 1.0f) < 0.03f;
            if (! present)
                tuneHz_[count++] = octave;
        }

        if (count > 0)
        {
            tuneRes_.SetFrequencies (tuneHz_, count);
            tuneCount_ = count;
        }

        // The current harmony guides the counter-melody (and, while playing, its key).
        float chroma[12];
        bloom_.Chroma (chroma, kChromaLowHz, kChromaHighHz);
        whistle_.SetHarmony (chroma, open > 0.1f ? kHarmonyKeyWeight : 0.0f);

        // Tonal hits and calls land on notes of the key the counter-melody has learned.
        const KeyEstimator& key = whistle_.Key();
        oneShots_.SetKey (key.Known() ? key.Root() : -1, key.Minor());
        calls_.SetKey (key.Known() ? key.Root() : -1, key.Minor());
    }

    // --- Layer targets ---------------------------------------------------------------

    const float bedLevel = MacroMapping::BedMaxGain (macroSmoothed_) * natureTarget;
    bed_.SetGainTarget (open);
    bed_.SetLevel (bedLevel * kBedLayerAGain);
    bedB_.SetGainTarget (open);
    bedB_.SetLevel (bedLevel * kBedLayerBGain);
    bloom_.SetTarget (Clamp01 (params_.bloomAmount) * MacroMapping::BloomLevel (macroSmoothed_) * open);
    grains_.SetDensity (Clamp01 (params_.grainAmount) * MacroMapping::GrainDensity (m) * open * (m > 0.0f ? 1.0f : 0.0f));
    grains_.SetGain (kGrainGain);

    // --- Render the layers ------------------------------------------------------------
    for (int b = 0; b < kSendL; ++b)
        std::fill (buses_[b], buses_[b] + numFrames, 0.0f);

    oneShots_.Process (buses_[kOneL], buses_[kOneR], numFrames);
    bed_.Process (buses_[kBedL], buses_[kBedR], numFrames, rng_);
    bedB_.Process (buses_[kBedL], buses_[kBedR], numFrames, rng_);
    calls_.Process (buses_[kCallL], buses_[kCallR], numFrames, buses_[kCallFarL], buses_[kCallFarR]);
    oneShotEq_.Process (buses_[kOneL], buses_[kOneR], numFrames);
    bedEq_.Process (buses_[kBedL], buses_[kBedR], numFrames);
    callEq_.Process (buses_[kCallL], buses_[kCallR], numFrames);
    callFarEq_.Process (buses_[kCallFarL], buses_[kCallFarR], numFrames);
    {
        // Wildlife level (Wildlife 0.5 = unity, 1 = +6 dB); distant calls lose their highs.
        const float callTarget = 2.0f * Clamp01 (params_.wildlifeAmount);
        const float callStep = (callTarget - callLevel_) / n;
        float g = callLevel_;
        for (int i = 0; i < numFrames; ++i)
        {
            g += callStep;
            buses_[kCallFarL][i] = callFarLpL_.Process (buses_[kCallFarL][i]) * g;
            buses_[kCallFarR][i] = callFarLpR_.Process (buses_[kCallFarR][i]) * g;
            buses_[kCallL][i] *= g;
            buses_[kCallR][i] *= g;
        }
        callLevel_ = callTarget;
    }
    bloom_.Process (input, open, buses_[kBloomL], buses_[kBloomR], numFrames);
    swell_.Process (input, buses_[kSwellL], buses_[kSwellR], numFrames);
    grains_.Process (input, buses_[kGrainL], buses_[kGrainR], numFrames);

    for (int i = 0; i < numFrames; ++i)
    {
        buses_[kBedL][i] = bedHpL_.Process (buses_[kBedL][i]);
        buses_[kBedR][i] = bedHpR_.Process (buses_[kBedR][i]);
    }

    // Nature level on the one-shots (the bed's level is set above and ramped by the player).
    const float natureStep = (natureTarget - natureLevel_) / n;
    {
        float g = natureLevel_;
        for (int i = 0; i < numFrames; ++i)
        {
            g += natureStep;
            buses_[kOneL][i] *= g;
            buses_[kOneR][i] *= g;
        }
        natureLevel_ = natureTarget;
    }

    // The one-shots ping the key resonators.
    tuneRes_.Process (buses_[kOneL], buses_[kOneR], buses_[kTuneL], buses_[kTuneR], numFrames);

    // The whistled counter-melody.
    whistle_.SetLevel (2.0f * Clamp01 (params_.whistleAmount) * MacroMapping::WhistleLevel (macroSmoothed_));
    whistle_.Process (buses_[kWhistleL], buses_[kWhistleR], numFrames);

    const float tuneTarget = tuneCount_ > 0 ? Clamp01 (params_.tuneAmount) : 0.0f;
    const float tuneStep = (tuneTarget - tuneMix_) / n;

    // --- Reverb sends ------------------------------------------------------------------
    const float sendTarget = Clamp01 (params_.guitarSend);
    const float sendStep = (sendTarget - guitarSend_) / n;
    float tune = tuneMix_;
    for (int i = 0; i < numFrames; ++i)
    {
        guitarSend_ += sendStep;
        tune += tuneStep;
        const float guitar = input[i] * guitarSend_;
        const float oneSend = kOneShotSend * (1.0f - 0.5f * tune);
        const float tuneSend = kTuneSend * tune;
        buses_[kSendL][i] = buses_[kOneL][i] * oneSend + buses_[kBedL][i] * kBedSend
                          + buses_[kBloomL][i] * kBloomSend + buses_[kSwellL][i] * kSwellSend
                          + buses_[kGrainL][i] * kGrainSend + buses_[kTuneL][i] * tuneSend
                          + buses_[kWhistleL][i] * kWhistleSend + buses_[kCallL][i] * kCallSend
                          + buses_[kCallFarL][i] * kCallFarSend + guitar;
        buses_[kSendR][i] = buses_[kOneR][i] * oneSend + buses_[kBedR][i] * kBedSend
                          + buses_[kBloomR][i] * kBloomSend + buses_[kSwellR][i] * kSwellSend
                          + buses_[kGrainR][i] * kGrainSend + buses_[kTuneR][i] * tuneSend
                          + buses_[kWhistleR][i] * kWhistleSend + buses_[kCallR][i] * kCallSend
                          + buses_[kCallFarR][i] * kCallFarSend + guitar;
    }
    guitarSend_ = sendTarget;

    reverb_.Process (buses_[kSendL], buses_[kSendR], buses_[kRevL], buses_[kRevR], numFrames);

    // --- Mix -----------------------------------------------------------------------------
    const float spaceTarget = MacroMapping::ReverbMix (macroSmoothed_) * 2.0f * Clamp01 (params_.spaceAmount);
    const float spaceStep = (spaceTarget - spaceMix_) / n;
    const float wetMaster = MacroMapping::WetMaster (macroSmoothed_);
    const float gainCoeff = OnePoleCoeff (kTextureGainSmoothingSec * 1000.0f, sampleRate_);

    tune = tuneMix_;
    for (int i = 0; i < numFrames; ++i)
    {
        tune += tuneStep;
        const float oneDirect = kOneShotDirect * (1.0f - kTunedDryDuck * tune);
        const float tuneDirect = kTuneDirect * tune;
        duckSmoothed_ = duckBus[i] + duckSmoothCoeff_ * (duckSmoothed_ - duckBus[i]);
        textureGain_ = textureGainTarget_ + gainCoeff * (textureGain_ - textureGainTarget_);
        spaceMix_ += spaceStep;

        const float bloomGain = kBloomDirect * (1.0f - kBloomDuckDepth * duckSmoothed_);
        const float reverbGain = spaceMix_ * (1.0f - kReverbDuckDepth * duckSmoothed_);
        const float master = textureGain_ * wetMaster;

        const float l = buses_[kOneL][i] * oneDirect + buses_[kBedL][i] * kBedDirect
                      + buses_[kBloomL][i] * bloomGain + buses_[kSwellL][i] * kSwellDirect
                      + buses_[kGrainL][i] * kGrainDirect + buses_[kTuneL][i] * tuneDirect
                      + buses_[kWhistleL][i] * kWhistleDirect + buses_[kCallL][i] * kCallDirect
                      + buses_[kCallFarL][i] * kCallFarDirect + buses_[kRevL][i] * reverbGain;
        const float r = buses_[kOneR][i] * oneDirect + buses_[kBedR][i] * kBedDirect
                      + buses_[kBloomR][i] * bloomGain + buses_[kSwellR][i] * kSwellDirect
                      + buses_[kGrainR][i] * kGrainDirect + buses_[kTuneR][i] * tuneDirect
                      + buses_[kWhistleR][i] * kWhistleDirect + buses_[kCallR][i] * kCallDirect
                      + buses_[kCallFarR][i] * kCallFarDirect + buses_[kRevR][i] * reverbGain;

        wetL[i] = l * master;
        wetR[i] = r * master;
    }

    spaceMix_ = spaceTarget;
    tuneMix_ = tuneTarget;

    // Tape wear on the whole wet layer. At Overgrow = 0 the layer is exact zeros.
    if (wetMaster > 0.0f)
    {
        wear_.SetAmount (params_.wearAmount);
        wear_.Process (wetL, wetR, numFrames);
        wearIdle_ = false;
    }
    else if (! wearIdle_)
    {
        wear_.Reset();
        wearIdle_ = true;
    }
    if (std::fabs (textureGain_ - textureGainTarget_) < 1.0e-6f)
        textureGain_ = textureGainTarget_;
    if (duckSmoothed_ < 1.0e-6f && duck_ < 1.0e-6f)
        duckSmoothed_ = duck_ = 0.0f;
}

void OvergrowEngine::HandleCommands() noexcept
{
    for (int handled = 0; handled < kMaxCommandsPerBlock; ++handled)
    {
        const EngineCommand* next = commands_.Peek();
        if (next == nullptr)
            break;

        SamplePool& pool = PoolFor (next->pool);
        const int graveSlotsNeeded = next->type == EngineCommand::Type::ClearPool ? pool.Size() : 1;

        if (kGraveyardSize - graveyardCount_ < graveSlotsNeeded)
            break; // wait for the loader to collect retired samples

        const EngineCommand cmd = *next;
        commands_.Discard();

        if (cmd.type == EngineCommand::Type::ClearPool)
        {
            RetireWholePool (pool);
            if (cmd.pool == PoolId::Beds)
            {
                bed_.RequestChange(); // switch to the new material as soon as it arrives
                bedB_.RequestChange();
            }
        }
        else if (cmd.sample != nullptr)
        {
            if (cmd.sample->playBudget > 0)
                ++budgetedReceived_[static_cast<int> (cmd.pool)];
            if (cmd.sample->sampleRate != sampleRate_ || cmd.sample->numFrames < 2)
                Bury (cmd.sample); // conditioned for another rate (in flight during a rate change)
            else if (Sample* displaced = pool.Insert (cmd.sample))
                Bury (displaced);
        }
    }
}

void OvergrowEngine::Bury (Sample* sample) noexcept
{
    if (graveyardCount_ < kGraveyardSize)
        graveyard_[graveyardCount_++] = sample;
    else if (sample->playRefs == 0)
        (void) retired_.Push (sample); // HandleCommands() reserves room, so this is a last resort
}

void OvergrowEngine::SweepGraveyard() noexcept
{
    int kept = 0;
    for (int i = 0; i < graveyardCount_; ++i)
    {
        Sample* s = graveyard_[i];
        if (s->playRefs == 0 && retired_.Push (s))
            continue;
        graveyard_[kept++] = s;
    }
    graveyardCount_ = kept;
}

void OvergrowEngine::RetireWholePool (SamplePool& pool) noexcept
{
    Sample* taken[SamplePool::kMaxSlots];
    const int n = pool.TakeAll (taken);
    for (int i = 0; i < n; ++i)
        Bury (taken[i]);
}

void OvergrowEngine::PublishTelemetry() noexcept
{
    constexpr auto relaxed = std::memory_order_relaxed;
    telemetry_.blocks.fetch_add (1, relaxed);
    telemetry_.envelope.store (envelope_.Value(), relaxed);
    telemetry_.bedGain.store (bed_.Gain() + bedB_.Gain(), relaxed);
    telemetry_.bloomLevel.store (bloom_.Level(), relaxed);
    telemetry_.onsets.store (onsetCount_, relaxed);
    telemetry_.triggers.store (triggerCount_, relaxed);
    telemetry_.swells.store (swellCount_, relaxed);
    telemetry_.grains.store (grains_.GrainsStarted(), relaxed);
    telemetry_.tuneCount.store (tuneCount_, relaxed);
    telemetry_.keyRoot.store (whistle_.Key().Known() ? whistle_.Key().Root() : -1, relaxed);
    telemetry_.keyMinor.store (whistle_.Key().Minor(), relaxed);
    telemetry_.whistleNote.store (whistle_.CurrentNote(), relaxed);
    telemetry_.whistleMoves.store (whistle_.Moves(), relaxed);
    for (int i = 0; i < KeyResonator::kMaxBands; ++i)
        telemetry_.tuneHz[i].store (i < tuneCount_ ? tuneHz_[i] : 0.0f, relaxed);
    telemetry_.bedChanges.store (bed_.CrossfadeCount() + bedB_.CrossfadeCount(), relaxed);
    telemetry_.currentBedId.store (bed_.Current() != nullptr ? bed_.Current()->id : 0u, relaxed);
    telemetry_.secondBedId.store (bedB_.Current() != nullptr ? bedB_.Current()->id : 0u, relaxed);
    telemetry_.bedKind[0].store (bed_.Current() != nullptr ? static_cast<int> (bed_.Current()->kind) : 0, relaxed);
    telemetry_.bedKind[1].store (bedB_.Current() != nullptr ? static_cast<int> (bedB_.Current()->kind) : 0, relaxed);
    telemetry_.bedLayerGain[0].store (bed_.Gain(), relaxed);
    telemetry_.bedLayerGain[1].store (bedB_.Gain(), relaxed);
    telemetry_.calls.store (callCount_, relaxed);
    telemetry_.lastCallId.store (lastCallId_, relaxed);
    telemetry_.lastCallPan.store (calls_.LastPan(), relaxed);
    telemetry_.lastCallDistance.store (lastCallDistance_, relaxed);
    telemetry_.activity.store (activity_, relaxed);
    for (int p = 0; p < kNumPools; ++p)
    {
        const SamplePool& pool = PoolFor (static_cast<PoolId> (p));
        telemetry_.poolSize[p].store (pool.Size(), relaxed);
        int fresh = 0, stock = 0, spent = 0;
        pool.CountFreshness (fresh, stock, spent);
        telemetry_.freshCount[p].store (fresh, relaxed);
        telemetry_.stockCount[p].store (stock, relaxed);
        telemetry_.spentCount[p].store (spent, relaxed);
        telemetry_.budgetedReceived[p].store (budgetedReceived_[p], relaxed);
    }
    telemetry_.activeVoices.store (oneShots_.ActiveVoices(), relaxed);
}

void OvergrowEngine::ReleaseAll (ReleaseFn fn, void* context) noexcept
{
    oneShots_.StopAll();
    calls_.StopAll();
    bed_.StopAll();
    bedB_.StopAll();

    Sample* taken[SamplePool::kMaxSlots];
    for (SamplePool* pool : { &oneShots_.Pool(), &bedPool_, &calls_.Pool() })
    {
        const int n = pool->TakeAll (taken);
        for (int i = 0; i < n; ++i)
            fn (taken[i], context);
    }

    for (int i = 0; i < graveyardCount_; ++i)
        fn (graveyard_[i], context);
    graveyardCount_ = 0;

    EngineCommand cmd;
    while (commands_.Pop (cmd))
        if (cmd.type == EngineCommand::Type::AddSample && cmd.sample != nullptr)
            fn (cmd.sample, context);

    Sample* s = nullptr;
    while (retired_.Pop (s))
        fn (s, context);

    PublishTelemetry();
}

} // namespace overgrow
