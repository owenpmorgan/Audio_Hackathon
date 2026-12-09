#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "GardenScene.h"
#include "PluginProcessor.h"

#include <array>
#include <functional>

/** Paper, crayon and pencil: Overgrow's hand-drawn controls. */
class OvergrowLookAndFeel : public juce::LookAndFeel_V4
{
public:
    OvergrowLookAndFeel();

    void drawRotarySlider (juce::Graphics&, int x, int y, int width, int height,
                           float sliderPos, float startAngle, float endAngle, juce::Slider&) override;
    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour& backgroundColour,
                               bool isMouseOverButton, bool isButtonDown) override;
    void drawToggleButton (juce::Graphics&, juce::ToggleButton&, bool isMouseOverButton, bool isButtonDown) override;
    void drawComboBox (juce::Graphics&, int width, int height, bool isButtonDown,
                       int buttonX, int buttonY, int buttonW, int buttonH, juce::ComboBox&) override;
    void drawPopupMenuBackground (juce::Graphics&, int width, int height) override;
    juce::Font getTextButtonFont (juce::TextButton&, int buttonHeight) override;
    juce::Font getComboBoxFont (juce::ComboBox&) override;
    juce::Font getPopupMenuFont() override;
    juce::Font getLabelFont (juce::Label&) override;
    void positionComboBoxText (juce::ComboBox&, juce::Label&) override;
    void drawComboBoxTextWhenNothingSelected (juce::Graphics&, juce::ComboBox&, juce::Label&) override;

private:
    void drawFlowerKnob (juce::Graphics&, juce::Rectangle<float> bounds, float value, float angle, bool hover);
};

/**
    Layout:
        header        title, AI sounds, presets
        garden        the animated scene (GardenScene)
        left card     the big Overgrow flower
        right card    tabs: sound (layers + character) / nature (EQ + field recordings) / feel
        status        key and harmony, what is playing, the AI generator
        footer        help line (whatever the mouse is over), sound folder buttons
*/
class OvergrowAudioProcessorEditor : public juce::AudioProcessorEditor,
                                     private juce::Timer
{
public:
    explicit OvergrowAudioProcessorEditor (OvergrowAudioProcessor&);
    ~OvergrowAudioProcessorEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    /** For tools/GardenShots: drives the garden by hand (offline there is no timer). */
    GardenScene& gardenForTesting() noexcept { return garden; }

private:
    struct Knob
    {
        juce::Slider slider;
        juce::Label label;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    };

    struct Section
    {
        const char* title;
        const char* subtitle;
        int page;
        int firstKnob;
        int numKnobs;
        juce::Rectangle<int> header; // set in resized()
    };

    struct HoverHelp : juce::MouseListener
    {
        std::function<void (juce::Component*)> onEnter;
        std::function<void()> onExit;
        void mouseEnter (const juce::MouseEvent& e) override { if (onEnter) onEnter (e.eventComponent); }
        void mouseExit (const juce::MouseEvent&) override { if (onExit) onExit(); }
    };

    static constexpr int kNumKnobs = 21;
    static constexpr int kKnobsPerRow = 6;
    static constexpr int kNumPages = 3;

    void timerCallback() override;
    void setupKnob (Knob& knob, const char* paramId, const juce::String& name, const juce::String& help, juce::Colour colour, bool large = false);
    void showPage (int page);
    void showHelpFor (juce::Component* component);
    void chooseFolder();
    void refreshStatus();
    float param (const char* id) const;

    OvergrowAudioProcessor& audioProcessor;
    OvergrowLookAndFeel lookAndFeel;
    GardenScene garden;

    Knob mainKnob;
    std::array<Knob, kNumKnobs> knobs;
    std::array<Section, 5> sections;
    int page = 0;

    juce::TextButton soundTab { "sound" }, natureTab { "nature" }, feelTab { "feel" };
    juce::ComboBox presetBox;
    juce::TextButton folderButton { "folder..." };
    juce::TextButton reloadButton { "reload" };
    juce::TextButton starterButton { "starter kit" };
    juce::ToggleButton aiButton { "AI sounds" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> aiAttachment;
    juce::Label harmonyLabel, nowLabel, aiLabel, helpLabel;
    std::unique_ptr<juce::FileChooser> chooser;
    HoverHelp hoverHelp;
    juce::String defaultHelp;

    void renderBackground (float scale);
    void drawSnail (juce::Graphics&, juce::Rectangle<float> area);
    void drawHedgehog (juce::Graphics&, juce::Rectangle<float> area, float awake);

    juce::Rectangle<int> leftCard, rightCard, meterArea, statusArea, snailArea, hedgehogArea;
    float hedgehogAwake = 0.0f;
    juce::Image background;      // paper, title, cards, headers: redrawn only on resize, page change or scale change
    float backgroundScale = 0.0f;
    int backgroundPage = -1;
    float meterDb = -90.0f;
    double lastTick = 0.0;
    int statusCountdown = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (OvergrowAudioProcessorEditor)
};
