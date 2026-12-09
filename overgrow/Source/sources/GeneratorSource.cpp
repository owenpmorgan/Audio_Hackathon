#include "GeneratorSource.h"

#include <algorithm>
#include <cmath>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace overgrow
{
namespace
{
constexpr double kDemandEveryMs = 4000.0;    // the generator treats an instance as gone after 20 s
constexpr double kStatusEveryMs = 1000.0;
constexpr double kRelaunchBackoffMs = 60000.0;
constexpr double kStartingGraceMs = 30000.0;
constexpr double kInFlightTimeoutMs = 5000.0; // a delivered sound that never arrived was rejected
constexpr double kAudioStalledMs = 1500.0;    // no audio blocks: the pools are not taking anything

double nowMs() { return juce::Time::getMillisecondCounterHiRes(); }

juce::String keyName (int root)
{
    static const char* const names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    return root >= 0 && root < 12 ? juce::String (names[root]) : juce::String();
}

void writeJsonAtomically (const juce::File& file, const juce::var& value)
{
    juce::TemporaryFile temp (file);
    if (temp.getFile().replaceWithText (juce::JSON::toString (value, true)))
        (void) temp.overwriteTargetFileWithTemporary();
}
} // namespace

GeneratorSource::GeneratorSource (const EngineTelemetry& telemetry, Options options)
    : telemetry_ (telemetry),
      options_ (std::move (options)),
      instanceId_ (juce::Uuid().toDashedString())
{
    if (options_.root == juce::File())
        options_.root = defaultRoot();
    formats_.registerBasicFormats();

    // Sounds an instance claimed but never finished loading (a crash): drop them.
    const auto claimed = root().getChildFile ("claimed");
    for (const auto& f : claimed.findChildFiles (juce::File::findFiles, false, "*"))
        if (f.getLastModificationTime() < juce::Time::getCurrentTime() - juce::RelativeTime::minutes (10))
            f.deleteFile();
}

GeneratorSource::~GeneratorSource()
{
    root().getChildFile ("demand").getChildFile (instanceId_ + ".json").deleteFile();
}

juce::File GeneratorSource::defaultRoot()
{
    // Same place as generator/setup_generator.sh and overgrow_gen.py.
    // (On macOS JUCE's userApplicationDataDirectory is ~/Library, not ~/Library/Application Support.)
   #if JUCE_MAC
    return juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Library/Application Support/Overgrow/Generator");
   #else
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Overgrow/Generator");
   #endif
}

juce::String GeneratorSource::stateName (State state)
{
    switch (state)
    {
        case State::Off: return "off";
        case State::NotInstalled: return "not installed";
        case State::Starting: return "starting";
        case State::Loading: return "loading model";
        case State::Generating: return "generating";
        case State::Ready: return "ready";
        case State::Idle: return "resting";
        case State::Stopped: return "asleep";
        case State::NeedsModel: return "model not downloaded";
        case State::Error: return "error";
    }
    return {};
}

bool GeneratorSource::isInstalled() const
{
    return root().getChildFile ("venv/bin/python").existsAsFile() && root().getChildFile ("overgrow_gen.py").existsAsFile();
}

juce::File GeneratorSource::pantryFolder (PoolId pool) const
{
    return root().getChildFile ("pantry").getChildFile (PoolName (pool));
}

GeneratorSource::Status GeneratorSource::getStatus() const
{
    const std::lock_guard<std::mutex> lock (statusMutex_);
    return status_;
}

void GeneratorSource::setState (State state, const juce::String& message)
{
    const std::lock_guard<std::mutex> lock (statusMutex_);
    status_.state = state;
    status_.message = message;
}

void GeneratorSource::reset()
{
    // The pools were cleared: room is recomputed from the engine's counts, nothing to forget here.
}

//==============================================================================
bool GeneratorSource::daemonRunning() const
{
    // The generator holds an exclusive lock on daemon.lock while it runs.
    const auto path = root().getChildFile ("daemon.lock").getFullPathName();
    const int fd = ::open (path.toRawUTF8(), O_RDONLY);
    if (fd < 0)
        return false;
    const bool free = ::flock (fd, LOCK_SH | LOCK_NB) == 0;
    if (free)
        ::flock (fd, LOCK_UN);
    ::close (fd);
    return ! free;
}

void GeneratorSource::writeDemand (bool active)
{
    const auto file = root().getChildFile ("demand").getChildFile (instanceId_ + ".json");
    if (! active)
    {
        if (demandWritten_)
            file.deleteFile();
        demandWritten_ = false;
        return;
    }

    file.getParentDirectory().createDirectory();
    auto* want = new juce::DynamicObject();
    want->setProperty ("oneshots", options_.wantOneShots);
    want->setProperty ("beds", options_.wantBeds);
    want->setProperty ("calls", options_.wantCalls);

    auto* demand = new juce::DynamicObject();
    demand->setProperty ("instance", instanceId_);
    demand->setProperty ("updated", static_cast<double> (juce::Time::currentTimeMillis()) / 1000.0);
    demand->setProperty ("active", true);
    demand->setProperty ("want", juce::var (want));
    const int key = telemetry_.keyRoot.load (std::memory_order_relaxed);
    if (key >= 0)
    {
        demand->setProperty ("key", keyName (key));
        demand->setProperty ("minor", telemetry_.keyMinor.load (std::memory_order_relaxed));
    }
    writeJsonAtomically (file, juce::var (demand));
    demandWritten_ = true;
}

void GeneratorSource::readDaemonStatus()
{
    const auto parsed = juce::JSON::parse (root().getChildFile ("status.json"));
    const juce::String daemonState = parsed.isObject() ? parsed["state"].toString() : juce::String();
    const juce::String message = parsed.isObject() ? parsed["message"].toString() : juce::String();
    daemonState_ = daemonState;
    daemonUpdated_ = parsed.isObject() ? static_cast<double> (parsed["updated"]) : 0.0;

    State state = State::Stopped;
    const bool running = daemonRunning();
    if (! enabled_.load())
        state = State::Off;
    else if (! isInstalled())
        state = State::NotInstalled;
    else if (running)
    {
        if (daemonState == "loading")
            state = State::Loading;
        else if (daemonState == "generating")
            state = State::Generating;
        else if (daemonState == "ready")
            state = State::Ready;
        else if (daemonState == "idle")
            state = State::Idle;
        else if (daemonState == "error")
            state = State::Error;
        else
            state = State::Starting;
    }
    else if (daemonState == "needs-model")
        state = State::NeedsModel;
    else if (daemonState == "error"
             && static_cast<double> (juce::Time::currentTimeMillis()) / 1000.0 - daemonUpdated_ < 600.0)
        state = State::Error;
    else if (nowMs() - launchedMs_ < kStartingGraceMs)
        state = State::Starting;

    const std::lock_guard<std::mutex> lock (statusMutex_);
    status_.state = state;
    status_.message = message;
    for (int p = 0; p < kNumPools; ++p)
    {
        status_.pantry[p] = pantryFolder (static_cast<PoolId> (p)).getNumberOfChildFiles (juce::File::findFiles, "*.wav");
        status_.delivered[p] = static_cast<int> (delivered_[p]);
    }
    status_.secondsPerBatch = parsed.isObject() ? static_cast<double> (parsed["secondsPerBatch"]) : 0.0;
}

void GeneratorSource::maybeLaunch (double now)
{
    if (! isInstalled() || daemonRunning())
        return;

    const bool requested = launchRequested_.exchange (false);
    if (! requested && (now < nextLaunchMs_ || daemonState_ == "needs-model"))
        return; // back off; after "needs-model" wait until the user asks again (Reload)

    const auto python = root().getChildFile ("venv/bin/python").getFullPathName();
    const auto script = root().getChildFile ("overgrow_gen.py").getFullPathName();

    // Detached: it outlives this call (and this plugin) and stops itself when nobody plays.
    juce::ChildProcess shell;
    const juce::StringArray command { "/bin/sh", "-c",
                                      "nohup \"$0\" \"$1\" --root \"$2\" --backend \"$3\" </dev/null >>\"$2/daemon.log\" 2>&1 &",
                                      python, script, root().getFullPathName(), options_.backend };
    if (shell.start (command, 0))
        shell.waitForProcessToFinish (3000);

    launchedMs_ = now;
    nextLaunchMs_ = now + kRelaunchBackoffMs;
    daemonState_ = "starting";
    setState (State::Starting);
}

int GeneratorSource::roomFor (PoolId pool, const PoolCapacities& capacities, double now)
{
    const int p = static_cast<int> (pool);
    constexpr auto relaxed = std::memory_order_relaxed;

    const uint32_t blocks = telemetry_.blocks.load (relaxed);
    if (blocks != lastBlocks_)
    {
        lastBlocks_ = blocks;
        blocksChangedMs_ = now;
    }
    if (now - blocksChangedMs_ > kAudioStalledMs)
        return 0; // audio is not running, so nothing we send would be taken in yet

    const int size = telemetry_.poolSize[p].load (relaxed);
    const int replaceable = std::max (0, capacities.forPool (pool) - size)
                          + telemetry_.stockCount[p].load (relaxed) + telemetry_.spentCount[p].load (relaxed);

    // Sounds on their way (being conditioned or queued) already have a slot reserved.
    const uint32_t received = telemetry_.budgetedReceived[p].load (relaxed);
    if (received != lastReceived_[p])
    {
        lastReceived_[p] = received;
        receivedChangedMs_[p] = now;
    }
    auto inFlight = static_cast<int> (delivered_[p] - received);
    if (inFlight < 0 || (inFlight > 0 && now - receivedChangedMs_[p] > kInFlightTimeoutMs))
    {
        delivered_[p] = received; // a delivery was rejected on the way: forget it
        receivedChangedMs_[p] = now;
        inFlight = 0;
    }
    return replaceable - inFlight;
}

bool GeneratorSource::deliverOne (SoundSink& sink, PoolId pool)
{
    auto files = pantryFolder (pool).findChildFiles (juce::File::findFiles, false, "*.wav");
    if (files.isEmpty())
        return false;
    std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b) { return a.getFileName() < b.getFileName(); });

    const auto claimedFolder = root().getChildFile ("claimed");
    claimedFolder.createDirectory();

    for (int i = 0; i < std::min (3, files.size()); ++i)
    {
        const auto& file = files.getReference (i);
        const auto meta = file.withFileExtension ("json");
        const auto claimed = claimedFolder.getChildFile (instanceId_ + "-" + file.getFileName());
        if (! file.moveFileTo (claimed))
            continue; // another instance took it

        juce::String name = file.getFileNameWithoutExtension();
        const auto info = juce::JSON::parse (meta);
        if (info.isObject() && info["name"].toString().isNotEmpty())
            name = info["name"].toString();
        const double pitchHz = info.isObject() ? static_cast<double> (info["pitchHz"]) : 0.0;
        const juce::String kind = info.isObject() ? info["kind"].toString() : juce::String();
        meta.deleteFile();

        DecodedSound sound;
        bool ok = false;
        if (std::unique_ptr<juce::AudioFormatReader> reader { formats_.createReaderFor (claimed) })
        {
            const auto frames = static_cast<int> (std::min<juce::int64> (reader->lengthInSamples, static_cast<juce::int64> (60.0 * reader->sampleRate)));
            const int channels = juce::jlimit (1, 2, static_cast<int> (reader->numChannels));
            if (frames > 0 && reader->sampleRate > 0.0)
            {
                sound.audio.setSize (channels, frames);
                ok = reader->read (&sound.audio, 0, frames, 0, true, channels > 1);
                sound.sampleRate = reader->sampleRate;
            }
        }
        claimed.deleteFile(); // used: it now lives in the pool until something fresher replaces it

        if (! ok)
            continue;
        sound.pool = pool;
        sound.name = "AI: " + name;
        sound.playBudget = pool == PoolId::Beds ? options_.bedBudget
                         : (pool == PoolId::Calls ? options_.callBudget : options_.oneShotBudget);
        sound.pitchHz = pool != PoolId::Beds ? static_cast<float> (pitchHz) : 0.0f; // the engine tunes it as it plays
        sound.kind = BedKindFromText (kind.isNotEmpty() ? kind.toRawUTF8() : name.toRawUTF8());
        sink.submit (std::move (sound));
        ++delivered_[static_cast<int> (pool)];
        receivedChangedMs_[static_cast<int> (pool)] = nowMs();
        return true;
    }
    return false;
}

