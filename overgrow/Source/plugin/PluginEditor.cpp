#include "PluginEditor.h"

#include "Doodle.h"
#include "Parameters.h"

#include <cmath>

using namespace doodle;

namespace
{
constexpr int kWidth = 920;
constexpr int kHeight = 670;
constexpr int kMargin = 16;
constexpr int kSectionHeaderHeight = 20;
constexpr int kKnobRowHeight = 100;
constexpr float kMeterFloorDb = -70.0f;
constexpr float kOpenTopDb = -12.0f; // matches the engine: where the envelope opens the layers fully

const juce::Identifier kColourProperty { "knobColour" };
const juce::Identifier kFlowerProperty { "flower" };

float dbToMeterProportion (float db)
{
    return juce::jlimit (0.0f, 1.0f, (db - kMeterFloorDb) / -kMeterFloorDb);
}

int seedFor (const juce::Component& c)
{
    return static_cast<int> (c.getName().hashCode() & 0xffff) + c.getWidth();
}
} // namespace

//==============================================================================
OvergrowLookAndFeel::OvergrowLookAndFeel()
{
    setColour (juce::Slider::textBoxTextColourId, palette::ink);
    setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    setColour (juce::Slider::textBoxHighlightColourId, palette::butter);
    setColour (juce::Label::textColourId, palette::ink);
    setColour (juce::Label::textWhenEditingColourId, palette::ink);
    setColour (juce::TextEditor::textColourId, palette::ink);
    setColour (juce::TextEditor::backgroundColourId, palette::paper);
    setColour (juce::TextEditor::highlightColourId, palette::butter);
    setColour (juce::CaretComponent::caretColourId, palette::ink);
    setColour (juce::TextButton::textColourOffId, palette::ink);
    setColour (juce::TextButton::textColourOnId, palette::ink);
    setColour (juce::ToggleButton::textColourId, palette::ink);
    setColour (juce::ComboBox::textColourId, palette::ink);
    setColour (juce::ComboBox::arrowColourId, palette::ink);
    setColour (juce::PopupMenu::backgroundColourId, palette::paper);
    setColour (juce::PopupMenu::textColourId, palette::ink);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, palette::butter);
    setColour (juce::PopupMenu::highlightedTextColourId, palette::ink);
    setColour (juce::TooltipWindow::backgroundColourId, palette::paper);
    setColour (juce::TooltipWindow::textColourId, palette::ink);
}

juce::Font OvergrowLookAndFeel::getTextButtonFont (juce::TextButton&, int buttonHeight)
{
    return hand (juce::jmin (17.0f, static_cast<float> (buttonHeight) * 0.62f));
}

juce::Font OvergrowLookAndFeel::getComboBoxFont (juce::ComboBox&) { return hand (16.0f); }
juce::Font OvergrowLookAndFeel::getPopupMenuFont() { return hand (16.0f); }
juce::Font OvergrowLookAndFeel::getLabelFont (juce::Label& label) { return hand (label.getFont().getHeight(), label.getFont().isBold()); }

void OvergrowLookAndFeel::positionComboBoxText (juce::ComboBox& box, juce::Label& label)
{
    label.setBounds (12, 1, box.getWidth() - 34, box.getHeight() - 2);
    label.setFont (getComboBoxFont (box));
}

void OvergrowLookAndFeel::drawComboBoxTextWhenNothingSelected (juce::Graphics& g, juce::ComboBox& box, juce::Label& label)
{
    // JUCE draws this at the label's local bounds; ours sits inset in the box.
    g.setColour (palette::inkSoft);
    g.setFont (getComboBoxFont (box));
    g.drawFittedText (box.getTextWhenNothingSelected(), label.getBounds().reduced (2, 0), label.getJustificationType(), 1, 0.8f);
}

void OvergrowLookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                                            float sliderPos, float startAngle, float endAngle, juce::Slider& slider)
{
    const float side = static_cast<float> (juce::jmin (width, height));
    const auto bounds = juce::Rectangle<float> (side, side).withCentre (juce::Rectangle<int> (x, y, width, height).toFloat().getCentre());
    const float angle = startAngle + sliderPos * (endAngle - startAngle);
    const bool hover = slider.isMouseOverOrDragging();

    if (slider.getProperties()[kFlowerProperty])
    {
        drawFlowerKnob (g, bounds, sliderPos, angle, hover);
        return;
    }

    const auto colourVar = slider.getProperties()[kColourProperty];
    const auto colour = colourVar.isVoid() ? palette::leaf : juce::Colour (static_cast<juce::uint32> (static_cast<juce::int64> (colourVar)));
    const auto centre = bounds.getCentre();
    const float r = side * 0.5f - 3.0f;
    const int seed = seedFor (slider);

    // Dotted track and the crayon arc of the value.
    for (float a = startAngle; a <= endAngle + 1.0e-3f; a += 0.21f)
    {
        const auto p = centre.getPointOnCircumference (r * 0.9f, a);
        g.setColour (palette::ink.withAlpha (0.28f));
        g.fillEllipse (p.x - 1.2f, p.y - 1.2f, 2.4f, 2.4f);
    }
    // Symmetric knobs (the EQ, in dB) grow their arc from the middle.
    const bool bipolar = slider.getMinimum() < 0.0 && std::abs (slider.getMinimum() + slider.getMaximum()) < 1.0e-3 * (slider.getMaximum() - slider.getMinimum());
    const float from = bipolar ? (startAngle + endAngle) * 0.5f : startAngle;
    if (std::abs (angle - from) > 0.02f)
    {
        juce::Path arc;
        arc.addCentredArc (centre.x, centre.y, r * 0.9f, r * 0.9f, 0.0f, juce::jmin (from, angle), juce::jmax (from, angle), true);
        const auto stroke = juce::PathStrokeType (r * 0.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
        g.setColour (hover ? colour.brighter (0.1f) : colour);
        g.strokePath (wobble (arc, 0.8f, seed), stroke);
        g.setColour (colour.darker (0.25f).withAlpha (0.35f));
        g.strokePath (wobble (arc, 1.0f, seed + 9), juce::PathStrokeType (1.2f));
    }

    // The knob: a paper button with a pencil outline and a soft shadow.
    const float fr = r * 0.66f;
    juce::Path face;
    face.addEllipse (juce::Rectangle<float> (2.0f * fr, 2.0f * fr).withCentre (centre));
    juce::Path shadow (face);
    shadow.applyTransform (juce::AffineTransform::translation (1.5f, 2.5f));
    g.setColour (palette::ink.withAlpha (0.14f));
    g.fillPath (shadow);
    scribble (g, face, hover ? palette::paper.brighter (0.2f) : palette::paper, 0.7f, seed, 1.8f, palette::ink, false);

    // The pointer: a little leaf.
    const auto base = centre.getPointOnCircumference (fr * 0.1f, angle);
    const auto tipLeaf = leaf (base, fr * 0.95f, fr * 0.28f, angle - juce::MathConstants<float>::halfPi);
    scribble (g, tipLeaf, colour.darker (0.1f), 0.3f, seed + 3, 1.3f, palette::ink, false);
    g.setColour (palette::ink);
    g.fillEllipse (juce::Rectangle<float> (4.0f, 4.0f).withCentre (centre));
}

void OvergrowLookAndFeel::drawFlowerKnob (juce::Graphics& g, juce::Rectangle<float> bounds, float value, float angle, bool hover)
{
    const auto centre = bounds.getCentre();
    const float r = bounds.getWidth() * 0.5f - 6.0f;
    constexpr int kPetals = 12;

    // Leafy ring
    {
        juce::Path ring;
        ring.addEllipse (juce::Rectangle<float> (2.0f * r * 0.94f, 2.0f * r * 0.94f).withCentre (centre));
        inkStroke (g, ring, 1.6f, 1.0f, 5, palette::leafDark.withAlpha (0.6f));
    }

    // Petals open one by one as you turn it up; the rest stay small green buds.
    for (int i = 0; i < kPetals; ++i)
    {
        const float a = juce::MathConstants<float>::twoPi * static_cast<float> (i) / static_cast<float> (kPetals) + 0.2f;
        const float open = juce::jlimit (0.0f, 1.0f, value * static_cast<float> (kPetals) - static_cast<float> (i));
        const float len = r * (0.3f + 0.3f * open);
        const float wid = r * (0.1f + 0.08f * open);
        const auto base = centre.getPointOnCircumference (r * 0.36f, a);
        auto petal = leaf (base, len, wid, a - juce::MathConstants<float>::halfPi);
        const auto colour = palette::leaf.brighter (0.2f).interpolatedWith (i % 2 == 0 ? palette::pink : palette::coral.brighter (0.25f), open);
        scribble (g, petal, colour, 0.5f, 200 + i, 1.5f, palette::ink, false);
    }

    // The heart of the flower, with a face.
    const float hr = r * 0.4f;
    juce::Path heart;
    heart.addEllipse (juce::Rectangle<float> (2.0f * hr, 2.0f * hr).withCentre (centre));
    juce::Path shadow (heart);
    shadow.applyTransform (juce::AffineTransform::translation (2.0f, 3.0f));
    g.setColour (palette::ink.withAlpha (0.15f));
    g.fillPath (shadow);
    scribble (g, heart, palette::butter, 0.9f, 300, 2.2f);

    g.setColour (palette::ink);
    const float eyeY = centre.y - hr * 0.15f;
    const float blink = hover ? 0.4f : 1.0f;
    g.fillEllipse (centre.x - hr * 0.38f - 2.5f, eyeY - 3.0f * blink, 5.0f, 6.0f * blink);
    g.fillEllipse (centre.x + hr * 0.38f - 2.5f, eyeY - 3.0f * blink, 5.0f, 6.0f * blink);
    juce::Path smile;
    const float grin = 0.25f + 0.5f * value; // happier when overgrown
    smile.addCentredArc (centre.x, centre.y + hr * 0.12f, hr * 0.38f, hr * (0.12f + 0.25f * grin), 0.0f,
                         juce::MathConstants<float>::pi * 0.62f, juce::MathConstants<float>::pi * 1.38f, true);
    g.strokePath (smile, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour (palette::coral.withAlpha (0.5f));
    g.fillEllipse (centre.x - hr * 0.72f, centre.y + hr * 0.05f, hr * 0.32f, hr * 0.2f);
    g.fillEllipse (centre.x + hr * 0.4f, centre.y + hr * 0.05f, hr * 0.32f, hr * 0.2f);

    // A ladybird walks the ring to show the value.
    const auto bug = centre.getPointOnCircumference (r * 0.94f, angle);
    const float br = juce::jmax (6.0f, r * 0.09f);
    juce::Path shell;
    shell.addEllipse (juce::Rectangle<float> (2.0f * br, 2.0f * br).withCentre (bug));
    scribble (g, shell, palette::coral.darker (0.1f), 0.4f, 400, 1.6f, palette::ink, false);
    g.setColour (palette::ink);
    g.fillEllipse (juce::Rectangle<float> (br * 0.9f, br * 0.9f).withCentre (bug.getPointOnCircumference (br * 0.85f, angle)));
    g.fillEllipse (juce::Rectangle<float> (br * 0.4f, br * 0.4f).withCentre (bug.getPointOnCircumference (br * 0.4f, angle + 1.9f)));
    g.fillEllipse (juce::Rectangle<float> (br * 0.4f, br * 0.4f).withCentre (bug.getPointOnCircumference (br * 0.4f, angle - 1.9f)));
}

void OvergrowLookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& button, const juce::Colour&,
                                                bool isMouseOverButton, bool isButtonDown)
{
    auto bounds = button.getLocalBounds().toFloat().reduced (2.0f, 2.5f);
    const int seed = seedFor (button);

    if (button.getRadioGroupId() != 0)
    {
        // Paper tabs: the chosen one is part of the card, the others sit a little behind it.
        const bool on = button.getToggleState();
        // The chosen tab covers the card's top line (it is part of the card); the others stop above it.
        auto tab = on ? button.getLocalBounds().toFloat().withTrimmedLeft (2.0f).withTrimmedRight (2.0f).withTrimmedTop (2.0f)
                      : bounds.withTrimmedTop (4.0f).withTrimmedBottom (4.0f);
        juce::Path shape;
        shape.addRoundedRectangle (tab.getX(), tab.getY(), tab.getWidth(), tab.getHeight() + (on ? 4.0f : 0.0f), 10.0f, 10.0f, true, true, false, false);
        g.setColour (on ? palette::paper : (isMouseOverButton ? palette::butter.withAlpha (0.7f) : palette::paperShade));
        g.fillPath (shape);
        juce::Path outline;
        outline.startNewSubPath (tab.getX(), tab.getBottom() + (on ? 2.0f : 0.0f));
        outline.lineTo (tab.getX(), tab.getY() + 10.0f);
        outline.quadraticTo (tab.getX(), tab.getY(), tab.getX() + 10.0f, tab.getY());
        outline.lineTo (tab.getRight() - 10.0f, tab.getY());
        outline.quadraticTo (tab.getRight(), tab.getY(), tab.getRight(), tab.getY() + 10.0f);
        outline.lineTo (tab.getRight(), tab.getBottom() + (on ? 2.0f : 0.0f));
        inkStroke (g, outline, 1.8f, 0.7f, seed);
        return;
    }

    juce::Path shape;
    shape.addRoundedRectangle (bounds, bounds.getHeight() * 0.45f);
    juce::Path shadow (shape);
    shadow.applyTransform (juce::AffineTransform::translation (1.5f, isButtonDown ? 1.0f : 2.5f));
    g.setColour (palette::ink.withAlpha (0.14f));
    g.fillPath (shadow);
    if (isButtonDown)
        shape.applyTransform (juce::AffineTransform::translation (0.5f, 1.5f));
    scribble (g, shape, isMouseOverButton ? palette::butter : palette::paper, 0.6f, seed, 1.6f, palette::ink, false);
}

void OvergrowLookAndFeel::drawToggleButton (juce::Graphics& g, juce::ToggleButton& button, bool isMouseOverButton, bool)
{
    // A pill with a seedling that sprouts when it is on.
    auto bounds = button.getLocalBounds().toFloat().reduced (2.0f, 2.5f);
    const bool on = button.getToggleState();
    juce::Path pill;
    pill.addRoundedRectangle (bounds, bounds.getHeight() * 0.5f);
    juce::Path shadow (pill);
    shadow.applyTransform (juce::AffineTransform::translation (1.5f, 2.5f));
    g.setColour (palette::ink.withAlpha (0.14f));
    g.fillPath (shadow);
    scribble (g, pill, on ? palette::mint : (isMouseOverButton ? palette::butter : palette::paperShade), 0.6f, seedFor (button), 1.6f, palette::ink, false);

    const auto icon = bounds.removeFromLeft (bounds.getHeight()).reduced (5.0f);
    const auto c = icon.getCentre();
    juce::Path pot;
    pot.addRoundedRectangle (c.x - 6.0f, c.y + 1.0f, 12.0f, 7.0f, 2.0f);
    scribble (g, pot, palette::coral, 0.3f, 7, 1.2f, palette::ink, false);
    if (on)
    {
        juce::Path stem;
        stem.startNewSubPath (c.x, c.y + 1.0f);
        stem.lineTo (c.x, c.y - 7.0f);
        g.setColour (palette::leafDark);
        g.strokePath (stem, juce::PathStrokeType (1.6f));
        scribble (g, leaf ({ c.x, c.y - 5.0f }, 8.0f, 3.0f, -0.6f), palette::leaf, 0.2f, 8, 1.0f, palette::ink, false);
        scribble (g, leaf ({ c.x, c.y - 4.0f }, 8.0f, 3.0f, juce::MathConstants<float>::pi + 0.6f), palette::leaf, 0.2f, 9, 1.0f, palette::ink, false);
    }

    g.setColour (palette::ink.withAlpha (on ? 1.0f : 0.6f));
    g.setFont (hand (16.0f, on));
    g.drawText (button.getButtonText() + (on ? "" : " (off)"), bounds.withTrimmedLeft (2.0f), juce::Justification::centredLeft);
}

void OvergrowLookAndFeel::drawComboBox (juce::Graphics& g, int width, int height, bool,
                                        int, int, int, int, juce::ComboBox& box)
{
    const auto bounds = juce::Rectangle<int> (0, 0, width, height).toFloat().reduced (2.0f, 2.5f);
    juce::Path shape;
    shape.addRoundedRectangle (bounds, bounds.getHeight() * 0.45f);
    juce::Path shadow (shape);
    shadow.applyTransform (juce::AffineTransform::translation (1.5f, 2.5f));
    g.setColour (palette::ink.withAlpha (0.14f));
    g.fillPath (shadow);
    scribble (g, shape, box.isMouseOver (true) ? palette::butter : palette::paper, 0.6f, seedFor (box), 1.6f, palette::ink, false);

    const float cx = static_cast<float> (width) - 18.0f;
    const float cy = static_cast<float> (height) * 0.5f;
    juce::Path arrow;
    arrow.startNewSubPath (cx - 5.0f, cy - 2.0f);
    arrow.lineTo (cx, cy + 3.0f);
    arrow.lineTo (cx + 5.0f, cy - 2.0f);
    inkStroke (g, arrow, 2.0f, 0.3f, 3);
}

void OvergrowLookAndFeel::drawPopupMenuBackground (juce::Graphics& g, int width, int height)
{
    g.fillAll (palette::paper);
    g.setColour (palette::ink);
    g.drawRect (0, 0, width, height, 2);
}

//==============================================================================
OvergrowAudioProcessorEditor::OvergrowAudioProcessorEditor (OvergrowAudioProcessor& p)
    : AudioProcessorEditor (&p), audioProcessor (p)
{
    setLookAndFeel (&lookAndFeel);
    addAndMakeVisible (garden);

    using namespace overgrow::params;
    setupKnob (mainKnob, kOvergrow, "Overgrow",
               "Overgrow: how overgrown your guitar gets. Everything grows as you turn it up; 0 % is your dry guitar, untouched.",
               palette::pink, true);

    // sound: layers (what you hear), then character (how it sounds)
    setupKnob (knobs[0], kBloom, "Pad", "Pad: a soft pad grown from the notes you play. It swells in behind you and keeps ringing in your key when you stop.", palette::lilac);
    setupKnob (knobs[1], kNature, "Nature", "Nature: the field recordings (two at once: a stream and a breeze, rain and crickets...) and the little hits your picking sets off. 0 % = none.", palette::leaf);
    setupKnob (knobs[2], kWildlife, "Wildlife", "Wildlife: birds, frogs and owls calling on their own, here and there, near and far, more of them while you play. Tonal calls are tuned to your key. 0 % = none.", palette::coral);
    setupKnob (knobs[3], kSwell, "Swells", "Swells: some notes come back reversed a moment later, rising out of the reverb.", palette::sky);
    setupKnob (knobs[4], kGrains, "Grains", "Grains: tiny fragments of what you just played, scattered around you, mostly an octave up and some backwards.", palette::butter);
    setupKnob (knobs[5], kWhistles, "Whistles", "Whistles: a whistled counter-melody that answers your playing, always in your key. 0 % = off.", palette::lilac);
    setupKnob (knobs[6], kTune, "Tune", "Tune: the nature hits ring briefly at the notes you play instead of a plain click. Body picks what they ring like.", palette::peach);
    setupKnob (knobs[7], kBody, "Body", "Body: what the Tune ring is made of. Kalimba (bright tine), Marimba (warm wooden bar), Glass (shimmery bell), Pure (plain tone).", palette::pink);
    setupKnob (knobs[8], kWear, "Wear", "Wear: worn-tape character on everything Overgrow adds: gentle wobble, lo-fi grit, soft dropouts. Your guitar stays clean.", palette::bark.brighter (0.3f));
    setupKnob (knobs[9], kSpace, "Reverb", "Reverb: the soft, misty space around the textures. It dips when you pick and blooms back in the gaps.", palette::sky);
    setupKnob (knobs[10], kGuitarSpace, "Guitar Verb", "Guitar Reverb: how much of your guitar itself goes into the reverb. The dry guitar is never changed.", palette::mint);
    setupKnob (knobs[11], kTextureLevel, "Volume", "Texture Level: overall volume of everything Overgrow adds.", palette::butter);

    // nature: one EQ for all the nature sounds, then the field recordings
    setupKnob (knobs[12], kEqLowCut, "Low Cut", "Low Cut: removes the rumble below this frequency from all the nature sounds. Off = full range. Your guitar is not affected.", palette::sky);
    setupKnob (knobs[13], kEqLow, "Low", "Low: bass of all the nature sounds (below about 250 Hz).", palette::sky);
    setupKnob (knobs[14], kEqMid, "Mid", "Mid: body of all the nature sounds (around 1 kHz).", palette::sky);
    setupKnob (knobs[15], kEqHigh, "High", "High: air and hiss of all the nature sounds (above about 5 kHz).", palette::sky);
    setupKnob (knobs[16], kBedInterval, "Change", "Nature Change: how often each field recording moves on to another (short recordings move on sooner, so they never loop for long).", palette::leaf);
    setupKnob (knobs[17], kCrossfade, "Fade", "Nature Fade: how long the crossfade between two field recordings takes.", palette::leaf);

    // feel
    setupKnob (knobs[18], kSensitivity, "Sensitivity", "Sensitivity: turn up if soft playing does not trigger anything, down if textures fire too easily. The line on the meter is the threshold.", palette::pink);
    setupKnob (knobs[19], kAttack, "Attack", "Attack: how quickly the pad, the field recordings and the grains open up when you start playing.", palette::pink);
    setupKnob (knobs[20], kRelease, "Release", "Release: how long the pad, the field recordings and the grains stay open after you stop.", palette::pink);

    sections = { {
        { "layers", "what grows around your guitar", 0, 0, 6, {} },
        { "character", "how it sounds", 0, 6, 6, {} },
        { "nature EQ", "tone of all the nature sounds, never your guitar", 1, 12, 4, {} },
        { "field recordings", "two play at once", 1, 16, 2, {} },
        { "response", "how it follows your playing", 2, 18, 3, {} },
    } };

    for (auto* tab : { &soundTab, &natureTab, &feelTab })
    {
        tab->setClickingTogglesState (true);
        tab->setRadioGroupId (1);
        addAndMakeVisible (*tab);
    }
    soundTab.setTooltip ("sound: what Overgrow adds to your guitar and how it sounds.");
    natureTab.setTooltip ("nature: tone of the nature sounds (EQ) and how often the field recordings change.");
    feelTab.setTooltip ("feel: how Overgrow reacts to your playing.");
    soundTab.onClick = [this] { if (soundTab.getToggleState()) showPage (0); };
    natureTab.onClick = [this] { if (natureTab.getToggleState()) showPage (1); };
    feelTab.onClick = [this] { if (feelTab.getToggleState()) showPage (2); };
    soundTab.setToggleState (true, juce::dontSendNotification);

    const auto& list = presets();
    for (size_t i = 0; i < list.size(); ++i)
        presetBox.addItem (list[i].name, static_cast<int> (i) + 1);
    presetBox.setTextWhenNothingSelected ("presets");
    presetBox.setJustificationType (juce::Justification::centredLeft);
    presetBox.setTooltip ("Presets: starting points. They set the sound knobs; Body, the nature and feel pages and your sound folder stay as they are.");
    presetBox.onChange = [this]
    {
        if (presetBox.getSelectedItemIndex() >= 0)
            audioProcessor.applyPreset (presetBox.getSelectedItemIndex());
    };
    addAndMakeVisible (presetBox);

    aiButton.setTooltip ("AI sounds: while you play, Stable Audio Open (running on this computer) keeps making new nature sounds: "
                         "field recordings, little hits and wildlife calls. Each new sound is used a few times, then a fresher one takes its place, "
                         "so Overgrow never repeats itself. It pauses when you stop and keeps a few sounds ready for next time.");
    aiAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (audioProcessor.getParameters(), kAiSounds, aiButton);
    addAndMakeVisible (aiButton);

    for (auto* label : { &harmonyLabel, &nowLabel, &aiLabel })
    {
        label->setFont (hand (15.0f));
        label->setColour (juce::Label::textColourId, palette::ink);
        label->setJustificationType (juce::Justification::centredLeft);
        label->setMinimumHorizontalScale (0.62f);
        addAndMakeVisible (*label);
    }
    aiLabel.setJustificationType (juce::Justification::centredRight);
    harmonyLabel.setTooltip ("The key Overgrow hears you playing in: the whistles, the tuned hits and the birds stay in it. Day in a major key, dusk in a minor one.");
    nowLabel.setTooltip ("What is growing right now: the two field recordings, and the last creature that called.");

    folderButton.onClick = [this] { chooseFolder(); };
    reloadButton.onClick = [this] { audioProcessor.reloadSounds(); };
    starterButton.onClick = [this]
    {
        audioProcessor.setSoundFolder ({});
        refreshStatus();
    };
    folderButton.setTooltip ("Choose a folder of your own sounds, with 'oneshots' (hits), 'beds' (field recordings) and/or 'calls' (wildlife) inside.");
    reloadButton.setTooltip ("Reload: rescan the folder and pick a fresh selection of sounds (and wake the AI generator).");
    starterButton.setTooltip ("Starter kit: the sounds built into Overgrow. With AI sounds on, fresh Stable Audio sounds replace them as they arrive.");
    for (auto* b : { &folderButton, &reloadButton, &starterButton })
        addAndMakeVisible (*b);

    defaultHelp = "hover over anything to see what it does - double-click a knob to reset it";
    helpLabel.setFont (hand (15.0f));
    helpLabel.setColour (juce::Label::textColourId, palette::inkSoft);
    helpLabel.setJustificationType (juce::Justification::centredLeft);
    helpLabel.setMinimumHorizontalScale (0.6f);
    helpLabel.setText (defaultHelp, juce::dontSendNotification);
    addAndMakeVisible (helpLabel);

    hoverHelp.onEnter = [this] (juce::Component* c) { showHelpFor (c); };
    hoverHelp.onExit = [this] { helpLabel.setText (defaultHelp, juce::dontSendNotification); };
    addMouseListener (&hoverHelp, true);

    setSize (kWidth, kHeight);
    showPage (0);
    refreshStatus();
    lastTick = juce::Time::getMillisecondCounterHiRes();
    startTimerHz (30);
}

OvergrowAudioProcessorEditor::~OvergrowAudioProcessorEditor()
{
    stopTimer();
    removeMouseListener (&hoverHelp);
    setLookAndFeel (nullptr);
}

void OvergrowAudioProcessorEditor::setupKnob (Knob& knob, const char* paramId, const juce::String& name, const juce::String& help,
                                             juce::Colour colour, bool large)
{
    addAndMakeVisible (knob.slider);
    knob.slider.setName (name);
    knob.slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    knob.slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, large ? 100 : 84, large ? 24 : 18);
    knob.slider.setRotaryParameters (juce::degreesToRadians (225.0f), juce::degreesToRadians (495.0f), true);
    knob.slider.setTooltip (help);
    knob.slider.getProperties().set (kColourProperty, static_cast<juce::int64> (colour.getARGB()));
    if (large)
        knob.slider.getProperties().set (kFlowerProperty, true);

    knob.label.setText (name, juce::dontSendNotification);
    knob.label.setJustificationType (juce::Justification::centred);
    knob.label.setFont (hand (large ? 26.0f : 16.0f, large));
    knob.label.setColour (juce::Label::textColourId, palette::ink);
    knob.label.setTooltip (help);
    addAndMakeVisible (knob.label);

    auto& state = audioProcessor.getParameters();
    knob.attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (state, paramId, knob.slider);
    if (auto* param = state.getParameter (paramId))
        knob.slider.setDoubleClickReturnValue (true, param->convertFrom0to1 (param->getDefaultValue()));

    // The value text: handwritten too (the text box is a Label the slider creates).
    for (auto* child : knob.slider.getChildren())
        if (auto* box = dynamic_cast<juce::Label*> (child))
            box->setFont (hand (large ? 18.0f : 14.0f));
}

