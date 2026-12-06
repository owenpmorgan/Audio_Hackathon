// Offline end-to-end test of the real plugin processor:
//   - the loader thread fills the pools from generated test sounds,
//   - a synthetic (Karplus-Strong) guitar is rendered through processBlock(),
//   - processBlock() must never touch the heap (operator new/delete tripwire),
//   - Overgrow = 0 must leave the dry guitar bit-for-bit intact,
//   - a sample-rate change reloads the pools,
//   - the editor can be created and destroyed,
//   - 60 s at the default settings on the starter kit: calls, two different beds, no repeats.
// Writes render_test.wav (and, if the full Sounds folder has more material,
// render_library.wav and render_arpeggio.wav) and listen_default.wav to the output directory for listening.
//
// Usage: overgrow_render_test <Sounds folder> <output dir>

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_events/juce_events.h>

#include "Parameters.h"
#include "PluginProcessor.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <signal.h>

//==============================================================================
namespace
{
thread_local bool tlTrap = false;
std::atomic<int> gTrappedHeapOps { 0 };
} // namespace

void* operator new (std::size_t size)
{
    if (tlTrap)
        ++gTrappedHeapOps;
    if (void* p = std::malloc (size != 0 ? size : 1))
        return p;
    throw std::bad_alloc();
}
void* operator new[] (std::size_t size) { return operator new (size); }
void* operator new (std::size_t size, const std::nothrow_t&) noexcept
{
    if (tlTrap)
        ++gTrappedHeapOps;
    return std::malloc (size != 0 ? size : 1);
}
void* operator new[] (std::size_t size, const std::nothrow_t& nt) noexcept { return operator new (size, nt); }
void operator delete (void* p) noexcept
{
    if (tlTrap && p != nullptr)
        ++gTrappedHeapOps;
    std::free (p);
}
void operator delete[] (void* p) noexcept { operator delete (p); }
void operator delete (void* p, std::size_t) noexcept { operator delete (p); }
void operator delete[] (void* p, std::size_t) noexcept { operator delete (p); }
void operator delete (void* p, const std::nothrow_t&) noexcept { operator delete (p); }
void operator delete[] (void* p, const std::nothrow_t&) noexcept { operator delete (p); }

//==============================================================================
namespace
{
int gFailures = 0;

void check (bool ok, const juce::String& what)
{
    std::printf ("  [%s] %s\n", ok ? " ok " : "FAIL", what.toRawUTF8());
    if (! ok)
        ++gFailures;
}

/** Karplus-Strong guitar phrase: pentatonic notes, varied dynamics, a few rests. */
juce::AudioBuffer<float> makeGuitar (double sampleRate, double seconds, int seed)
{
    juce::AudioBuffer<float> out (1, static_cast<int> (seconds * sampleRate));
    out.clear();
    juce::Random rng (seed);

    const float scale[] = { 82.41f, 98.0f, 110.0f, 123.47f, 146.83f, 164.81f, 196.0f, 220.0f, 246.94f, 293.66f, 329.63f };
    std::vector<float> line;
    float* dst = out.getWritePointer (0);
    int pos = static_cast<int> (0.25 * sampleRate);

    while (pos < out.getNumSamples())
    {
        const float freq = scale[rng.nextInt (11)];
        const float velocity = 0.15f + 0.75f * rng.nextFloat();
        const double noteSeconds = 0.18 + 0.6 * rng.nextDouble();
        const int length = static_cast<int> (noteSeconds * sampleRate);

        // Pluck: low-passed noise burst in a delay line.
        const auto period = static_cast<size_t> (sampleRate / freq);
        line.assign (period, 0.0f);
        float lp = 0.0f;
        for (auto& v : line)
        {
            lp += 0.5f * ((rng.nextFloat() * 2.0f - 1.0f) - lp);
            v = lp * velocity * 0.9f;
        }

        size_t idx = 0;
        for (int i = 0; i < length && pos + i < out.getNumSamples(); ++i)
        {
            const size_t next = (idx + 1) % period;
            const float y = line[idx];
            line[idx] = 0.4985f * (line[idx] + line[next]);
            idx = next;
            const float damp = i > length - 240 ? static_cast<float> (length - i) / 240.0f : 1.0f;
            dst[pos + i] += y * damp;
        }

        pos += length;
        if (rng.nextFloat() < 0.12f)
            pos += static_cast<int> ((0.8 + 1.5 * rng.nextDouble()) * sampleRate); // rest
    }
    return out;
}

/** Slow arpeggios over IV-V-vi-I in Eb (Abmaj7 - Bb - Cm7 - Ebadd9), 72 bpm eighths,
    notes left ringing, then a few seconds of silence to hear the tails. */
juce::AudioBuffer<float> makeArpeggio (double sampleRate, int repeats, double tailSeconds, int seed)
{
    const float chords[4][6] = {
        { 103.83f, 155.56f, 196.00f, 261.63f, 311.13f, 392.00f }, // Abmaj7
        { 116.54f, 174.61f, 233.08f, 293.66f, 349.23f, 466.16f }, // Bb
        { 130.81f, 196.00f, 233.08f, 311.13f, 392.00f, 466.16f }, // Cm7
        { 155.56f, 233.08f, 311.13f, 349.23f, 392.00f, 466.16f }, // Ebadd9
    };
    const int pattern[8] = { 0, 2, 3, 4, 5, 4, 3, 1 };
    const double eighth = 60.0 / 72.0 / 2.0;
    const double bar = 8.0 * eighth;

    const double seconds = 0.25 + repeats * 4 * bar + tailSeconds;
    juce::AudioBuffer<float> out (1, static_cast<int> (seconds * sampleRate));
    out.clear();
    float* dst = out.getWritePointer (0);
    juce::Random rng (seed);
    std::vector<float> line;

    for (int rep = 0; rep < repeats; ++rep)
        for (int c = 0; c < 4; ++c)
            for (int k = 0; k < 8; ++k)
            {
                const double t = 0.25 + (rep * 4 + c) * bar + k * eighth;
                const auto start = static_cast<int> (t * sampleRate);
                const float freq = chords[c][pattern[k]];
                const float velocity = (k == 0 ? 0.75f : 0.3f + 0.3f * rng.nextFloat()) * (rep == repeats - 1 && c == 3 ? 1.1f : 1.0f);
                const auto length = static_cast<int> ((bar - k * eighth + 0.8) * sampleRate); // ring to the next chord

                const auto period = static_cast<size_t> (sampleRate / freq);
                line.assign (period, 0.0f);
                float lp = 0.0f;
                for (auto& v : line)
                {
                    lp += 0.35f * ((rng.nextFloat() * 2.0f - 1.0f) - lp);
                    v = lp * velocity * 0.8f;
                }

                size_t idx = 0;
                for (int i = 0; i < length && start + i < out.getNumSamples(); ++i)
                {
                    const size_t next = (idx + 1) % period;
                    const float y = line[idx];
                    line[idx] = 0.4994f * (line[idx] + line[next]);
                    idx = next;
                    const float damp = i > length - 480 ? static_cast<float> (length - i) / 480.0f : 1.0f;
                    dst[start + i] += y * damp;
                }
            }

    return out;
}

void setParam (OvergrowAudioProcessor& p, const char* id, float plainValue)
{
    auto* param = p.getParameters().getParameter (id);
    param->setValueNotifyingHost (param->convertTo0to1 (plainValue));
}

struct Renderer
{
    OvergrowAudioProcessor& proc;
    int blockSize;
    juce::AudioBuffer<float> block;
    juce::MidiBuffer midi;

