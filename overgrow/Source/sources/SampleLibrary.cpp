#include "SampleLibrary.h"

namespace overgrow
{

SampleLibrary::SampleLibrary (OvergrowEngine::CommandQueue& commands, OvergrowEngine::RetireQueue& retired, Settings settings)
    : juce::Thread ("Overgrow sample loader"),
      commands_ (commands),
      retired_ (retired),
      settings_ (settings)
{
}

SampleLibrary::~SampleLibrary()
{
    stop();
    discardOutbox();

    const std::lock_guard<std::mutex> lock (pendingMutex_);
    pending_.clear();
}

void SampleLibrary::addSource (std::shared_ptr<SoundSource> source)
{
    jassert (! isThreadRunning());
    sources_.push_back (std::move (source));
    nextServiceMs_.push_back (0.0);
}

void SampleLibrary::start()
{
    startThread (juce::Thread::Priority::low);
}

void SampleLibrary::stop()
{
    signalThreadShouldExit();
    notify();
    stopThread (10000);
}

void SampleLibrary::setTargetSampleRate (double sampleRate)
{
    targetRate_.store (sampleRate);
    notify();
}

void SampleLibrary::requestReload()
{
    reloadRequested_.store (true);
    notify();
}

juce::String SampleLibrary::getSampleName (uint32_t id) const
{
    const std::lock_guard<std::mutex> lock (infoMutex_);
    const auto it = names_.find (id);
    return it != names_.end() ? it->second : juce::String();
}

juce::String SampleLibrary::getLastError() const
{
    const std::lock_guard<std::mutex> lock (infoMutex_);
    return lastError_;
}

void SampleLibrary::releaseSample (Sample* sample, void* context)
{
    static_cast<SampleLibrary*> (context)->destroySample (sample);
}

//==============================================================================
void SampleLibrary::run()
{
    while (! threadShouldExit())
    {
        collectRetired();

        const double rate = targetRate_.load();
        if (rate > 0.0)
        {
            if (reloadRequested_.exchange (false) || ! juce::exactlyEqual (rate, activeRate_))
                performReload (rate);

            flushOutbox();

            // Only produce more when the audio thread has taken what we already made.
            if (outbox_.empty())
            {
                serviceSources();
                conditionPending (4);
                flushOutbox();
            }
        }

        wait (computeWaitMs());
    }
}

void SampleLibrary::submit (DecodedSound sound)
{
    {
        const std::lock_guard<std::mutex> lock (pendingMutex_);
        pending_.push_back (std::move (sound));
    }
    notify();
}

void SampleLibrary::collectRetired()
{
    Sample* sample = nullptr;
    while (retired_.Pop (sample))
        destroySample (sample);
}

void SampleLibrary::performReload (double rate)
{
    activeRate_ = rate;

    discardOutbox();
    {
        const std::lock_guard<std::mutex> lock (pendingMutex_);
        pending_.clear();
    }

    for (int p = 0; p < kNumPools; ++p)
        outbox_.push_back ({ EngineCommand::Type::ClearPool, static_cast<PoolId> (p), nullptr });

    for (size_t i = 0; i < sources_.size(); ++i)
    {
        sources_[i]->reset();
        nextServiceMs_[i] = 0.0;
    }
}

void SampleLibrary::serviceSources()
{
    const double now = juce::Time::getMillisecondCounterHiRes();

    for (size_t i = 0; i < sources_.size() && ! threadShouldExit(); ++i)
    {
        if (now < nextServiceMs_[i])
            continue;

        const int waitMs = sources_[i]->service (*this, settings_.capacities);
        nextServiceMs_[i] = juce::Time::getMillisecondCounterHiRes() + juce::jmax (0, waitMs);
    }
}

void SampleLibrary::conditionPending (int maxItems)
{
    for (int i = 0; i < maxItems && ! threadShouldExit(); ++i)
    {
        DecodedSound sound;
        {
            const std::lock_guard<std::mutex> lock (pendingMutex_);
            if (pending_.empty())
                return;
            sound = std::move (pending_.front());
            pending_.pop_front();
        }

        ConditionSettings cs;
        cs.pool = sound.pool;
        cs.targetSampleRate = static_cast<float> (activeRate_);
        cs.maxSeconds = sound.pool == PoolId::Beds ? settings_.bedMaxSeconds
                      : (sound.pool == PoolId::Calls ? settings_.callMaxSeconds : settings_.oneShotMaxSeconds);

        const char* error = nullptr;
        auto sample = ConditionSound (sound.audio.getArrayOfReadPointers(),
                                      sound.audio.getNumChannels(),
                                      sound.audio.getNumSamples(),
                                      static_cast<float> (sound.sampleRate),
                                      cs,
                                      &error);

        if (sample == nullptr)
        {
            const std::lock_guard<std::mutex> lock (infoMutex_);
            lastError_ = sound.name + ": " + juce::String (error != nullptr ? error : "rejected");
            continue;
        }

        sample->id = nextId_.fetch_add (1);
        sample->playBudget = sound.playBudget;
        sample->pitchHz = sound.pitchHz;
        sample->kind = sound.kind != BedKind::Unknown ? sound.kind : BedKindFromText (sound.name.toRawUTF8());
        {
            const std::lock_guard<std::mutex> lock (infoMutex_);
            names_[sample->id] = sound.name;
        }

        outbox_.push_back ({ EngineCommand::Type::AddSample, sound.pool, sample.release() });
    }
}

void SampleLibrary::flushOutbox()
{
    while (! outbox_.empty() && commands_.Push (outbox_.front()))
        outbox_.pop_front();
}

void SampleLibrary::discardOutbox()
{
    for (const auto& cmd : outbox_)
        if (cmd.type == EngineCommand::Type::AddSample)
            destroySample (cmd.sample);
    outbox_.clear();
}

void SampleLibrary::destroySample (Sample* sample)
{
    if (sample == nullptr)
        return;

    {
        const std::lock_guard<std::mutex> lock (infoMutex_);
        names_.erase (sample->id);
    }
    delete sample;
}

int SampleLibrary::computeWaitMs() const
{
    if (! outbox_.empty())
        return 20; // audio thread hasn't caught up (or isn't running)

    {
        const std::lock_guard<std::mutex> lock (pendingMutex_);
        if (! pending_.empty())
            return 1;
    }

    const double now = juce::Time::getMillisecondCounterHiRes();
    double soonest = now + 50.0;
    for (const double t : nextServiceMs_)
        soonest = juce::jmin (soonest, t);

    return juce::jlimit (1, 50, static_cast<int> (soonest - now));
}

} // namespace overgrow