float OvergrowAudioProcessorEditor::param (const char* id) const
{
    if (auto* p = audioProcessor.getParameters().getParameter (id))
        return p->getValue();
    return 0.0f;
}

void OvergrowAudioProcessorEditor::showPage (int newPage)
{
    page = newPage;
    for (const auto& section : sections)
        for (int i = 0; i < section.numKnobs; ++i)
        {
            auto& knob = knobs[static_cast<size_t> (section.firstKnob + i)];
            knob.slider.setVisible (section.page == page);
            knob.label.setVisible (section.page == page);
        }
    repaint();
}

void OvergrowAudioProcessorEditor::showHelpFor (juce::Component* component)
{
    for (auto* c = component; c != nullptr && c != this; c = c->getParentComponent())
        if (auto* client = dynamic_cast<juce::TooltipClient*> (c))
        {
            const auto tip = client->getTooltip();
            if (tip.isNotEmpty())
            {
                helpLabel.setText (tip, juce::dontSendNotification);
                return;
            }
        }
    helpLabel.setText (defaultHelp, juce::dontSendNotification);
}

//==============================================================================
void OvergrowAudioProcessorEditor::paint (juce::Graphics& g)
{
    // Everything static comes from one cached picture, so the garden animating
    // above it costs almost nothing here.
    const float scale = juce::jmax (1.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
    if (background.isNull() || backgroundPage != page || std::abs (backgroundScale - scale) > 0.01f
        || background.getWidth() != juce::roundToInt (static_cast<float> (getWidth()) * scale))
        renderBackground (scale);
    g.setOpacity (1.0f);
    g.drawImage (background, getLocalBounds().toFloat());

    // The input meter on the feel page: a crayon bar with the threshold marked.
    if (page == 2 && ! meterArea.isEmpty())
    {
        auto m = meterArea.toFloat();
        g.setColour (palette::inkSoft);
        g.setFont (hand (15.0f));
        g.drawText ("your guitar", m.removeFromTop (20.0f), juce::Justification::centredLeft);
        auto bar = m.removeFromTop (22.0f);
        juce::Path frame;
        frame.addRoundedRectangle (bar, 9.0f);
        const float level = dbToMeterProportion (meterDb);
        if (level > 0.0f)
        {
            juce::Path fill;
            fill.addRoundedRectangle (bar.withWidth (juce::jmax (18.0f, bar.getWidth() * level)), 9.0f);
            g.setColour (palette::leaf);
            g.fillPath (fill);
        }
        inkStroke (g, frame, 1.8f, 0.6f, 21);
        const float sens = audioProcessor.getParameters().getRawParameterValue (overgrow::params::kSensitivity)->load();
        const float tx = bar.getX() + bar.getWidth() * dbToMeterProportion (overgrow::params::sensitivityToThresholdDb (sens));
        juce::Path tick;
        tick.startNewSubPath (tx, bar.getY() - 5.0f);
        tick.lineTo (tx, bar.getBottom() + 5.0f);
        inkStroke (g, tick, 2.5f, 0.3f, 22, palette::coral.darker (0.2f));
        g.setColour (palette::inkSoft);
        g.setFont (hand (13.0f));
        g.drawText ("notes louder than the red line wake things up", m.removeFromTop (22.0f), juce::Justification::centredLeft);
    }
    if (page == 2 && ! hedgehogArea.isEmpty())
        drawHedgehog (g, hedgehogArea.toFloat(), hedgehogAwake);
}

void OvergrowAudioProcessorEditor::drawSnail (juce::Graphics& g, juce::Rectangle<float> area)
{
    const float s = juce::jmin (area.getHeight() / 70.0f, area.getWidth() / 150.0f);
    const auto c = area.getCentre();
    const auto at = [&] (float x, float y) { return juce::Point<float> (c.x + x * s, c.y + y * s); };

    // The leaf it crawls on
    scribble (g, leaf (at (-70.0f, 26.0f), 150.0f * s, 16.0f * s, -0.05f), palette::leaf, 0.6f, 31, 1.6f);
    juce::Path vein;
    vein.startNewSubPath (at (-66.0f, 26.0f));
    vein.lineTo (at (74.0f, 19.0f));
    inkStroke (g, vein, 1.1f, 0.4f, 32, palette::leafDark);

    // Body
    juce::Path body;
    body.startNewSubPath (at (-38.0f, 22.0f));
    body.quadraticTo (at (10.0f, 25.0f), at (36.0f, 18.0f));
    body.quadraticTo (at (46.0f, 14.0f), at (44.0f, 4.0f));
    body.quadraticTo (at (40.0f, -4.0f), at (32.0f, 2.0f));
    body.quadraticTo (at (18.0f, 12.0f), at (-38.0f, 22.0f));
    body.closeSubPath();
    scribble (g, body, palette::butter.interpolatedWith (palette::peach, 0.4f), 0.5f, 33, 1.6f, palette::ink, false);
    // Eye stalks
    for (const float dx : { 0.0f, 7.0f })
    {
        juce::Path stalk;
        stalk.startNewSubPath (at (38.0f + dx * 0.3f, 4.0f));
        stalk.quadraticTo (at (40.0f + dx, -8.0f), at (42.0f + dx, -16.0f));
        inkStroke (g, stalk, 1.4f, 0.2f, 34 + static_cast<int> (dx));
        g.setColour (palette::ink);
        g.fillEllipse (juce::Rectangle<float> (5.0f * s, 5.0f * s).withCentre (at (42.0f + dx, -17.0f)));
    }
    // Smile
    juce::Path smile;
    smile.addCentredArc (c.x + 41.0f * s, c.y + 8.0f * s, 3.0f * s, 2.0f * s, 0.0f, juce::MathConstants<float>::pi * 0.6f,
                         juce::MathConstants<float>::pi * 1.4f, true);
    g.strokePath (smile, juce::PathStrokeType (1.2f));
    // Shell: a spiral
    juce::Path shell;
    shell.addEllipse (juce::Rectangle<float> (46.0f * s, 44.0f * s).withCentre (at (-6.0f, 0.0f)));
    scribble (g, shell, palette::coral.brighter (0.2f), 0.7f, 35, 1.8f);
    juce::Path spiral;
    const auto sc = at (-6.0f, 0.0f);
    spiral.startNewSubPath (sc);
    for (float t = 0.0f; t < 3.6f * juce::MathConstants<float>::pi; t += 0.2f)
        spiral.lineTo (sc.getPointOnCircumference (t * 1.9f * s, t));
    inkStroke (g, spiral, 1.5f, 0.3f, 36);
}

void OvergrowAudioProcessorEditor::drawHedgehog (juce::Graphics& g, juce::Rectangle<float> area, float awake)
{
    // Asleep while you are quiet; it opens its eyes when your notes cross the red line.
    const float s = juce::jmin (area.getHeight() / 80.0f, area.getWidth() / 170.0f);
    const auto c = area.getCentre().translated (0.0f, 6.0f * s);
    const auto at = [&] (float x, float y) { return juce::Point<float> (c.x + x * s, c.y + y * s); };

    // Spiky back
    juce::Path spikes;
    spikes.startNewSubPath (at (-46.0f, 22.0f));
    for (int i = 0; i <= 12; ++i)
    {
        const float a = juce::MathConstants<float>::pi * (1.0f + static_cast<float> (i) / 12.0f);
        const float rr = (i % 2 == 0) ? 40.0f : 52.0f;
        spikes.lineTo (at (-4.0f + rr * std::cos (a) * 1.05f, 20.0f + rr * std::sin (a) * 0.85f));
    }
    spikes.lineTo (at (36.0f, 22.0f));
    spikes.closeSubPath();
    scribble (g, spikes, palette::bark, 0.5f, 41, 1.8f);

    // Face
    juce::Path face;
    face.startNewSubPath (at (18.0f, 22.0f));
    face.quadraticTo (at (22.0f, -4.0f), at (48.0f, 14.0f));
    face.quadraticTo (at (52.0f, 20.0f), at (44.0f, 22.0f));
    face.closeSubPath();
    scribble (g, face, palette::peach.brighter (0.15f), 0.4f, 42, 1.6f, palette::ink, false);
    g.setColour (palette::ink);
    g.fillEllipse (juce::Rectangle<float> (5.0f * s, 5.0f * s).withCentre (at (49.0f, 16.0f))); // nose
    g.setColour (palette::coral.withAlpha (0.5f));
    g.fillEllipse (juce::Rectangle<float> (7.0f * s, 4.0f * s).withCentre (at (32.0f, 15.0f)));

    g.setColour (palette::ink);
    const auto eye = at (35.0f, 9.0f);
    if (awake > 0.5f)
    {
        g.fillEllipse (juce::Rectangle<float> (4.0f * s, 5.0f * s).withCentre (eye));
        // Feet and a little hop
        g.setColour (palette::leafDark);
        g.setFont (hand (14.0f * s + 4.0f, true));
        g.drawText ("!", juce::Rectangle<float> (20.0f * s, 20.0f * s).withCentre (at (38.0f, -14.0f)), juce::Justification::centred);
    }
    else
    {
        juce::Path closed;
        closed.addCentredArc (eye.x, eye.y, 3.0f * s, 2.0f * s, 0.0f, juce::MathConstants<float>::pi * 0.6f, juce::MathConstants<float>::pi * 1.4f, true);
        g.strokePath (closed, juce::PathStrokeType (1.4f));
        g.setColour (palette::inkSoft);
        g.setFont (hand (13.0f * s + 4.0f));
        g.drawText ("z", juce::Rectangle<float> (16.0f * s, 16.0f * s).withCentre (at (50.0f, -6.0f)), juce::Justification::centred);
        g.setFont (hand (17.0f * s + 4.0f));
        g.drawText ("z", juce::Rectangle<float> (20.0f * s, 20.0f * s).withCentre (at (60.0f, -20.0f)), juce::Justification::centred);
    }
}

void OvergrowAudioProcessorEditor::renderBackground (float scale)
{
    backgroundScale = scale;
    backgroundPage = page;
    background = juce::Image (juce::Image::ARGB, juce::jmax (1, juce::roundToInt (static_cast<float> (getWidth()) * scale)),
                              juce::jmax (1, juce::roundToInt (static_cast<float> (getHeight()) * scale)), true);
    juce::Graphics g (background);
    g.addTransform (juce::AffineTransform::scale (scale));

    // Paper, with a few flecks.
    g.fillAll (palette::paper);
    {
        juce::Random flecks (7);
        for (int i = 0; i < 260; ++i)
        {
            g.setColour (palette::paperShade.withAlpha (0.6f + 0.4f * flecks.nextFloat()));
            const float x = flecks.nextFloat() * static_cast<float> (getWidth());
            const float y = flecks.nextFloat() * static_cast<float> (getHeight());
            g.fillEllipse (x, y, 1.5f + 2.0f * flecks.nextFloat(), 1.0f + 1.5f * flecks.nextFloat());
        }
    }

    // Title, with a sprout over the first "o".
    g.setColour (palette::ink);
    g.setFont (hand (40.0f, true));
    g.drawText ("Overgrow", kMargin + 4, 6, 260, 46, juce::Justification::centredLeft);
    {
        const juce::Point<float> base (static_cast<float> (kMargin) + 18.0f, 20.0f);
        juce::Path stem;
        stem.startNewSubPath (base);
        stem.quadraticTo (base.translated (-3.0f, -7.0f), base.translated (1.0f, -13.0f));
        g.setColour (palette::leafDark);
        g.strokePath (stem, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        scribble (g, leaf (base.translated (0.0f, -11.0f), 15.0f, 5.5f, -0.45f), palette::leaf, 0.2f, 1, 1.3f, palette::ink, false);
        scribble (g, leaf (base.translated (-1.0f, -8.0f), 12.0f, 4.5f, juce::MathConstants<float>::pi + 0.35f), palette::leaf, 0.2f, 2, 1.3f, palette::ink, false);
    }
    g.setColour (palette::inkSoft);
    g.setFont (hand (15.0f));
    g.drawText ("a little garden grows around your guitar", kMargin + 200, 19, 330, 24, juce::Justification::centredLeft);

    // Cards
    card (g, leftCard.toFloat(), 11);
    card (g, rightCard.toFloat(), 12);

    // Section headers of the current page
    for (const auto& section : sections)
    {
        if (section.page != page)
            continue;
        juce::AttributedString header;
        header.append (section.title, hand (16.0f, true), palette::ink);
        header.append (juce::String ("  -  ") + section.subtitle, hand (14.0f), palette::inkSoft);
        header.setJustification (juce::Justification::centredLeft);
        header.draw (g, section.header.toFloat().withTrimmedLeft (8.0f));
    }

    // A snail on the nature page, taking its time between field recordings.
    if (page == 1 && ! snailArea.isEmpty())
        drawSnail (g, snailArea.toFloat());


    // A dotted line between the status strip and the footer
    for (int x = kMargin + 4; x < getWidth() - kMargin; x += 9)
    {
        g.setColour (palette::ink.withAlpha (0.25f));
        g.fillEllipse (static_cast<float> (x), static_cast<float> (statusArea.getBottom() + 2), 2.4f, 2.4f);
    }
}

void OvergrowAudioProcessorEditor::resized()
{
    auto area = getLocalBounds().reduced (kMargin, 8);

    auto header = area.removeFromTop (44);
    presetBox.setBounds (header.removeFromRight (190).withSizeKeepingCentre (190, 34));
    header.removeFromRight (10);
    aiButton.setBounds (header.removeFromRight (160).withSizeKeepingCentre (160, 34));

    garden.setBounds (area.removeFromTop (252)); // the top 14 px are a margin for the washi tape
    area.removeFromTop (8);

    // Footer: help line and the sound folder buttons
    auto footer = area.removeFromBottom (30);
    starterButton.setBounds (footer.removeFromRight (100));
    footer.removeFromRight (4);
    reloadButton.setBounds (footer.removeFromRight (72));
    footer.removeFromRight (4);
    folderButton.setBounds (footer.removeFromRight (84));
    footer.removeFromRight (10);
    helpLabel.setBounds (footer);

    statusArea = area.removeFromBottom (24);
    auto status = statusArea;
    harmonyLabel.setBounds (status.removeFromLeft (215));
    aiLabel.setBounds (status.removeFromRight (280));
    status.removeFromLeft (10);
    nowLabel.setBounds (status);
    area.removeFromBottom (6);

    // Left card: the big flower
    leftCard = area.removeFromLeft (230);
    {
        auto c = leftCard.reduced (10, 8);
        mainKnob.label.setBounds (c.removeFromTop (30));
        mainKnob.slider.setBounds (c);
    }
    area.removeFromLeft (14);

    // Right card: tabs on its top edge, then the knob rows
    auto tabs = area.removeFromTop (32);
    tabs.removeFromLeft (16);
    for (auto* tab : { &soundTab, &natureTab, &feelTab })
    {
        tab->setBounds (tabs.removeFromLeft (96).withTrimmedBottom (-4)); // overlaps the card's top edge
        tabs.removeFromLeft (2);
    }
    rightCard = area;
    auto pages = area.reduced (8, 6);

    const int cellWidth = pages.getWidth() / kKnobsPerRow;
    for (int p = 0; p < kNumPages; ++p)
    {
        auto rows = pages;
        for (auto& section : sections)
        {
            if (section.page != p)
                continue;
            section.header = rows.removeFromTop (kSectionHeaderHeight);
            auto line = rows.removeFromTop (kKnobRowHeight);
            rows.removeFromTop (6);
            for (int i = 0; i < section.numKnobs; ++i)
            {
                auto& knob = knobs[static_cast<size_t> (section.firstKnob + i)];
                auto cell = line.removeFromLeft (cellWidth).reduced (4, 0);
                knob.label.setBounds (cell.removeFromTop (20));
                knob.slider.setBounds (cell);
            }
            if (p == 2)
                meterArea = line.reduced (16, 14).withTrimmedTop (4);
            if (p == 1 && section.numKnobs < kKnobsPerRow)
                snailArea = line.reduced (20, 8);
        }
        if (p == 2)
            hedgehogArea = rows.reduced (40, 10);
    }

    // Tabs are drawn on top of the card's edge.
    for (auto* tab : { &soundTab, &natureTab, &feelTab })
        tab->toFront (false);

    background = {};
}

//==============================================================================
void OvergrowAudioProcessorEditor::timerCallback()
{
    using namespace overgrow::params;
    const auto& t = audioProcessor.getTelemetry();
    constexpr auto relaxed = std::memory_order_relaxed;

    const double now = juce::Time::getMillisecondCounterHiRes();
    const auto dt = static_cast<float> ((now - lastTick) / 1000.0);
    lastTick = now;

    const float env = t.envelope.load (relaxed);
    const float db = env > 1.0e-6f ? 20.0f * std::log10 (env) : -120.0f;
    meterDb = db > meterDb ? db : juce::jmax (db, meterDb - 1.5f);
    const float threshold = sensitivityToThresholdDb (audioProcessor.getParameters().getRawParameterValue (kSensitivity)->load());
    const float awakeNow = db > threshold ? 1.0f : (hedgehogAwake > 0.5f && db > threshold - 6.0f ? 1.0f : 0.0f);
    if (page == 2)
    {
        repaint (meterArea.expanded (4));
        if ((awakeNow > 0.5f) != (hedgehogAwake > 0.5f))
            repaint (hedgehogArea.expanded (4));
    }
    hedgehogAwake = awakeNow;

    GardenScene::Inputs in;
    in.macro = param (kOvergrow);
    in.nature = param (kNature);
    in.wildlife = param (kWildlife);
    in.pad = param (kBloom);
    in.swells = param (kSwell);
    in.grains = param (kGrains);
    in.whistles = param (kWhistles);
    in.tune = param (kTune);
    in.wear = param (kWear);
    in.space = param (kSpace);
    in.open = juce::jlimit (0.0f, 1.0f, (db - threshold) / juce::jmax (6.0f, kOpenTopDb - threshold));
    in.padLevel = t.bloomLevel.load (relaxed);
    in.activity = t.activity.load (relaxed);
    for (int i = 0; i < 2; ++i)
    {
        in.bedKind[i] = t.bedKind[i].load (relaxed);
        in.bedGain[i] = t.bedLayerGain[i].load (relaxed);
    }
    in.calls = t.calls.load (relaxed);
    in.triggers = t.triggers.load (relaxed);
    in.swellCount = t.swells.load (relaxed);
    in.grainCount = t.grains.load (relaxed);
    in.whistleMoves = t.whistleMoves.load (relaxed);
    in.onsets = t.onsets.load (relaxed);
    in.callPan = t.lastCallPan.load (relaxed);
    in.callDistance = t.lastCallDistance.load (relaxed);
    in.whistleNote = t.whistleNote.load (relaxed);
    in.keyRoot = t.keyRoot.load (relaxed);
    in.minor = t.keyMinor.load (relaxed);
    garden.advance (dt, in);

    if (--statusCountdown <= 0)
    {
        refreshStatus();
        statusCountdown = 10;
    }
}

void OvergrowAudioProcessorEditor::refreshStatus()
{
    using overgrow::PoolId;
    const auto& t = audioProcessor.getTelemetry();

    // The AI generator, in a few words.
    {
        using State = overgrow::GeneratorSource::State;
        const auto ai = audioProcessor.getGeneratorStatus();
        const int ready = ai.pantry[0] + ai.pantry[1] + ai.pantry[2];
        const juce::String readyText = juce::String (ready) + " new sound" + (ready == 1 ? "" : "s") + " ready";
        juce::String text;
        auto colour = palette::ink;
        switch (ai.state)
        {
            case State::Off:          text = "AI off: stock sounds only"; colour = palette::inkSoft; break;
            case State::NotInstalled: text = "AI generator not installed (see README)"; colour = palette::inkSoft; break;
            case State::NeedsModel:   text = "AI model not downloaded (see README)"; colour = palette::coral.darker (0.3f); break;
            case State::Error:        text = "AI error: " + ai.message; colour = palette::coral.darker (0.3f); break;
            case State::Starting:     text = "Stable Audio is waking up..."; break;
            case State::Loading:      text = "loading Stable Audio..."; break;
            case State::Generating:   text = "Stable Audio is growing sounds - " + readyText; colour = palette::leafDark.darker (0.3f); break;
            case State::Ready:        text = "Stable Audio: " + readyText; colour = palette::leafDark.darker (0.3f); break;
            case State::Idle:
            case State::Stopped:      text = (ready > 0 ? readyText + ", " : juce::String()) + "resumes when you play"; colour = palette::inkSoft; break;
        }
        aiLabel.setText (text, juce::dontSendNotification);
        aiLabel.setColour (juce::Label::textColourId, colour);
        aiLabel.setTooltip (aiButton.getTooltip() + (ai.message.isNotEmpty() ? "\n\nGenerator: " + ai.message : juce::String()));
    }

    // Key and harmony
    {
        static const char* const names[] = { "C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B" };
        juce::StringArray notes;
        const int count = juce::jmin (t.tuneCount.load(), overgrow::KeyResonator::kMaxBands);
        for (int i = 0; i < count; ++i)
        {
            const float hz = t.tuneHz[i].load();
            if (hz <= 0.0f)
                continue;
            const int midi = juce::roundToInt (69.0f + 12.0f * std::log2 (hz / 440.0f));
            notes.addIfNotAlreadyThere (names[((midi % 12) + 12) % 12]);
        }
        const int root = t.keyRoot.load();
        const juce::String key = root >= 0 ? juce::String (names[root]) + (t.keyMinor.load() ? " minor" : " major") : juce::String ("listening...");
        harmonyLabel.setText ("key: " + key + (notes.isEmpty() ? juce::String() : "   (" + notes.joinIntoString (" ") + ")"),
                              juce::dontSendNotification);
    }

    // What is growing: the two field recordings and the last caller.
    {
        auto clean = [] (juce::String name)
        {
            if (name.startsWith ("AI: "))
                name = name.substring (4) + "*";
            else if (name.startsWith ("Starter: "))
                name = name.substring (9);
            return name.trim();
        };
        juce::StringArray parts;
        for (const auto& bed : { audioProcessor.getCurrentBedName(), audioProcessor.getSecondBedName() })
            if (bed.isNotEmpty())
                parts.add (clean (bed));
        const int fresh = t.freshCount[0].load() + t.freshCount[1].load() + t.freshCount[2].load();
        nowLabel.setText ((parts.isEmpty() ? juce::String ("quiet garden") : parts.joinIntoString (" + "))
                              + (fresh > 0 ? "   (" + juce::String (fresh) + " fresh)" : juce::String()),
                          juce::dontSendNotification);
        nowLabel.setTooltip ("Growing now: " + parts.joinIntoString (", ") + ". Sounds marked * were just made by Stable Audio. "
                             + juce::String (t.poolSize[0].load()) + " hits, " + juce::String (t.poolSize[1].load()) + " field recordings and "
                             + juce::String (t.poolSize[2].load()) + " wildlife calls loaded.");
    }

    const auto folder = audioProcessor.getSoundFolder();
    folderButton.setTooltip (audioProcessor.isUsingStarterKit()
                                 ? juce::String ("Using the starter kit. Choose a folder of your own sounds, with 'oneshots', 'beds' and/or 'calls' inside.")
                                 : "Sound folder: " + folder.getFullPathName() + ". Click to choose another.");
}

void OvergrowAudioProcessorEditor::chooseFolder()
{
    chooser = std::make_unique<juce::FileChooser> ("Choose an Overgrow sound folder (with 'oneshots', 'beds' and/or 'calls' inside)",
                                                   audioProcessor.getSoundFolder());

    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [this] (const juce::FileChooser& fc)
                          {
                              const auto result = fc.getResult();
                              if (result.isDirectory())
                              {
                                  audioProcessor.setSoundFolder (result);
                                  refreshStatus();
                              }
                          });
}
