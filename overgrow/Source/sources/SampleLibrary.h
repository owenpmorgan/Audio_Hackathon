#pragma once

#include <juce_core/juce_core.h>

#include "OvergrowEngine.h"
#include "SampleConditioner.h"
#include "SoundSource.h"

#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace overgrow
{

/**
    Background loader that sits between SoundSources and the audio thread.

        SoundSource(s) --submit()--> [pending, mutex]  --condition-->  [outbox]
            --SpscQueue (lock-free)--> OvergrowEngine (audio thread)
            <--SpscQueue (lock-free)-- retired samples, deleted here

    All decoding, conditioning, allocation and deletion happen on this thread
    (or on threads owned by sources). The audio thread only ever sees finished
    Sample pointers.
*/
class SampleLibrary : private juce::Thread,
                      private SoundSink
{
public:
    struct Settings
    {
        PoolCapacities capacities;
        float oneShotMaxSeconds = 6.0f;
        float bedMaxSeconds = 45.0f;
        float callMaxSeconds = 8.0f;
    };

    SampleLibrary (OvergrowEngine::CommandQueue& commands, OvergrowEngine::RetireQueue& retired, Settings settings);
    ~SampleLibrary() override;

    /** Register sources before start(). */
    void addSource (std::shared_ptr<SoundSource> source);

    void start();
    void stop();

    /** Nothing is delivered until a rate is known. Changing it reloads everything. */
    void setTargetSampleRate (double sampleRate);

    /** Clear the pools and let every source deliver again (e.g. after a folder change). */
    void requestReload();

    /** For sources that produce sounds on their own threads (thread-safe). */
    SoundSink& getSink() noexcept { return *this; }

    juce::String getSampleName (uint32_t id) const;
    juce::String getLastError() const;
    const Settings& getSettings() const noexcept { return settings_; }

    /** Matches OvergrowEngine::ReleaseFn; `context` must be the SampleLibrary. Not realtime-safe. */
    static void releaseSample (Sample* sample, void* context);

private:
    void run() override;
    void submit (DecodedSound sound) override;

    void collectRetired();
    void performReload (double rate);
    void serviceSources();
    void conditionPending (int maxItems);
    void flushOutbox();
    void destroySample (Sample* sample);
    void discardOutbox();
    int computeWaitMs() const;

    OvergrowEngine::CommandQueue& commands_;
    OvergrowEngine::RetireQueue& retired_;
    const Settings settings_;

    std::vector<std::shared_ptr<SoundSource>> sources_;
    std::vector<double> nextServiceMs_;

    std::atomic<double> targetRate_ { 0.0 };
    std::atomic<bool> reloadRequested_ { false };
    double activeRate_ = 0.0; // worker thread only

    mutable std::mutex pendingMutex_;
    std::deque<DecodedSound> pending_;

    std::deque<EngineCommand> outbox_; // worker thread only

    mutable std::mutex infoMutex_;
    std::unordered_map<uint32_t, juce::String> names_;
    juce::String lastError_;

    std::atomic<uint32_t> nextId_ { 1 };

    JUCE_DECLARE_NON_COPYABLE (SampleLibrary)
};

} // namespace overgrow