int GeneratorSource::service (SoundSink& sink, const PoolCapacities& capacities)
{
    const double now = nowMs();
    const bool enabled = enabled_.load();

    // Playing = the host transport runs, or you played a note in the last minute.
    const uint32_t onsets = telemetry_.onsets.load (std::memory_order_relaxed);
    if (onsets != lastOnsets_)
    {
        lastOnsets_ = onsets;
        lastNoteMs_ = now;
    }
    const bool playing = hostPlaying_.load (std::memory_order_relaxed) || now - lastNoteMs_ < options_.activeHoldSeconds * 1000.0;
    const bool active = enabled && playing;

    if (active != demandActive_ || now >= nextDemandMs_)
    {
        writeDemand (active);
        demandActive_ = active;
        nextDemandMs_ = now + kDemandEveryMs;
    }
    if (active && options_.autoLaunch)
        maybeLaunch (now);
    if (now >= nextStatusMs_)
    {
        readDaemonStatus();
        nextStatusMs_ = now + kStatusEveryMs;
    }
    {
        const std::lock_guard<std::mutex> lock (statusMutex_);
        status_.playing = playing;
    }

    if (wasEnabled_ && ! enabled && onSwitchedOff)
        onSwitchedOff();
    wasEnabled_ = enabled;
    if (! enabled)
        return 250;

    // Beds first (a fresh field recording matters most at the start), then wildlife, then hits.
    for (const PoolId pool : { PoolId::Beds, PoolId::Calls, PoolId::OneShots })
        if (roomFor (pool, capacities, now) > 0 && deliverOne (sink, pool))
            return 10;
    return 200;
}

} // namespace overgrow
