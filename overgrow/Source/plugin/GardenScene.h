#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <cstdint>

/**
    The little garden at the top of Overgrow's window. Everything in it is
    drawn like a crayon doodle and reacts to the knobs and to what plays:

        Overgrow   vines climb the frame, flowers open on the hills
        Nature     the weather of the field recordings playing: rain falls from
                   a cloud, the pond ripples, the grass leans in the wind,
                   bees drift over the flowers
        Wildlife   little birds fly over; each call you hear lands a bird on
                   the tree or the fence, singing
        Pad        soft ribbons of light across the sky
        Swells     bubbles rise from the pond
        Grains     fireflies
        Whistles   the bird on the branch whistles its notes
        Tune       dew drops sparkle when a hit rings
        Wear       the picture yellows and trembles like an old film
        Reverb     mist settles in the valley
        key        day in a major key, dusk in a minor one

    The editor feeds it a snapshot ~30 times a second (advance()).
*/
class GardenScene : public juce::Component
{
public:
    struct Inputs
    {
        float macro = 0.5f, nature = 0.5f, wildlife = 0.5f, pad = 0.7f, swells = 0.5f, grains = 0.4f;
        float whistles = 0.5f, tune = 0.5f, wear = 0.25f, space = 0.5f;
        float open = 0.0f;       // how open the guitar envelope is, 0..1
        float padLevel = 0.0f;   // bloom level
        float activity = 0.0f;   // engine's "you have been playing" 0..1
        int bedKind[2] {};       // overgrow::BedKind of the two bed layers
        float bedGain[2] {};
        uint32_t calls = 0, triggers = 0, swellCount = 0, grainCount = 0, whistleMoves = 0, onsets = 0;
        float callPan = 0.0f, callDistance = 0.0f;
        int whistleNote = -1;
        int keyRoot = -1;
        bool minor = false;
    };

    GardenScene();

    /** Moves the animation on by `dt` seconds with the latest state, and repaints. */
    void advance (float dt, const Inputs& in);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    struct Drop { float x = 0, y = 0, vy = 0, len = 0; bool alive = false; };
    struct Ring { float x = 0, y = 0, age = 0, size = 1; bool alive = false; };
    struct Flyer { float x = 0, y = 0, vx = 0, size = 0, phase = 0; bool alive = false; };
    struct Singer
    {
        enum class State { In, Perched, Out } state = State::In;
        float x = 0, y = 0, fromX = 0, fromY = 0, toX = 0, toY = 0, t = 0, size = 0, sing = 0, perchTime = 0;
        bool alive = false, left = false;
        juce::Colour colour;
        int perch = 0;
    };
    struct Note { float x = 0, y = 0, vx = 0, age = 0; bool alive = false, beamed = false; juce::Colour colour; };
    struct Mote { float x = 0, y = 0, phase = 0, seed = 0; };
    struct Bubble { float x = 0, y = 0, r = 0, age = 0, wobble = 0; bool alive = false; };
    struct Sparkle { float x = 0, y = 0, age = 0, size = 0; bool alive = false; };
    struct Puff { float x = 0, y = 0, w = 0, speed = 0; int seed = 0; };
    struct Blown { float x = 0, y = 0, vx = 0, phase = 0, spin = 0, size = 0; bool alive = false, petal = false; juce::Colour colour; };
    struct Fish { float x0 = 0, x1 = 0, y = 0, t = 0, height = 0; bool alive = false; juce::Colour colour; };

    // The picture is drawn in "scene" coordinates: (0, 0) is the top-left of the
    // frame, which sits a little inside the component (the washi tape sticks out).
    static constexpr float kMarginTop = 14.0f, kMarginSide = 3.0f, kMarginBottom = 3.0f;
    juce::Rectangle<float> sceneArea() const;
    float sceneW() const { return sceneArea().getWidth(); }
    float sceneH() const { return sceneArea().getHeight(); }
    juce::Point<float> tremble() const;

    void renderLand (int variant);
    void renderBackdrop (float scale);
    void drawScenery (juce::Graphics&); // sky, land, mist, grass, flowers, vines: redrawn with each "boil" (~8x a second)
    void drawMovers (juce::Graphics&);  // rain, ripples, birds, notes, bubbles, fireflies, bees, wind: every frame
    void spawnSinger (float pan, float distance);
    void addNote (float x, float y, juce::Colour colour);
    void addRing (float x, float y, float size);
    juce::Point<float> perchPoint (int index) const;
    juce::Point<float> flowerBase (int index) const;
    static constexpr int kNumFlowers = 14;
    juce::Point<float> pondCentre() const;
    float groundY (float x) const;

    Inputs in;
    float time = 0.0f;
    int boil = 0;             // changes ~8x a second: the "boiling" hand-drawn lines
    float boilClock = 0.0f;
    float dusk = 0.0f;        // 0 = day (major / unknown), 1 = dusk (minor)
    float sunPulse = 0.0f;
    float bounce = 0.0f;      // flowers hop on each pick
    float kinds[5] {};        // smoothed presence of each bed kind
    float rainAmount = 0.0f, windAmount = 0.0f, waterAmount = 0.0f, lifeAmount = 0.0f;
    float rainCarry = 0.0f, bubbleCarry = 0.0f, rippleCarry = 0.0f;
    float whistleSing = 0.0f;
    float grainFlash = 0.0f;
    uint32_t lastCalls = 0, lastTriggers = 0, lastSwells = 0, lastGrains = 0, lastMoves = 0, lastOnsets = 0;
    bool primed = false;

    std::array<Drop, 140> drops;
    std::array<Ring, 24> rings;
    std::array<Flyer, 6> flyers;
    std::array<Singer, 6> singers;
    std::array<Note, 16> notes;
    std::array<Mote, 40> motes;
    std::array<Bubble, 20> bubbles;
    std::array<Sparkle, 16> sparkles;
    std::array<Puff, 4> puffs;
    std::array<Blown, 12> blown;   // leaves and petals in the wind
    Fish fish;                     // jumps out of the pond with the water sounds
    float blownCarry = 0.0f, fishClock = 0.0f;
    juce::Random random;

    juce::Image backdrop;     // everything but the movers, with the frame: redrawn with each boil
    int backdropBoil = -1;
    float backdropScale = 0.0f;

    // Hills, pond, tree, fence: three hand-drawn variants shown in turn (they "boil"
    // at half the rate), each redrawn only when the size, scale or dusk changes.
    static constexpr int kLandVariants = 3;
    struct Land { juce::Image image; float scale = 0.0f, dusk = -1.0f; };
    std::array<Land, kLandVariants> lands;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GardenScene)
};