    Renderer (OvergrowAudioProcessor& p, int bs) : proc (p), blockSize (bs), block (2, bs) {}

    /** Renders mono `input` (or silence when null) to stereo `output`, with the heap tripwire armed. */
    void render (const juce::AudioBuffer<float>* input, juce::AudioBuffer<float>& output, int numFrames, bool pace = false)
    {
        render (input, output, numFrames, pace, [] {});
    }

    /** Same, calling `afterBlock()` (outside the tripwire) after every processBlock(). */
    template <typename AfterBlock>
    void render (const juce::AudioBuffer<float>* input, juce::AudioBuffer<float>& output, int numFrames, bool pace, AfterBlock&& afterBlock)
    {
        output.setSize (2, numFrames, false, false, false);
        for (int start = 0; start < numFrames; start += blockSize)
        {
            const int n = juce::jmin (blockSize, numFrames - start);
            juce::AudioBuffer<float> view (block.getArrayOfWritePointers(), 2, n);
            view.clear();
            if (input != nullptr)
                view.copyFrom (0, 0, *input, 0, start, n); // mono in on channel 0

            tlTrap = true;
            proc.processBlock (view, midi);
            tlTrap = false;

            for (int ch = 0; ch < 2; ++ch)
                output.copyFrom (ch, start, view, ch, 0, n);

            afterBlock();

            if (pace)
                juce::Thread::sleep (1); // give the loader thread time, like a real-time host
        }
    }

