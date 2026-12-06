#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <vector>

namespace overgrow::params
{

// IDs are stable: renaming a knob only changes its display name.
inline constexpr const char* kOvergrow = "overgrow";
inline constexpr const char* kBloom = "bloom";          // shown as "Pad"
inline constexpr const char* kNature = "nature";
inline constexpr const char* kWildlife = "wildlife";    // birds, frogs, crickets calling on their own
inline constexpr const char* kSwell = "swell";
inline constexpr const char* kGrains = "grains";
inline constexpr const char* kTune = "tune";
inline constexpr const char* kWhistles = "whistles";
inline constexpr const char* kWear = "wear";
inline constexpr const char* kSpace = "space";          // shown as "Reverb"
inline constexpr const char* kGuitarSpace = "guitarSpace"; // shown as "Guitar Reverb"
inline constexpr const char* kTextureLevel = "textureLevel";
inline constexpr const char* kSensitivity = "sens";     // 0..1, right = reacts to softer playing
inline constexpr const char* kAttack = "attack";
inline constexpr const char* kRelease = "release";
inline constexpr const char* kBedInterval = "bedInterval"; // shown as "Nature Change"
inline constexpr const char* kCrossfade = "crossfade";     // shown as "Nature Fade"
inline constexpr const char* kBody = "body";               // what the Tune resonators are made of
inline constexpr const char* kEqLowCut = "eqLowCut";       // Nature EQ: tone of all the samples
inline constexpr const char* kEqLow = "eqLow";
inline constexpr const char* kEqMid = "eqMid";
inline constexpr const char* kEqHigh = "eqHigh";
inline constexpr const char* kAiSounds = "aiSounds";       // fresh sounds from the local Stable Audio generator

/** Body choices, in the order of the parameter's index. */
inline const juce::StringArray& bodyNames()
{
    static const juce::StringArray names { "Kalimba", "Marimba", "Glass", "Pure" };
    return names;
}

/** The Low Cut knob's lowest setting means no low cut. */
inline constexpr float kLowCutOffHz = 20.0f;

/** Sensitivity knob (0..1) -> onset threshold in dBFS: 0 % = -10 dB (only hard picks), 100 % = -70 dB. */
inline float sensitivityToThresholdDb (float sensitivity) noexcept
{
    return -10.0f - 60.0f * juce::jlimit (0.0f, 1.0f, sensitivity);
}

inline juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
{
    using juce::AudioParameterFloat;
    using juce::AudioParameterFloatAttributes;
    using juce::NormalisableRange;
    using juce::ParameterID;

    // Value -> text, e.g. "3.0 ms", "300 ms", "-6.0 dB". Fewer decimals for bigger numbers.
    auto suffix = [] (const char* unit, int decimalsBelow10 = 1, int decimalsAbove10 = 0, bool sign = false)
    {
        const juce::String u (unit);
        return AudioParameterFloatAttributes()
            .withLabel (u)
            .withStringFromValueFunction ([u, decimalsBelow10, decimalsAbove10, sign] (float v, int)
            {
                const int decimals = std::abs (v) < 10.0f ? decimalsBelow10 : decimalsAbove10;
                auto text = juce::String (v, decimals);
                if (sign && v > 0.0f)
                    text = "+" + text;
                return text + " " + u;
            });
    };

    auto percent = []
    {
        return AudioParameterFloatAttributes()
            .withStringFromValueFunction ([] (float v, int) { return juce::String (juce::roundToInt (v * 100.0f)) + " %"; })
            .withValueFromStringFunction ([] (const juce::String& text) { return text.retainCharacters ("0123456789.").getFloatValue() / 100.0f; });
    };

    auto skewed = [] (float lo, float hi, float centre)
    {
        NormalisableRange<float> range (lo, hi);
        range.setSkewForCentre (centre);
        return range;
    };

    auto amount = [&] (const char* id, int version, const char* name, float defaultValue)
    {
        return std::make_unique<AudioParameterFloat> (ParameterID { id, version }, name, NormalisableRange<float> (0.0f, 1.0f),
                                                      defaultValue, percent());
    };

    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    layout.add (amount (kOvergrow, 1, "Overgrow", 0.5f));

    // Layers
    layout.add (amount (kBloom, 2, "Pad", 0.7f));
    layout.add (amount (kNature, 5, "Nature", 0.5f));
    layout.add (amount (kWildlife, 7, "Wildlife", 0.5f));
    layout.add (amount (kSwell, 2, "Swells", 0.5f));
    layout.add (amount (kGrains, 4, "Grains", 0.4f));
    layout.add (amount (kWhistles, 5, "Whistles", 0.5f));

    // Character
    layout.add (amount (kTune, 4, "Tune", 0.5f));
    layout.add (std::make_unique<juce::AudioParameterChoice> (ParameterID { kBody, 5 }, "Body", bodyNames(), 0));
    layout.add (amount (kWear, 4, "Wear", 0.25f));
    layout.add (amount (kSpace, 2, "Reverb", 0.5f));
    layout.add (amount (kGuitarSpace, 1, "Guitar Reverb", 0.1f));
    layout.add (std::make_unique<AudioParameterFloat> (
        ParameterID { kTextureLevel, 1 }, "Texture Level", NormalisableRange<float> (-24.0f, 6.0f, 0.1f), 0.0f, suffix ("dB", 1, 1, true)));

    // Nature EQ: shapes all the nature samples together (field recordings and hits), never the guitar.
    auto dbKnob = [&] (const char* id, const char* name)
    {
        return std::make_unique<AudioParameterFloat> (ParameterID { id, 5 }, name, NormalisableRange<float> (-12.0f, 12.0f, 0.1f), 0.0f,
                                                      suffix ("dB", 1, 1, true));
    };
    layout.add (std::make_unique<AudioParameterFloat> (
        ParameterID { kEqLowCut, 5 }, "Nature Low Cut", skewed (kLowCutOffHz, 1000.0f, 160.0f), kLowCutOffHz,
        AudioParameterFloatAttributes()
            .withLabel ("Hz")
            .withStringFromValueFunction ([] (float v, int) { return v < kLowCutOffHz + 0.5f ? juce::String ("Off") : juce::String (juce::roundToInt (v)) + " Hz"; })
            .withValueFromStringFunction ([] (const juce::String& text)
            {
                const auto digits = text.retainCharacters ("0123456789.");
                return digits.isEmpty() ? kLowCutOffHz : digits.getFloatValue();
            })));
    layout.add (dbKnob (kEqLow, "Nature Low"));
    layout.add (dbKnob (kEqMid, "Nature Mid"));
    layout.add (dbKnob (kEqHigh, "Nature High"));
    layout.add (std::make_unique<juce::AudioParameterBool> (ParameterID { kAiSounds, 6 }, "AI Sounds", true));

    // Feel
    layout.add (amount (kSensitivity, 5, "Sensitivity", 0.6f));
    layout.add (std::make_unique<AudioParameterFloat> (
        ParameterID { kAttack, 1 }, "Attack", skewed (0.5f, 50.0f, 5.0f), 3.0f, suffix ("ms")));
    layout.add (std::make_unique<AudioParameterFloat> (
        ParameterID { kRelease, 1 }, "Release", skewed (20.0f, 2000.0f, 300.0f), 300.0f, suffix ("ms")));
    layout.add (std::make_unique<AudioParameterFloat> (
        ParameterID { kBedInterval, 1 }, "Nature Change", skewed (4.0f, 120.0f, 30.0f), 40.0f, suffix ("s")));
    layout.add (std::make_unique<AudioParameterFloat> (
        ParameterID { kCrossfade, 1 }, "Nature Fade", NormalisableRange<float> (0.5f, 8.0f, 0.01f), 4.0f, suffix ("s", 1, 1)));

    return layout;
}

//==============================================================================
/** Factory presets: they set the sound knobs and leave Feel, Texture Level and the sound folder alone. */
struct Preset
{
    const char* name;
    float overgrow, pad, nature, swells, grains, whistles, tune, wear, reverb, guitarReverb, wildlife;
};

inline const std::vector<Preset>& presets()
{
    static const std::vector<Preset> list {
        //  name                overgrow pad   nature swells grains whistl tune  wear  reverb guitar wildlife
        { "Default",            0.50f, 0.70f, 0.50f, 0.50f, 0.40f, 0.50f, 0.50f, 0.25f, 0.50f, 0.10f, 0.50f },
        { "Gentle Garden",      0.35f, 0.55f, 0.45f, 0.35f, 0.25f, 0.20f, 0.40f, 0.15f, 0.40f, 0.08f, 0.35f },
        { "Overgrown",          0.80f, 0.80f, 0.65f, 0.70f, 0.60f, 0.55f, 0.60f, 0.30f, 0.60f, 0.15f, 0.70f },
        { "Nature Walk",        0.60f, 0.35f, 0.85f, 0.30f, 0.20f, 0.00f, 0.35f, 0.15f, 0.45f, 0.05f, 0.80f },
        { "Whistling Forest",   0.65f, 0.50f, 0.65f, 0.40f, 0.35f, 0.90f, 0.60f, 0.30f, 0.55f, 0.10f, 0.60f },
        { "Grain Cloud",        0.60f, 0.45f, 0.40f, 0.50f, 0.85f, 0.30f, 0.40f, 0.35f, 0.55f, 0.10f, 0.30f },
        { "Lo-fi Tape",         0.60f, 0.65f, 0.50f, 0.50f, 0.50f, 0.30f, 0.50f, 0.75f, 0.50f, 0.10f, 0.40f },
        { "No Whistles",        0.50f, 0.70f, 0.50f, 0.50f, 0.40f, 0.00f, 0.50f, 0.25f, 0.50f, 0.10f, 0.50f },
    };
    return list;
}

} // namespace overgrow::params
