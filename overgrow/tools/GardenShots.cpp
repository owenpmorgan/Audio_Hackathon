// Renders Overgrow's editor in a set of hand-made states to PNGs, and times painting.
// Offline there is no timer and no audio: the garden is driven with made-up
// GardenScene::Inputs (knob values, bed kinds, calls landing, notes played...).
//
// Usage: overgrow_garden_shots <output dir> [scale]
//   scale 2 (default) renders like a Retina screen.

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_events/juce_events.h>

#include "GardenScene.h"
#include "Parameters.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <signal.h>
#include <unistd.h>

namespace
{
using namespace overgrow::params;

// overgrow::BedKind
constexpr int kUnknown = 0, kWater = 1, kAir = 2, kRain = 3, kLife = 4;

struct State
{
    explicit State (const char* n) : name (n) {}
    const char* name;
    int page = 0;
    std::map<const char*, float> knobs; // normalised 0..1
    int bedA = kAir, bedB = kWater;
    bool playing = true;
    int keyRoot = 4;      // E
    bool minor = false;
    float callsPerSecond = -1.0f; // < 0: from Wildlife
};

const std::map<const char*, float> kDefaults {
    { kOvergrow, 0.5f }, { kBloom, 0.7f }, { kNature, 0.5f }, { kWildlife, 0.5f }, { kSwell, 0.5f },
    { kGrains, 0.4f }, { kWhistles, 0.5f }, { kTune, 0.5f }, { kWear, 0.25f }, { kSpace, 0.5f },
};

float knob (const State& s, const char* id)
{
    if (auto it = s.knobs.find (id); it != s.knobs.end())
        return it->second;
    for (const auto& [k, v] : kDefaults)
        if (juce::String (k) == id)
            return v;
    return 0.5f;
}

void setParam (OvergrowAudioProcessor& p, const char* id, float normalised)
{
    if (auto* param = p.getParameters().getParameter (id))
        param->setValueNotifyingHost (normalised);
}

GardenScene::Inputs inputsFor (const State& s)
{
    GardenScene::Inputs in;
    in.macro = knob (s, kOvergrow);
    in.nature = knob (s, kNature);
    in.wildlife = knob (s, kWildlife);
    in.pad = knob (s, kBloom);
    in.swells = knob (s, kSwell);
    in.grains = knob (s, kGrains);
    in.whistles = knob (s, kWhistles);
    in.tune = knob (s, kTune);
    in.wear = knob (s, kWear);
    in.space = knob (s, kSpace);
    in.activity = s.playing ? 1.0f : 0.0f;
    in.padLevel = s.playing ? 0.5f : 0.1f;
    in.bedKind[0] = s.bedA;
    in.bedKind[1] = s.bedB;
    in.bedGain[0] = s.bedA != kUnknown ? 0.85f : 0.0f;
    in.bedGain[1] = s.bedB != kUnknown ? 0.6f : 0.0f;
    in.keyRoot = s.keyRoot;
    in.minor = s.minor;
    return in;
}

/** Runs the garden for `seconds` at 30 fps, with made-up events, ending on a call landing if any. */
void simulate (GardenScene& garden, const State& s, GardenScene::Inputs& in, float seconds, juce::Random& rng,
               std::function<void()> perFrame = {})
{
    const float dt = 1.0f / 30.0f;
    const float callRate = s.callsPerSecond >= 0.0f ? s.callsPerSecond : 0.9f * in.wildlife * in.wildlife * (s.playing ? 1.0f : 0.3f);
    const int frames = static_cast<int> (seconds * 30.0f);
    float noteClock = 0.0f, callClock = 0.0f, swellClock = 0.0f, grainClock = 0.0f, whistleClock = 0.0f;
    for (int f = 0; f < frames; ++f)
    {
        const float t = static_cast<float> (f) * dt;
        if (s.playing)
        {
            in.open = 0.5f + 0.5f * std::sin (t * 5.0f);
            if ((noteClock += dt) > 0.4f) { noteClock = 0.0f; ++in.onsets; ++in.triggers; }
            if ((swellClock += dt) > 2.0f && in.swells > 0.01f) { swellClock = 0.0f; ++in.swellCount; }
            if ((grainClock += dt) > 0.3f && in.grains > 0.01f) { grainClock = 0.0f; ++in.grainCount; }
            if ((whistleClock += dt) > 0.5f && in.whistles > 0.01f)
            {
                whistleClock = 0.0f;
                ++in.whistleMoves;
                in.whistleNote = 64 + rng.nextInt (12);
            }
        }
        if (callRate > 0.0f && (callClock += dt) > 1.0f / callRate)
        {
            callClock = 0.0f;
            ++in.calls;
            in.callPan = rng.nextFloat() * 2.0f - 1.0f;
            in.callDistance = rng.nextFloat();
        }
        garden.advance (dt, in);
        if (perFrame)
            perFrame();
    }
}

juce::Image render (juce::Component& c, float scale)
{
    juce::Image image (juce::Image::ARGB, juce::roundToInt (static_cast<float> (c.getWidth()) * scale),
                       juce::roundToInt (static_cast<float> (c.getHeight()) * scale), true);
    juce::Graphics g (image);
    g.addTransform (juce::AffineTransform::scale (scale));
    c.paintEntireComponent (g, true);
    return image;
}

void savePng (const juce::Image& image, const juce::File& file)
{
    file.deleteFile();
    if (auto stream = file.createOutputStream())
    {
        juce::PNGImageFormat format;
        format.writeImageToStream (image, *stream);
    }
}

void showPage (juce::Component& editor, int page)
{
    const char* names[] = { "sound", "nature", "feel" };
    for (auto* child : editor.getChildren())
        if (auto* button = dynamic_cast<juce::Button*> (child); button != nullptr && button->getButtonText() == names[page])
            button->setToggleState (true, juce::sendNotificationSync);
}

double msPerPaint (juce::Component& c, float scale, GardenScene& garden, const State& s, GardenScene::Inputs& in, juce::Random& rng, int frames,
                   juce::Rectangle<int> clip = {})
{
    juce::Image image (juce::Image::ARGB, juce::roundToInt (static_cast<float> (c.getWidth()) * scale),
                       juce::roundToInt (static_cast<float> (c.getHeight()) * scale), true);
    double total = 0.0;
    int n = 0;
    simulate (garden, s, in, static_cast<float> (frames) / 30.0f, rng, [&]
    {
        juce::Graphics g (image);
        g.addTransform (juce::AffineTransform::scale (scale));
        if (! clip.isEmpty())
            g.reduceClipRegion (clip);
        const auto start = std::chrono::steady_clock::now();
        c.paintEntireComponent (g, true);
        total += std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - start).count();
        ++n;
    });
    return total / juce::jmax (1, n);
}
} // namespace