    /** Pump silent blocks until the pools hold `oneShots` / `beds` sounds (or time out). */
    bool waitForPools (int oneShots, int beds, double timeoutSeconds)
    {
        juce::AudioBuffer<float> scratch;
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + timeoutSeconds * 1000.0;
        while (juce::Time::getMillisecondCounterHiRes() < deadline)
        {
            render (nullptr, scratch, blockSize, true);
            const auto& t = proc.getTelemetry();
            if (t.poolSize[0].load() >= oneShots && t.poolSize[1].load() >= beds)
                return true;
        }
        return false;
    }
};

void writeWav (const juce::File& file, const juce::AudioBuffer<float>& audio, double sampleRate)
{
    file.deleteFile();
    juce::WavAudioFormat wav;
    auto stream = file.createOutputStream();
    if (stream == nullptr)
        return;

    const auto options = juce::AudioFormatWriterOptions {}
                             .withSampleRate (sampleRate)
                             .withNumChannels (audio.getNumChannels())
                             .withBitsPerSample (24);
    std::unique_ptr<juce::OutputStream> out (std::move (stream));
    if (auto writer = wav.createWriterFor (out, options))
        writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
}

juce::File makeTestRoot (const juce::File& sounds)
{
    // A root that only sees the generated test sounds, so the test is deterministic.
    auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("overgrow_render_test_root");
    root.deleteRecursively();
    root.createDirectory();
    sounds.getChildFile ("oneshots/generated").createSymbolicLink (root.getChildFile ("oneshots"), true);
    sounds.getChildFile ("beds/generated").createSymbolicLink (root.getChildFile ("beds"), true);
    return root;
}

/** A sound the way the generator leaves it in its pantry: <stem>.wav + <stem>.json with its name. */
void writePantrySound (const juce::File& folder, const juce::String& stem, const juce::String& name, const juce::AudioBuffer<float>& audio)
{
    folder.createDirectory();
    auto* meta = new juce::DynamicObject();
    meta->setProperty ("name", name);
    meta->setProperty ("prompt", name + ", test");
    folder.getChildFile (stem + ".json").replaceWithText (juce::JSON::toString (juce::var (meta)));
    writeWav (folder.getChildFile (stem + ".wav"), audio, 44100.0);
}

juce::AudioBuffer<float> makePing (double rate, double seconds, float hz)
{
    juce::AudioBuffer<float> x (2, static_cast<int> (seconds * rate));
    for (int i = 0; i < x.getNumSamples(); ++i)
    {
        const double t = i / rate;
        const auto v = static_cast<float> (0.5 * std::exp (-t / 0.2) * std::sin (2.0 * juce::MathConstants<double>::pi * hz * t));
        x.setSample (0, i, v);
        x.setSample (1, i, 0.8f * v);
    }
    return x;
}

juce::AudioBuffer<float> makeHiss (double rate, double seconds, int seed)
{
    juce::Random rng (seed);
    juce::AudioBuffer<float> x (2, static_cast<int> (seconds * rate));
    float lp[2] {};
    for (int i = 0; i < x.getNumSamples(); ++i)
        for (int ch = 0; ch < 2; ++ch)
        {
            lp[ch] += 0.05f * (rng.nextFloat() * 2.0f - 1.0f - lp[ch]);
            x.setSample (ch, i, 0.6f * lp[ch]);
        }
    return x;
}

int countFiles (const juce::File& dir, const juce::String& pattern)
{
    return dir.isDirectory() ? dir.getNumberOfChildFiles (juce::File::findFiles, pattern) : 0;
}

int countAudioFiles (const juce::File& dir)
{
    int n = 0;
    for (const auto& e : juce::RangedDirectoryIterator (dir, true, "*.wav", juce::File::findFiles, juce::File::FollowSymlinks::noCycles))
        n += e.getFile().getFileName().startsWithChar ('.') ? 0 : 1;
    return n;
}

} // namespace

