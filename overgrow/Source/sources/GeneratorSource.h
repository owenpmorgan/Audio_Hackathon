#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

#include "OvergrowEngine.h"
#include "SoundSource.h"

#include <atomic>
#include <functional>
#include <mutex>

namespace overgrow
{

/**
    Fresh sounds from the local Stable Audio generator (generator/overgrow_gen.py).

    The generator is a separate process that keeps a "pantry" of freshly made
    sounds on disk, shared by every Overgrow instance:

        <root>/pantry/{oneshots,beds,calls}/<name>.wav (+ <name>.json: prompt, pitch, kind)
        <root>/demand/<instance>.json       this instance: "I'm being played, keep N ready"
        <root>/status.json                  the generator's state

    This source
      - tells the generator when you are playing (host transport running, or a
        note in the last minute); it only generates while someone plays, and
        quits on its own after a few idle minutes;
      - starts the generator when it is needed and not running;
      - takes a sound from the pantry (claims it by renaming it, then deletes
        the file) whenever a pool has room: an empty slot, a stock sound, or a
        fresh sound that has been used up. Each delivered sound gets a play
        budget, after which the pools prefer something newer;
      - passes on the pitch the generator measured for tonal hits and calls (the
        engine plays them onto the nearest note of your key) and what kind of
        texture each bed is (water, air, rain, life), so the two bed layers differ.

    Everything left in the pantry survives the session, so the next one starts
    with fresh material right away. Without the generator installed, Overgrow
    just plays its stock sounds.
*/
class GeneratorSource : public SoundSource
{
public:
    enum class State
    {
        Off,          // switched off by the user
        NotInstalled, // no generator environment found
        Starting,     // launched, waiting for it to report
        Loading,      // loading the model
        Generating,   // making sounds
        Ready,        // someone is playing and the pantry is full
        Idle,         // running, nobody playing
        Stopped,      // not running (it quits when idle); restarts when you play
        NeedsModel,   // model not downloaded (Hugging Face license / login)
        Error
    };

    struct Status
    {
        State state = State::Stopped;
        juce::String message;
        int pantry[kNumPools] {};    // ready on disk
        int delivered[kNumPools] {}; // taken by this instance since it started
        double secondsPerBatch = 0.0;
        bool playing = false;
    };

    struct Options
    {
        juce::File root;               // empty = defaultRoot()
        juce::String backend = "stable-audio"; // "fake" for tests
        uint16_t oneShotBudget = 3;    // plays before a generated one-shot counts as used up
        uint16_t bedBudget = 1;        // a bed is used up after it has been brought in once
        uint16_t callBudget = 2;       // a bird song is heard twice at most, then makes way
        int wantOneShots = 24;         // pantry stock to keep ready
        int wantBeds = 6;
        int wantCalls = 16;
        double activeHoldSeconds = 60.0; // keep generating this long after your last note
        bool autoLaunch = true;
    };

    GeneratorSource (const EngineTelemetry& telemetry, Options options);
    ~GeneratorSource() override;

    static juce::File defaultRoot();
    static juce::String stateName (State state);

    /** Any thread. Off: nothing is taken from the pantry and the generator is told to rest. */
    void setEnabled (bool enabled) noexcept { enabled_.store (enabled); }
    bool isEnabled() const noexcept { return enabled_.load(); }

    /** Audio thread is fine: host transport running. */
    void setHostPlaying (bool playing) noexcept { hostPlaying_.store (playing, std::memory_order_relaxed); }

    /** Allow an immediate (re)launch attempt, e.g. after the user installed the model. */
    void requestLaunch() noexcept { launchRequested_.store (true); }

    /** Called on the library thread when the source gets switched off (set before the library starts). */
    std::function<void()> onSwitchedOff;

    Status getStatus() const;

    bool isInstalled() const;

    juce::String getName() const override { return "Stable Audio"; }
    void reset() override;
    int service (SoundSink& sink, const PoolCapacities& capacities) override;

private:
    juce::File root() const { return options_.root; }
    juce::File pantryFolder (PoolId pool) const;
    bool daemonRunning() const;
    void writeDemand (bool active);
    void readDaemonStatus();
    void maybeLaunch (double nowMs);
    int roomFor (PoolId pool, const PoolCapacities& capacities, double nowMs);
    bool deliverOne (SoundSink& sink, PoolId pool);
    void setState (State state, const juce::String& message = {});

    const EngineTelemetry& telemetry_;
    Options options_;
    const juce::String instanceId_;
    juce::AudioFormatManager formats_;

    std::atomic<bool> enabled_ { true };
    std::atomic<bool> hostPlaying_ { false };
    std::atomic<bool> launchRequested_ { false };

    // Library thread only
    uint32_t lastOnsets_ = 0;
    double lastNoteMs_ = -1.0e12;
    double nextDemandMs_ = 0.0, nextStatusMs_ = 0.0, nextLaunchMs_ = 0.0;
    bool demandActive_ = false;
    bool wasEnabled_ = true;
    bool demandWritten_ = false;
    uint32_t delivered_[kNumPools] {};
    uint32_t lastReceived_[kNumPools] {};
    double receivedChangedMs_[kNumPools] {};
    uint32_t lastBlocks_ = 0;
    double blocksChangedMs_ = 0.0;
    double launchedMs_ = -1.0e12;
    juce::String daemonState_;
    double daemonUpdated_ = 0.0;

    mutable std::mutex statusMutex_;
    Status status_;

    JUCE_DECLARE_NON_COPYABLE (GeneratorSource)
};

} // namespace overgrow