int main (int argc, char* argv[])
{
    if (argc < 2)
    {
        std::printf ("usage: overgrow_garden_shots <output dir> [scale]\n");
        return 2;
    }
    juce::ScopedJuceInitialiser_GUI juceInit;
    const juce::File outDir (juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]));
    outDir.createDirectory();
    const float scale = argc > 2 ? static_cast<float> (std::atof (argv[2])) : 2.0f;

    // Never touch the user's real generator.
    const auto genRoot = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("overgrow_garden_shots_generator");
    genRoot.createDirectory();
    ::setenv ("OVERGROW_GENERATOR_ROOT", genRoot.getFullPathName().toRawUTF8(), 1);
    ::setenv ("OVERGROW_GENERATOR_BACKEND", "fake", 1);

    auto proc = std::make_unique<OvergrowAudioProcessor>();
    std::unique_ptr<juce::AudioProcessorEditor> editorBase (proc->createEditor());
    auto* editor = dynamic_cast<OvergrowAudioProcessorEditor*> (editorBase.get());
    if (editor == nullptr)
        return 1;
    auto& garden = editor->gardenForTesting();

    std::vector<State> states;
    const bool profile = argc > 3 && juce::String (argv[3]) == "profile";
    {
        State s ("zero");
        for (const auto& [k, v] : kDefaults)
            s.knobs[k] = 0.0f;
        s.playing = false;
        s.keyRoot = -1;
        s.bedA = s.bedB = kUnknown;
        states.push_back (s);
    }
    states.push_back (State ("default"));
    {
        State s ("max");
        for (const auto& [k, v] : kDefaults)
            s.knobs[k] = 1.0f;
        s.knobs[kWear] = 0.35f;
        s.bedA = kRain;
        s.bedB = kLife;
        states.push_back (s);
    }
    { State s ("dusk"); s.minor = true; s.keyRoot = 9; s.knobs[kWildlife] = 0.8f; states.push_back (s); }
    { State s ("rain"); s.knobs[kNature] = 1.0f; s.bedA = kRain; s.bedB = kAir; states.push_back (s); }
    { State s ("wind"); s.knobs[kNature] = 1.0f; s.bedA = kAir; s.bedB = kUnknown; states.push_back (s); }
    { State s ("water"); s.knobs[kNature] = 1.0f; s.bedA = kWater; s.bedB = kUnknown; s.knobs[kSwell] = 1.0f; states.push_back (s); }
    { State s ("life"); s.knobs[kNature] = 1.0f; s.bedA = kLife; s.bedB = kWater; states.push_back (s); }
    { State s ("birds"); s.knobs[kWildlife] = 1.0f; s.callsPerSecond = 3.0f; s.knobs[kWhistles] = 1.0f; states.push_back (s); }
    { State s ("wear"); s.knobs[kWear] = 1.0f; states.push_back (s); }
    { State s ("nature_page"); s.page = 1; states.push_back (s); }
    { State s ("feel_page"); s.page = 2; states.push_back (s); }

    if (profile)
    {
        // Paint the busiest garden for ~8 s, for `sample` to look at.
        State s ("max");
        for (const auto& [k, v] : kDefaults)
            s.knobs[k] = 1.0f;
        s.bedA = kRain;
        s.bedB = kLife;
        juce::Random rng (5);
        auto in = inputsFor (s);
        std::printf ("profiling, pid %d\n", getpid());
        std::fflush (stdout);
        msPerPaint (garden, scale, garden, s, in, rng, 600);
        return 0;
    }

    for (const auto& s : states)
    {
        for (const auto& [k, v] : kDefaults)
            setParam (*proc, k, knob (s, k));
        showPage (*editor, s.page);
        juce::Random rng (11);
        auto in = inputsFor (s);
        simulate (garden, s, in, 4.0f, rng);
        savePng (render (*editor, scale), outDir.getChildFile (juce::String (s.name) + ".png"));
        std::printf ("wrote %s.png\n", s.name);
    }

    // Timings: the default and the busiest state, garden alone and the whole editor.
    for (const auto& s : { states[1], states[2] })
    {
        for (const auto& [k, v] : kDefaults)
            setParam (*proc, k, knob (s, k));
        showPage (*editor, 0);
        juce::Random rng (5);
        auto in = inputsFor (s);
        simulate (garden, s, in, 3.0f, rng);
        const double gardenMs = msPerPaint (garden, scale, garden, s, in, rng, 60);
        const double editorMs = msPerPaint (*editor, scale, garden, s, in, rng, 60);
        const double frameMs = msPerPaint (*editor, scale, garden, s, in, rng, 60, garden.getBounds());
        std::printf ("%-8s x%.0f: garden %.2f ms, one animation frame (editor clipped to the garden) %.2f ms, whole editor %.2f ms\n",
                     s.name, scale, gardenMs, frameMs, editorMs);
    }

    editorBase.reset();
    proc.reset();
    return 0;
}
