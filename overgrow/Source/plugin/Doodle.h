#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

/**
    Tiny toolkit for Overgrow's hand-drawn look: a pastel palette, a handwriting
    font, and shapes drawn like a crayon doodle (wobbly ink outline, fill a
    little off the lines, light hatching). Every wobble is deterministic for a
    given seed, so a shape only "boils" when its seed changes.
*/
namespace doodle
{
namespace palette
{
const juce::Colour ink { 0xff4a3a33 };        // warm dark brown "pencil"
const juce::Colour inkSoft { 0xff8a7569 };
const juce::Colour paper { 0xfffff7e6 };
const juce::Colour paperShade { 0xfff1e3c6 };
const juce::Colour skyTop { 0xffb9e2f4 };
const juce::Colour skyBottom { 0xfffdebd5 };
const juce::Colour duskTop { 0xffc4b1e6 };
const juce::Colour duskBottom { 0xfffcd2bd };
const juce::Colour hillBack { 0xffc6e6ad };
const juce::Colour hillFront { 0xffa2d48c };
const juce::Colour leaf { 0xff86c47a };
const juce::Colour leafDark { 0xff5e9c5a };
const juce::Colour water { 0xffaadff0 };
const juce::Colour waterDeep { 0xff83c6e0 };
const juce::Colour pink { 0xfff7b3c6 };
const juce::Colour peach { 0xfffcc79c };
const juce::Colour butter { 0xffffdf85 };
const juce::Colour lilac { 0xffcdb8f2 };
const juce::Colour mint { 0xffbdeed9 };
const juce::Colour sky { 0xffa3d6f2 };
const juce::Colour coral { 0xfff4968a };
const juce::Colour bark { 0xffbf916a };
const juce::Colour cloud { 0xfffffdf8 };
} // namespace palette

/** The handwriting font (Chalkboard SE, else Noteworthy, Comic Sans MS, Marker Felt, else the default). */
juce::Font hand (float size, bool bold = false);

/** Smooth value noise in [-1, 1]. */
float noise (float x, int seed) noexcept;

/** Re-draws `path` as if by hand: resampled every `step` px and pushed in and out by up to `amount` px. */
juce::Path wobble (const juce::Path& path, float amount, int seed, float step = 6.0f);

/** Crayon fill (slightly off the lines, lightly hatched) and a wobbly ink outline. */
void scribble (juce::Graphics& g, const juce::Path& shape, juce::Colour fill, float wobbleAmount, int seed,
               float inkWidth = 2.0f, juce::Colour inkColour = palette::ink, bool hatch = true);

/** Fills overlapping shapes (cloud puffs, a tree crown) with one ink outline around the outside. */
void puffy (juce::Graphics& g, const juce::Path& overlapping, juce::Colour fill, float wobbleAmount, int seed, float inkWidth = 2.0f);

/** A wobbly ink line along `path`. */
void inkStroke (juce::Graphics& g, const juce::Path& path, float width, float wobbleAmount, int seed,
                juce::Colour colour = palette::ink);

/** Light diagonal crayon strokes inside `shape`. */
void hatch (juce::Graphics& g, const juce::Path& shape, juce::Colour colour, float spacing, int seed);

/** A fluffy cloud filling roughly `area`. */
juce::Path cloud (juce::Rectangle<float> area, int seed);

/** A leaf from `base`, `length` long, pointing along `angle` (radians, 0 = right). */
juce::Path leaf (juce::Point<float> base, float length, float width, float angle);

/** A five-petal flower centred on `centre`. */
void flower (juce::Graphics& g, juce::Point<float> centre, float radius, juce::Colour petals, int seed, float open = 1.0f);

/** A little music note (one or two flags). */
void musicNote (juce::Graphics& g, juce::Point<float> at, float size, juce::Colour colour, bool beamed, float alpha = 1.0f);

/** A doodled bird: a "v" of two curved wings when flying, a round body with a beak when perched. */
void bird (juce::Graphics& g, juce::Point<float> at, float size, float flap, bool perched, juce::Colour body, bool facingLeft,
           bool singing = false);

/** A paper card: cream, wobbly outline, soft shadow. */
void card (juce::Graphics& g, juce::Rectangle<float> area, int seed, juce::Colour fill = palette::paper, float corner = 14.0f);

/** A strip of washi tape across a corner. */
void tape (juce::Graphics& g, juce::Point<float> centre, float angle, float length, juce::Colour colour, int seed);
} // namespace doodle