//==============================================================================
int main (int argc, char* argv[])
{
    if (argc < 3)
    {
        std::printf ("usage: overgrow_render_test <Sounds folder> <output dir>\n");
        return 2;
    }

    juce::ScopedJuceInitialiser_GUI juceInit;
    const juce::File sounds (juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]));
    const juce::File outDir (juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]));
    outDir.createDirectory();

    // Keep every test away from the user's real generator (~/Library/Application Support/Overgrow/Generator).
    const auto genRoot = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("overgrow_render_test_generator");
    genRoot.deleteRecursively();
    genRoot.createDirectory();
    ::setenv ("OVERGROW_GENERATOR_ROOT", genRoot.getFullPathName().toRawUTF8(), 1);
    ::setenv ("OVERGROW_GENERATOR_BACKEND", "fake", 1);

    const int genShots = countAudioFiles (sounds.getChildFile ("oneshots/generated"));
    const int genBeds = countAudioFiles (sounds.getChildFile ("beds/generated"));
    std::printf ("Generated test sounds: %d one-shots, %d beds\n", genShots, genBeds);
    if (genShots == 0 || genBeds == 0)
    {
        std::printf ("Missing generated sounds; run tools/generate_test_sounds.py first.\n");
        return 1;
    }

    constexpr double kRate = 48000.0;
    constexpr int kBlock = 480; // deliberately not a power of two, and larger than the engine chunk

    auto proc = std::make_unique<OvergrowAudioProcessor>();

    // Mono guitar in, stereo out.
    juce::AudioProcessor::BusesLayout layout;
    layout.inputBuses.add (juce::AudioChannelSet::mono());
    layout.outputBuses.add (juce::AudioChannelSet::stereo());
    check (proc->setBusesLayout (layout), "mono -> stereo layout accepted");

    proc->setSoundFolder (makeTestRoot (sounds));
    proc->prepareToPlay (kRate, kBlock);
    Renderer r (*proc, kBlock);

    std::printf ("\nLoading pools\n");
    const int wantShots = juce::jmin (genShots, proc->getPoolCapacity (overgrow::PoolId::OneShots));
    const int wantBeds = juce::jmin (genBeds, proc->getPoolCapacity (overgrow::PoolId::Beds));
    check (r.waitForPools (wantShots, wantBeds, 20.0),
           "pools filled by the loader thread (" + juce::String (proc->getTelemetry().poolSize[0].load()) + " one-shots, "
               + juce::String (proc->getTelemetry().poolSize[1].load()) + " beds)");

    const auto guitar = makeGuitar (kRate, 24.0, 1234);
    juce::AudioBuffer<float> out;

    // --- Overgrow = 0: dry guitar must come out untouched ------------------------
    std::printf ("\nOvergrow = 0\n");
    setParam (*proc, overgrow::params::kOvergrow, 0.0f);
    r.render (nullptr, out, static_cast<int> (0.5 * kRate)); // let the knob smoothing settle
    const int dryFrames = static_cast<int> (6.0 * kRate);
    r.render (&guitar, out, dryFrames);
    float maxDiff = 0.0f;
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < dryFrames; ++i)
            maxDiff = juce::jmax (maxDiff, std::abs (out.getSample (ch, i) - guitar.getSample (0, i)));
    check (maxDiff == 0.0f, "output equals the dry guitar on both channels (max diff " + juce::String (maxDiff) + ")");
    check (proc->getTelemetry().triggers.load() == 0, "no one-shots fired");

    // --- Overgrow = 1: textures react to playing -----------------------------------
    std::printf ("\nOvergrow = 1\n");
    setParam (*proc, overgrow::params::kOvergrow, 1.0f);
    setParam (*proc, overgrow::params::kBedInterval, 5.0f);
    setParam (*proc, overgrow::params::kCrossfade, 2.0f);
    const auto onsetsBefore = proc->getTelemetry().onsets.load();
    const auto bedChangesBefore = proc->getTelemetry().bedChanges.load();
    r.render (&guitar, out, guitar.getNumSamples());

    const auto& t = proc->getTelemetry();
    const auto onsets = t.onsets.load() - onsetsBefore;
    check (onsets > 20, "onsets detected in the phrase: " + juce::String (onsets));
    check (t.triggers.load() >= onsets * 3 / 10 && t.triggers.load() <= onsets,
           "one-shots are accent-weighted and spaced: " + juce::String (t.triggers.load()) + " of " + juce::String (onsets) + " onsets");
    check (t.swells.load() >= 2, "reverse swells fired: " + juce::String (t.swells.load()));
    check (t.grains.load() > 20, "grains scattered: " + juce::String (t.grains.load()));
    check (t.tuneCount.load() > 0, "resonators tuned to " + juce::String (t.tuneCount.load()) + " notes, strongest "
                                       + juce::String (t.tuneHz[0].load(), 1) + " Hz");
    check (t.bedChanges.load() - bedChangesBefore >= 3, "bed crossfaded " + juce::String (t.bedChanges.load() - bedChangesBefore) + " times");
    // The phrase uses E G A B D only: E minor or its relative, G major.
    const int keyRoot = t.keyRoot.load();
    check ((keyRoot == 4 && t.keyMinor.load()) || (keyRoot == 7 && ! t.keyMinor.load()),
           "key heard as E minor / G major (root " + juce::String (keyRoot) + (t.keyMinor.load() ? " minor)" : " major)"));
    check (t.whistleMoves.load() >= 4, "counter-melody moved " + juce::String (t.whistleMoves.load()) + " times");

    bool finite = true;
    float peak = 0.0f;
    double diffEnergy = 0.0;
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < out.getNumSamples(); ++i)
        {
            const float v = out.getSample (ch, i);
            finite = finite && std::isfinite (v);
            peak = juce::jmax (peak, std::abs (v));
            const double d = v - guitar.getSample (0, i);
            diffEnergy += d * d;
        }
    check (finite, "no NaN/Inf in the output");
    check (peak < 1.0f, "output stays below 0 dBFS: " + juce::String (juce::Decibels::gainToDecibels (peak), 1) + " dBFS");
    check (diffEnergy > 1.0, "textures were added on top of the guitar");

    // The pad keeps ringing after the phrase: render 3 s of silence.
    juce::AudioBuffer<float> after;
    r.render (nullptr, after, static_cast<int> (3.0 * kRate));
    check (after.getRMSLevel (0, static_cast<int> (0.5 * kRate), static_cast<int> (0.5 * kRate)) > 1.0e-4f,
           "bloom and space ring on after the guitar stops");
    writeWav (outDir.getChildFile ("render_test.wav"), out, kRate);
    writeWav (outDir.getChildFile ("render_test_input.wav"), guitar, kRate);

    // --- Sample-rate change: pools are reloaded at the new rate --------------------
    std::printf ("\nSample-rate change to 44.1 kHz\n");
    proc->prepareToPlay (44100.0, kBlock);
    check (r.waitForPools (wantShots, wantBeds, 20.0), "pools reloaded at the new rate");
    r.render (&guitar, out, static_cast<int> (3.0 * 44100.0));

    // --- Editor ---------------------------------------------------------------------
    std::printf ("\nEditor\n");
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor (proc->createEditor());
        check (editor != nullptr && editor->getWidth() > 0, "editor created (" + juce::String (editor->getWidth()) + "x" + juce::String (editor->getHeight()) + ")");
        juce::Image snapshot = editor->createComponentSnapshot (editor->getLocalBounds());
        check (snapshot.isValid(), "editor paints");
        auto savePng = [&] (const juce::Image& image, const char* name)
        {
            const auto png = outDir.getChildFile (name);
            png.deleteFile();
            if (auto stream = png.createOutputStream())
            {
                juce::PNGImageFormat format;
                format.writeImageToStream (image, *stream);
            }
        };
        savePng (snapshot, "editor.png");

        // The other pages.
        for (const auto& [tabName, file] : { std::pair<const char*, const char*> { "nature", "editor_nature.png" }, { "feel", "editor_feel.png" } })
        {
            juce::Button* tab = nullptr;
            for (auto* child : editor->getChildren())
                if (auto* button = dynamic_cast<juce::Button*> (child);
                    button != nullptr && button->getButtonText().trim().equalsIgnoreCase (tabName))
                    tab = button;
            check (tab != nullptr, juce::String (tabName) + " tab exists");
            if (tab != nullptr)
            {
                tab->setToggleState (true, juce::sendNotificationSync);
                savePng (editor->createComponentSnapshot (editor->getLocalBounds()), file);
            }
        }
    }

    // --- Presets set the sound knobs ---------------------------------------------------
    std::printf ("\nPresets\n");
    {
        const auto& list = overgrow::params::presets();
        int whistling = -1;
        for (size_t i = 0; i < list.size(); ++i)
            if (juce::String (list[i].name) == "Whistling Forest")
                whistling = static_cast<int> (i);
        check (whistling > 0, "Whistling Forest preset exists");
        proc->applyPreset (whistling);
        auto value = [&] (const char* id) { return proc->getParameters().getRawParameterValue (id)->load(); };
        check (std::abs (value (overgrow::params::kWhistles) - 0.9f) < 1.0e-3f && std::abs (value (overgrow::params::kNature) - 0.65f) < 1.0e-3f,
               "Whistling Forest applied (whistles " + juce::String (value (overgrow::params::kWhistles), 2) + ")");
        proc->applyPreset (0);
        bool defaults = true;
        for (auto* param : proc->getParameters().processor.getParameters())
            if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (param);
                ranged != nullptr && ranged->getParameterID() != overgrow::params::kOvergrow && ranged->getParameterID() != overgrow::params::kBedInterval
                && ranged->getParameterID() != overgrow::params::kCrossfade)
                defaults = defaults && std::abs (ranged->getValue() - ranged->getDefaultValue()) < 1.0e-4f;
        check (defaults, "Default preset restores the default sound");
    }

    // --- Full library (whatever Sounds/ links to), for listening -----------------------
    const int libShots = countAudioFiles (sounds.getChildFile ("oneshots"));
    const int libBeds = countAudioFiles (sounds.getChildFile ("beds"));
    if (libShots > genShots || libBeds > genBeds)
    {
        std::printf ("\nFull library (%d one-shots, %d beds)\n", libShots, libBeds);
        proc->prepareToPlay (kRate, kBlock);
        proc->setSoundFolder (sounds);
        setParam (*proc, overgrow::params::kOvergrow, 0.7f);
        setParam (*proc, overgrow::params::kBedInterval, 8.0f);
        check (r.waitForPools (juce::jmin (libShots, 32), juce::jmin (libBeds, 6), 60.0), "library pools filled");
        r.render (&guitar, out, guitar.getNumSamples());
        writeWav (outDir.getChildFile ("render_library.wav"), out, kRate);

        // A musical demo at the default settings: slow arpeggios, then the tails.
        for (auto* id : { overgrow::params::kOvergrow, overgrow::params::kBedInterval })
        {
            auto* param = proc->getParameters().getParameter (id);
            param->setValueNotifyingHost (param->getDefaultValue());
        }
        setParam (*proc, overgrow::params::kOvergrow, 0.6f);
        const auto arpeggio = makeArpeggio (kRate, 2, 8.0, 77);
        r.render (&arpeggio, out, arpeggio.getNumSamples());
        writeWav (outDir.getChildFile ("render_arpeggio.wav"), out, kRate);
        writeWav (outDir.getChildFile ("render_arpeggio_input.wav"), arpeggio, kRate);
    }

    constexpr int kShotPool = static_cast<int> (overgrow::PoolId::OneShots);
    constexpr int kBedPool = static_cast<int> (overgrow::PoolId::Beds);
    constexpr int kCallPool = static_cast<int> (overgrow::PoolId::Calls);

    // Renders the guitar (or silence) in real-time-ish passes until `done` or the timeout.
    const auto renderUntil = [&] (Renderer& rr, bool withGuitar, double timeoutSeconds, auto done) {
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + timeoutSeconds * 1000.0;
        const int pass = static_cast<int> (0.25 * kRate);
        juce::AudioBuffer<float> chunk (1, pass), scratch;
        for (int offset = 0; juce::Time::getMillisecondCounterHiRes() < deadline; offset = (offset + pass) % (guitar.getNumSamples() - pass))
        {
            if (done())
                return true;
            chunk.copyFrom (0, 0, guitar, 0, offset, pass);
            rr.render (withGuitar ? &chunk : nullptr, scratch, pass, true);
        }
        return done();
    };

    const auto wetRms = [&] (const juce::AudioBuffer<float>& rendered) {
        double sum = 0.0;
        const int n = juce::jmin (rendered.getNumSamples(), guitar.getNumSamples());
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < n; ++i)
                sum += juce::square (static_cast<double> (rendered.getSample (ch, i) - guitar.getSample (0, i)));
        return std::sqrt (sum / (2.0 * n));
    };

    const auto prepared = [&] {
        auto p = std::make_unique<OvergrowAudioProcessor>();
        p->setBusesLayout (layout);
        p->setSoundFolder ({}); // the starter kit
        p->prepareToPlay (kRate, kBlock);
        return p;
    };

    // --- Starter kit: no folder, sounds compiled into the plugin -------------------------
    {
        std::printf ("\nStarter kit\n");
        auto kit = prepared();
        Renderer rk (*kit, kBlock);
        const auto& tel = kit->getTelemetry();
        check (kit->isUsingStarterKit(), "no sound folder: the starter kit is used");
        check (rk.waitForPools (6, 3, 30.0), "starter kit decoded from memory (" + juce::String (tel.poolSize[0].load()) + " one-shots, "
                                                 + juce::String (tel.poolSize[1].load()) + " beds, " + juce::String (tel.poolSize[2].load()) + " calls)");
        check (tel.stockCount[kShotPool].load() == tel.poolSize[0].load() && tel.freshCount[kShotPool].load() == 0,
               "starter sounds count as stock (never used up)");
        setParam (*kit, overgrow::params::kOvergrow, 0.7f);
        rk.render (&guitar, out, guitar.getNumSamples());
        writeWav (outDir.getChildFile ("render_starter.wav"), out, kRate);
        check (wetRms (out) > 1.0e-3, "starter kit textures are audible (wet RMS " + juce::String (wetRms (out), 4) + ")");
        check (kit->getCurrentBedName().startsWith ("Starter:"), "bed playing: " + kit->getCurrentBedName());
        check (kit->getSecondBedName().startsWith ("Starter:") && kit->getSecondBedName() != kit->getCurrentBedName(),
               "second bed layer: " + kit->getSecondBedName());
        if (tel.poolSize[kCallPool].load() > 0)
            check (tel.calls.load() > 0, "wildlife calls while playing: " + juce::String (tel.calls.load()));
    }


    // --- Listening: the starter kit at the default settings, 60 s of playing ---------------
    {
        std::printf ("\nListening: starter kit, default settings, 60 s\n");
        auto kit = prepared();
        Renderer rk (*kit, kBlock);
        const auto& tel = kit->getTelemetry();

        // Let the loader decode the whole kit (pool sizes stop growing).
        int stableBlocks = 0, lastTotal = -1;
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 30000.0;
        while (stableBlocks < 100 && juce::Time::getMillisecondCounterHiRes() < deadline)
        {
            juce::AudioBuffer<float> scratch;
            rk.render (nullptr, scratch, kBlock, true);
            const int total = tel.poolSize[0].load() + tel.poolSize[1].load() + tel.poolSize[2].load();
            stableBlocks = (total == lastTotal && tel.poolSize[kBedPool].load() >= 2 && tel.poolSize[kCallPool].load() >= 2) ? stableBlocks + 1 : 0;
            lastTotal = total;
        }
        check (tel.poolSize[kBedPool].load() >= 2 && tel.poolSize[kCallPool].load() >= 2,
               "starter kit loaded (" + juce::String (tel.poolSize[0].load()) + " one-shots, " + juce::String (tel.poolSize[1].load())
                   + " beds, " + juce::String (tel.poolSize[2].load()) + " calls)");
        {
            // While the beds arrived one by one, a layer may have had to share its partner's kind:
            // it moves on within one crossfade (4 s by default). Let that settle.
            juce::AudioBuffer<float> settle;
            rk.render (nullptr, settle, static_cast<int> (6.0 * kRate));
        }

        const auto phrase = makeGuitar (kRate, 60.0, 4321); // E minor pentatonic, with rests
        juce::AudioBuffer<float> heard;
        const uint32_t callsBefore = tel.calls.load();
        uint32_t lastCalls = callsBefore, lastCallId = 0;
        int callRepeats = 0, layerChecks = 0, sameLoop = 0, sameKind = 0, kindChecks = 0;
        juce::StringArray callOrder;
        rk.render (&phrase, heard, phrase.getNumSamples(), false, [&] {
            const uint32_t calls = tel.calls.load();
            if (calls != lastCalls)
            {
                const uint32_t id = tel.lastCallId.load();
                callRepeats += (calls == lastCalls + 1 && id == lastCallId) ? 1 : 0;
                lastCallId = id;
                lastCalls = calls;
                if (callOrder.size() < 12)
                    callOrder.add (kit->getSampleName (id).fromFirstOccurrenceOf ("Starter: ", false, false));
            }
            const uint32_t a = tel.currentBedId.load(), b = tel.secondBedId.load();
            if (a != 0 && b != 0)
            {
                ++layerChecks;
                sameLoop += a == b ? 1 : 0;
                const int ka = tel.bedKind[0].load(), kb = tel.bedKind[1].load();
                if (ka != 0 && kb != 0)
                {
                    ++kindChecks;
                    sameKind += ka == kb ? 1 : 0;
                }
            }
        });

        const uint32_t calls = tel.calls.load() - callsBefore;
        check (calls >= 3, "wildlife calls at the default Wildlife: " + juce::String (calls) + " in 60 s ("
                               + callOrder.joinIntoString (", ") + (calls > 12 ? ", ..." : "") + ")");
        check (callRepeats == 0, "the same call never plays twice in a row (" + juce::String (callRepeats) + " repeats)");
        const int blocks = phrase.getNumSamples() / kBlock;
        check (layerChecks > blocks * 8 / 10, "both bed layers play (" + juce::String (layerChecks) + " of " + juce::String (blocks) + " blocks)");
        check (sameLoop == 0, "the two layers never play the same loop (" + juce::String (sameLoop) + " blocks)");
        check (kindChecks > blocks * 8 / 10 && sameKind == 0,
               "the two layers are different kinds (same kind in " + juce::String (sameKind) + " of " + juce::String (kindChecks) + " blocks)");

        bool listenFinite = true;
        float listenPeak = 0.0f;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < heard.getNumSamples(); ++i)
            {
                const float v = heard.getSample (ch, i);
                listenFinite = listenFinite && std::isfinite (v);
                listenPeak = juce::jmax (listenPeak, std::abs (v));
            }
        check (listenFinite, "no NaN/Inf in the output");
        check (listenPeak < 1.0f, "output stays below 0 dBFS: " + juce::String (juce::Decibels::gainToDecibels (listenPeak), 1) + " dBFS");
        check (wetRms (heard) > 1.0e-3, "the garden is audible (wet RMS " + juce::String (wetRms (heard), 4) + ")");
        writeWav (outDir.getChildFile ("listen_default.wav"), heard, kRate);
        writeWav (outDir.getChildFile ("listen_default_input.wav"), phrase, kRate);

        // Everything up (all the layer knobs at the top): the garden alone stays below 0 dBFS.
        for (auto* id : { overgrow::params::kOvergrow, overgrow::params::kBloom, overgrow::params::kNature, overgrow::params::kWildlife,
                          overgrow::params::kSwell, overgrow::params::kGrains, overgrow::params::kTune, overgrow::params::kWhistles,
                          overgrow::params::kSpace })
            setParam (*kit, id, 1.0f);
        juce::AudioBuffer<float> loudIn (1, static_cast<int> (30.0 * kRate));
        loudIn.copyFrom (0, 0, phrase, 0, static_cast<int> (20.0 * kRate), loudIn.getNumSamples());
        const uint32_t callsBeforeLoud = tel.calls.load();
        rk.render (&loudIn, heard, loudIn.getNumSamples());
        // The dry guitar is never touched, so guitar + garden may go over with a hot input; the garden itself must not.
        float loudPeak = 0.0f, loudWetPeak = 0.0f;
        bool loudFinite = true;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < heard.getNumSamples(); ++i)
            {
                const float v = heard.getSample (ch, i);
                loudFinite = loudFinite && std::isfinite (v);
                loudPeak = juce::jmax (loudPeak, std::abs (v));
                loudWetPeak = juce::jmax (loudWetPeak, std::abs (v - loudIn.getSample (0, i)));
            }
        check (loudFinite && loudWetPeak < 1.0f, "every knob up: " + juce::String (tel.calls.load() - callsBeforeLoud) + " calls in 30 s, garden peak "
                                                     + juce::String (juce::Decibels::gainToDecibels (loudWetPeak), 1) + " dBFS (with the guitar "
                                                     + juce::String (juce::Decibels::gainToDecibels (loudPeak), 1) + " dBFS)");
        writeWav (outDir.getChildFile ("listen_max.wav"), heard, kRate);

        // Everything off (Overgrow = 0), right after all that: the dry guitar comes out bit for bit.
        setParam (*kit, overgrow::params::kOvergrow, 0.0f);
        rk.render (&phrase, heard, static_cast<int> (0.5 * kRate)); // the knob glides to 0
        const int offFrames = static_cast<int> (6.0 * kRate);
        juce::AudioBuffer<float> dryIn (1, offFrames);
        dryIn.copyFrom (0, 0, phrase, 0, static_cast<int> (10.0 * kRate), offFrames);
        rk.render (&dryIn, heard, offFrames);
        float worst = 0.0f;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < offFrames; ++i)
                worst = juce::jmax (worst, std::abs (heard.getSample (ch, i) - dryIn.getSample (0, i)));
        check (worst == 0.0f, "Overgrow off: the dry guitar passes untouched, tails and all (max diff " + juce::String (worst) + ")");
    }

    // --- Stable Audio pantry: fresh sounds replace the stock ones -------------------------
    {
        std::printf ("\nStable Audio pantry (pre-filled, generator not installed)\n");
        // Its own generator folder: the main test processor above is still running and would share the pantry.
        const auto pantryRoot = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("overgrow_render_test_pantry");
        pantryRoot.deleteRecursively();
        pantryRoot.createDirectory();
        ::setenv ("OVERGROW_GENERATOR_ROOT", pantryRoot.getFullPathName().toRawUTF8(), 1);
        const auto pantry = pantryRoot.getChildFile ("pantry");
        constexpr int kShots = 8, kBeds = 2, kCalls = 3;
        for (int i = 0; i < kShots; ++i)
            writePantrySound (pantry.getChildFile ("oneshots"), "100" + juce::String (i) + "-test-drip", "test drip " + juce::String (i + 1),
                              makePing (44100.0, 1.5, 300.0f + 150.0f * static_cast<float> (i)));
        for (int i = 0; i < kBeds; ++i)
            writePantrySound (pantry.getChildFile ("beds"), "100" + juce::String (i) + "-test-stream", "test stream " + juce::String (i + 1),
                              makeHiss (44100.0, 10.0, 7 + i));
        for (int i = 0; i < kCalls; ++i)
            writePantrySound (pantry.getChildFile ("calls"), "100" + juce::String (i) + "-test-bird", "test bird " + juce::String (i + 1),
                              makePing (44100.0, 1.0, 2500.0f + 400.0f * static_cast<float> (i)));

        auto gen = prepared();
        Renderer rg (*gen, kBlock);
        const auto& tel = gen->getTelemetry();
        const bool taken = renderUntil (rg, false, 30.0, [&] {
            return tel.budgetedReceived[kShotPool].load() >= kShots && tel.budgetedReceived[kBedPool].load() >= kBeds
                && tel.budgetedReceived[kCallPool].load() >= kCalls;
        });
        check (taken, "pantry sounds taken into the pools (" + juce::String (tel.budgetedReceived[kShotPool].load()) + " one-shots, "
                          + juce::String (tel.budgetedReceived[kBedPool].load()) + " beds, "
                          + juce::String (tel.budgetedReceived[kCallPool].load()) + " calls)");
        check (countFiles (pantry.getChildFile ("oneshots"), "*") == 0 && countFiles (pantry.getChildFile ("beds"), "*") == 0
                   && countFiles (pantry.getChildFile ("calls"), "*") == 0,
               "taken sounds are deleted from the pantry (with their .json)");
        check (countFiles (pantryRoot.getChildFile ("claimed"), "*") == 0, "nothing left behind in claimed/");
        check (tel.freshCount[kShotPool].load() == kShots, "fresh one-shots in the pool: " + juce::String (tel.freshCount[kShotPool].load()));
        check (countFiles (pantryRoot.getChildFile ("demand"), "*.json") == 0, "silence: the generator is not asked for anything");

        // Playing: fresh beds come in before the stock ones, and the generator is told we play.
        setParam (*gen, overgrow::params::kOvergrow, 0.7f);
        setParam (*gen, overgrow::params::kBedInterval, 3.0f);
        juce::String aiBed;
        renderUntil (rg, true, 40.0, [&] {
            if (gen->getCurrentBedName().startsWith ("AI: "))
                aiBed = gen->getCurrentBedName();
            return aiBed.isNotEmpty();
        });
        check (aiBed.isNotEmpty(), "a fresh generated bed comes in: " + aiBed);
        renderUntil (rg, true, 10.0, [&] { return countFiles (pantryRoot.getChildFile ("demand"), "*.json") == 1; });
        check (countFiles (pantryRoot.getChildFile ("demand"), "*.json") == 1, "playing: a demand file asks the generator for sounds");
        const auto status = gen->getGeneratorStatus();
        check (status.state == overgrow::GeneratorSource::State::NotInstalled,
               "generator state: " + overgrow::GeneratorSource::stateName (status.state));
        check (! pantryRoot.getChildFile ("daemon.log").exists(), "nothing launched without an installed generator");
        check (tel.spentCount[kBedPool].load() >= 1, "a fresh bed is used up once it has played (" + juce::String (tel.spentCount[kBedPool].load()) + ")");

        gen.reset();
        check (countFiles (pantryRoot.getChildFile ("demand"), "*.json") == 0, "closing the plugin withdraws its demand");
        ::setenv ("OVERGROW_GENERATOR_ROOT", genRoot.getFullPathName().toRawUTF8(), 1);
    }

    // --- The real daemon (installed Python env, fake backend: no model needed) ------------
    const auto installed = overgrow::GeneratorSource::defaultRoot();
    if (installed.getChildFile ("venv/bin/python").existsAsFile() && installed.getChildFile ("overgrow_gen.py").getSize() > 0)
    {
        std::printf ("\nGenerator daemon (installed env, fake backend)\n");
        const auto liveRoot = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("overgrow_render_test_daemon");
        liveRoot.deleteRecursively();
        liveRoot.createDirectory();
        installed.getChildFile ("venv").createSymbolicLink (liveRoot.getChildFile ("venv"), true);
        installed.getChildFile ("overgrow_gen.py").copyFileTo (liveRoot.getChildFile ("overgrow_gen.py"));
        ::setenv ("OVERGROW_GENERATOR_ROOT", liveRoot.getFullPathName().toRawUTF8(), 1);

        auto live = prepared();
        Renderer rl (*live, kBlock);
        const auto& tel = live->getTelemetry();
        setParam (*live, overgrow::params::kOvergrow, 0.7f);
        const bool arrived = renderUntil (rl, true, 90.0, [&] {
            return tel.budgetedReceived[kShotPool].load() >= 8 && tel.budgetedReceived[kBedPool].load() >= 2;
        });
        check (liveRoot.getChildFile ("daemon.log").existsAsFile(), "playing started the generator");
        check (arrived, "generated sounds arrived (" + juce::String (tel.budgetedReceived[kShotPool].load()) + " one-shots, "
                            + juce::String (tel.budgetedReceived[kBedPool].load()) + " beds)");
        renderUntil (rl, true, 20.0, [&] { return countFiles (liveRoot.getChildFile ("pantry/oneshots"), "*.wav") >= 4; });
        check (countFiles (liveRoot.getChildFile ("pantry/oneshots"), "*.wav") >= 4,
               "the pantry is kept stocked ahead (" + juce::String (countFiles (liveRoot.getChildFile ("pantry/oneshots"), "*.wav")) + " ready)");
        const auto status = live->getGeneratorStatus();
        check (status.state == overgrow::GeneratorSource::State::Generating || status.state == overgrow::GeneratorSource::State::Ready,
               "generator state: " + overgrow::GeneratorSource::stateName (status.state));
        live.reset();
        check (countFiles (liveRoot.getChildFile ("demand"), "*.json") == 0, "closing the plugin withdraws its demand");

        // It would quit by itself after a few idle minutes; stop it now.
        const auto daemonStatus = [&] { return juce::JSON::parse (liveRoot.getChildFile ("status.json")); };
        if (const int pid = static_cast<int> (daemonStatus()["pid"]); pid > 0)
            ::kill (pid, SIGTERM);
        const auto stopBy = juce::Time::getMillisecondCounterHiRes() + 15000.0;
        while (daemonStatus()["state"].toString() != "stopped" && juce::Time::getMillisecondCounterHiRes() < stopBy)
            juce::Thread::sleep (100);
        check (daemonStatus()["state"].toString() == "stopped", "generator stopped cleanly");
        ::setenv ("OVERGROW_GENERATOR_ROOT", genRoot.getFullPathName().toRawUTF8(), 1);
    }
    else
    {
        std::printf ("\nGenerator daemon: skipped (run generator/setup_generator.sh to install it)\n");
    }

    std::printf ("\nReal-time safety\n");
    check (gTrappedHeapOps.load() == 0, "processBlock() heap operations: " + juce::String (gTrappedHeapOps.load()));

    proc.reset();
    std::printf ("\n%s (%d failure%s)\n", gFailures == 0 ? "PASSED" : "FAILED", gFailures, gFailures == 1 ? "" : "s");
    std::printf ("Renders written to %s\n", outDir.getFullPathName().toRawUTF8());
    return gFailures == 0 ? 0 : 1;
}
