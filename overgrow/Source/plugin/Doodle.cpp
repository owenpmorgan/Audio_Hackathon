#include "Doodle.h"

#include <cmath>
#include <vector>

namespace doodle
{
namespace
{
float hash (uint32_t n) noexcept
{
    n = (n << 13) ^ n;
    n = n * (n * n * 15731u + 789221u) + 1376312589u;
    return 1.0f - static_cast<float> (n & 0x7fffffffu) / 1073741824.0f;
}

/** Rebuilds a smooth path through displaced points (quadratic curves through the midpoints). */
void appendSmooth (juce::Path& out, const std::vector<juce::Point<float>>& p, bool closed)
{
    const size_t n = p.size();
    if (n < 2)
        return;
    if (n == 2)
    {
        out.startNewSubPath (p[0]);
        out.lineTo (p[1]);
        return;
    }

    auto mid = [] (juce::Point<float> a, juce::Point<float> b) { return (a + b) * 0.5f; };
    if (closed)
    {
        out.startNewSubPath (mid (p[n - 1], p[0]));
        for (size_t i = 0; i < n; ++i)
            out.quadraticTo (p[i], mid (p[i], p[(i + 1) % n]));
        out.closeSubPath();
    }
    else
    {
        out.startNewSubPath (p[0]);
        for (size_t i = 1; i + 1 < n; ++i)
            out.quadraticTo (p[i], mid (p[i], p[i + 1]));
        out.lineTo (p[n - 1]);
    }
}
} // namespace

juce::Font hand (float size, bool bold)
{
    static const juce::String family = []
    {
        const auto names = juce::Font::findAllTypefaceNames();
        for (const char* candidate : { "Chalkboard SE", "Noteworthy", "Comic Sans MS", "Marker Felt" })
            if (names.contains (candidate))
                return juce::String (candidate);
        return juce::String();
    }();

    const int style = bold ? juce::Font::bold : juce::Font::plain;
    return family.isNotEmpty() ? juce::Font (juce::FontOptions (family, size, style))
                               : juce::Font (juce::FontOptions (size, style));
}

float noise (float x, int seed) noexcept
{
    const float fl = std::floor (x);
    const auto i = static_cast<int> (fl);
    const float f = x - fl;
    const auto s = static_cast<uint32_t> (seed) * 7919u;
    const float a = hash (static_cast<uint32_t> (i) + s);
    const float b = hash (static_cast<uint32_t> (i + 1) + s);
    const float t = f * f * (3.0f - 2.0f * f);
    return a + (b - a) * t;
}

juce::Path wobble (const juce::Path& path, float amount, int seed, float step)
{
    juce::Path out;
    std::vector<juce::Point<float>> points;
    bool closed = false;
    float travelled = 0.0f;
    const float phase = static_cast<float> (seed % 997) * 0.37f;

    auto flush = [&]
    {
        if (points.size() > 1)
        {
            // Push each point along the local normal by a smooth random amount.
            std::vector<juce::Point<float>> moved (points.size());
            float along = 0.0f;
            for (size_t i = 0; i < points.size(); ++i)
            {
                const auto prev = points[i > 0 ? i - 1 : (closed ? points.size() - 1 : 0)];
                const auto next = points[i + 1 < points.size() ? i + 1 : (closed ? 0 : points.size() - 1)];
                auto dir = next - prev;
                const float len = std::hypot (dir.x, dir.y);
                const juce::Point<float> normal = len > 1.0e-4f ? juce::Point<float> (-dir.y / len, dir.x / len) : juce::Point<float>();
                if (i > 0)
                    along += points[i].getDistanceFrom (points[i - 1]);
                const float d = amount * noise (along * 0.045f + phase, seed);
                moved[i] = points[i] + normal * d;
            }
            appendSmooth (out, moved, closed);
        }
        points.clear();
        closed = false;
        travelled = 0.0f;
    };

    juce::PathFlatteningIterator it (path, {}, 0.6f);
    while (it.next())
    {
        if (it.subPathIndex == 0)
        {
            flush();
            points.emplace_back (it.x1, it.y1);
        }

        // Resample every `step` px along the outline so the wobble has a steady grain.
        const juce::Point<float> a (it.x1, it.y1), b (it.x2, it.y2);
        const float len = a.getDistanceFrom (b);
        if (len > 1.0e-5f)
        {
            float pos = step - travelled;
            while (pos <= len)
            {
                points.push_back (a + (b - a) * (pos / len));
                pos += step;
            }
            travelled = len - (pos - step);
        }

        if (it.closesSubPath)
            closed = true;
        if (it.isLastInSubpath())
        {
            if (closed)
            {
                if (points.size() > 2 && points.back().getDistanceFrom (points.front()) < step * 0.5f)
                    points.pop_back();
            }
            else if (travelled > 0.01f)
            {
                points.push_back (b);
            }
        }
    }
    flush();
    return out;
}

void hatch (juce::Graphics& g, const juce::Path& shape, juce::Colour colour, float spacing, int seed)
{
    const auto r = shape.getBounds();
    juce::Graphics::ScopedSaveState state (g);
    g.reduceClipRegion (shape);
    g.setColour (colour);
    const float span = r.getWidth() + r.getHeight();
    for (float d = -r.getHeight(); d < r.getWidth(); d += spacing)
    {
        const float jitter = 1.5f * noise (d * 0.31f, seed);
        juce::Line<float> line (r.getX() + d + jitter, r.getBottom(), r.getX() + d + r.getHeight() * 0.8f, r.getY());
        g.drawLine (line, 1.0f);
        juce::ignoreUnused (span);
    }
}

void scribble (juce::Graphics& g, const juce::Path& shape, juce::Colour fill, float wobbleAmount, int seed,
               float inkWidth, juce::Colour inkColour, bool doHatch)
{
    // The crayon goes a little over the lines...
    auto filled = wobble (shape, wobbleAmount * 0.8f, seed + 101);
    filled.applyTransform (juce::AffineTransform::translation (0.9f, 1.1f));
    g.setColour (fill);
    g.fillPath (filled);
    if (doHatch)
        hatch (g, filled, fill.darker (0.25f).withAlpha (0.22f), 7.0f, seed);

    // ...and the pencil outline wobbles.
    inkStroke (g, shape, inkWidth, wobbleAmount, seed, inkColour);
}

void puffy (juce::Graphics& g, const juce::Path& overlapping, juce::Colour fill, float wobbleAmount, int seed, float inkWidth)
{
    // Overlapping shapes (cloud puffs, a tree crown): a thick ink stroke under the fill leaves
    // only the outside outline, as if drawn around the whole shape.
    const auto shape = wobble (overlapping, wobbleAmount, seed);
    g.setColour (palette::ink);
    g.strokePath (shape, juce::PathStrokeType (inkWidth * 2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour (fill);
    g.fillPath (shape);
}

void inkStroke (juce::Graphics& g, const juce::Path& path, float width, float wobbleAmount, int seed, juce::Colour colour)
{
    g.setColour (colour);
    g.strokePath (wobble (path, wobbleAmount, seed),
                  juce::PathStrokeType (width, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

juce::Path cloud (juce::Rectangle<float> area, int seed)
{
    juce::Path p;
    const float h = area.getHeight();
    const int puffs = 4 + (seed & 1);
    for (int i = 0; i < puffs; ++i)
    {
        const float u = (static_cast<float> (i) + 0.5f) / static_cast<float> (puffs);
        const float r = h * (0.34f + 0.16f * std::sin (u * juce::MathConstants<float>::pi) + 0.05f * noise (static_cast<float> (i), seed));
        const float cx = area.getX() + area.getWidth() * (0.12f + 0.76f * u);
        const float cy = area.getBottom() - r * 0.95f - h * 0.08f * std::sin (u * juce::MathConstants<float>::pi);
        p.addEllipse (cx - r, cy - r, 2.0f * r, 2.0f * r);
    }
    p.addRoundedRectangle (area.getX() + area.getWidth() * 0.1f, area.getBottom() - h * 0.42f,
                           area.getWidth() * 0.8f, h * 0.42f, h * 0.2f);
    return p;
}

juce::Path leaf (juce::Point<float> base, float length, float width, float angle)
{
    juce::Path p;
    p.startNewSubPath (0.0f, 0.0f);
    p.quadraticTo (length * 0.45f, -width, length, 0.0f);
    p.quadraticTo (length * 0.45f, width, 0.0f, 0.0f);
    p.closeSubPath();
    p.applyTransform (juce::AffineTransform::rotation (angle).translated (base));
    return p;
}

void flower (juce::Graphics& g, juce::Point<float> centre, float radius, juce::Colour petals, int seed, float open)
{
    if (radius < 0.5f)
        return;
    const int count = 5;
    const float spin = noise (static_cast<float> (seed), 3) * 0.6f;
    for (int i = 0; i < count; ++i)
    {
        const float a = spin + juce::MathConstants<float>::twoPi * static_cast<float> (i) / static_cast<float> (count);
        const float pr = radius * (0.5f + 0.1f * open);
        const auto c = centre.getPointOnCircumference (radius * 0.55f * open, a + juce::MathConstants<float>::halfPi);
        juce::Path petal;
        petal.addEllipse (c.x - pr, c.y - pr, 2.0f * pr, 2.0f * pr);
        scribble (g, petal, petals, 0.6f, seed + i, 1.2f, palette::ink, false);
    }
    juce::Path heart;
    const float hr = radius * 0.38f;
    heart.addEllipse (centre.x - hr, centre.y - hr, 2.0f * hr, 2.0f * hr);
    scribble (g, heart, palette::butter, 0.5f, seed + 17, 1.2f, palette::ink, false);
}

void musicNote (juce::Graphics& g, juce::Point<float> at, float size, juce::Colour colour, bool beamed, float alpha)
{
    const auto c = colour.withMultipliedAlpha (alpha);
    const auto ink = palette::ink.withMultipliedAlpha (alpha);
    const float r = size * 0.28f;
    auto head = [&] (juce::Point<float> p)
    {
        juce::Path h;
        h.addEllipse (-r * 1.2f, -r, r * 2.4f, r * 2.0f);
        h.applyTransform (juce::AffineTransform::rotation (-0.35f).translated (p));
        g.setColour (c);
        g.fillPath (h);
        g.setColour (ink);
        g.strokePath (h, juce::PathStrokeType (1.2f));
    };
    const auto stemTop = at.translated (r * 1.0f, -size);
    g.setColour (ink);
    g.drawLine (at.x + r * 1.0f, at.y - r * 0.2f, stemTop.x, stemTop.y, 1.5f);
    if (beamed)
    {
        const auto second = at.translated (size * 0.6f, -size * 0.15f);
        g.drawLine (second.x + r, second.y - r * 0.2f, second.x + r, second.y - size, 1.5f);
        g.drawLine (stemTop.x, stemTop.y, second.x + r, second.y - size, 2.5f);
        head (second);
    }
    else
    {
        juce::Path flag;
        flag.startNewSubPath (stemTop);
        flag.quadraticTo (stemTop.translated (size * 0.35f, size * 0.15f), stemTop.translated (size * 0.25f, size * 0.5f));
        g.strokePath (flag, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
    head (at);
}

void bird (juce::Graphics& g, juce::Point<float> at, float size, float flap, bool perched, juce::Colour body, bool facingLeft,
           bool singing)
{
    const float dir = facingLeft ? -1.0f : 1.0f;
    if (! perched)
    {
        // The classic doodle "v": two curved wings, flapping.
        const float lift = size * (0.15f + 0.45f * flap);
        juce::Path wings;
        wings.startNewSubPath (at.x - size, at.y - lift);
        wings.quadraticTo (at.x - size * 0.45f, at.y - lift - size * 0.25f, at.x, at.y);
        wings.quadraticTo (at.x + size * 0.45f, at.y - lift - size * 0.25f, at.x + size, at.y - lift);
        g.setColour (palette::ink);
        g.strokePath (wings, juce::PathStrokeType (juce::jmax (1.2f, size * 0.16f), juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        return;
    }

    // A round little bird sitting: body, wing, eye, beak (open when it sings), tail.
    const float r = size * 0.55f;
    juce::Path tail;
    tail.startNewSubPath (at.x - dir * r * 0.7f, at.y);
    tail.lineTo (at.x - dir * r * 1.6f, at.y - r * 0.5f);
    tail.lineTo (at.x - dir * r * 1.5f, at.y + r * 0.1f);
    tail.closeSubPath();
    scribble (g, tail, body.darker (0.15f), 0.4f, 5, 1.2f, palette::ink, false);

    juce::Path bodyPath;
    bodyPath.addEllipse (at.x - r, at.y - r * 0.9f, 2.0f * r, 1.8f * r);
    scribble (g, bodyPath, body, 0.5f, 7, 1.3f, palette::ink, false);

    juce::Path wing;
    wing.addEllipse (at.x - r * 0.55f, at.y - r * 0.2f, r * 0.9f, r * 0.55f);
    wing.applyTransform (juce::AffineTransform::rotation (dir * 0.3f + flap * 0.4f, at.x, at.y));
    g.setColour (body.darker (0.2f));
    g.fillPath (wing);
    g.setColour (palette::ink);
    g.strokePath (wing, juce::PathStrokeType (1.0f));

    const juce::Point<float> eye (at.x + dir * r * 0.45f, at.y - r * 0.35f);
    g.fillEllipse (eye.x - 1.4f, eye.y - 1.4f, 2.8f, 2.8f);

    const float bx = at.x + dir * r * 0.95f;
    const float by = at.y - r * 0.15f;
    juce::Path beak;
    const float open = singing ? r * 0.22f : 0.0f;
    beak.startNewSubPath (bx, by - r * 0.12f - open);
    beak.lineTo (bx + dir * r * 0.45f, by - open * 0.3f);
    beak.lineTo (bx, by + r * 0.12f);
    if (singing)
        beak.lineTo (bx + dir * r * 0.4f, by + open * 0.6f);
    g.setColour (palette::peach.darker (0.1f));
    g.fillPath (beak);
    g.setColour (palette::ink);
    g.strokePath (beak, juce::PathStrokeType (1.0f));

    // Legs
    g.drawLine (at.x - r * 0.15f, at.y + r * 0.85f, at.x - r * 0.2f, at.y + r * 1.15f, 1.0f);
    g.drawLine (at.x + r * 0.2f, at.y + r * 0.85f, at.x + r * 0.15f, at.y + r * 1.15f, 1.0f);
}

void card (juce::Graphics& g, juce::Rectangle<float> area, int seed, juce::Colour fill, float corner)
{
    juce::Path shape;
    shape.addRoundedRectangle (area, corner);
    juce::Path shadow (shape);
    shadow.applyTransform (juce::AffineTransform::translation (3.0f, 4.0f));
    g.setColour (palette::ink.withAlpha (0.12f));
    g.fillPath (shadow);
    g.setColour (fill);
    g.fillPath (shape);
    inkStroke (g, shape, 2.0f, 1.1f, seed);
}

void tape (juce::Graphics& g, juce::Point<float> centre, float angle, float length, juce::Colour colour, int seed)
{
    const float w = length * 0.32f;
    juce::Path strip;
    // Torn ends: small zig-zags.
    strip.startNewSubPath (-length * 0.5f, -w * 0.5f);
    strip.lineTo (length * 0.5f, -w * 0.5f);
    for (int i = 1; i <= 4; ++i)
        strip.lineTo (length * 0.5f + ((i & 1) ? 2.5f : 0.0f), -w * 0.5f + w * static_cast<float> (i) / 4.0f);
    strip.lineTo (-length * 0.5f, w * 0.5f);
    for (int i = 1; i <= 4; ++i)
        strip.lineTo (-length * 0.5f + ((i & 1) ? -2.5f : 0.0f), w * 0.5f - w * static_cast<float> (i) / 4.0f);
    strip.closeSubPath();
    strip.applyTransform (juce::AffineTransform::rotation (angle).translated (centre));
    g.setColour (colour.withAlpha (0.82f));
    g.fillPath (strip);
    hatch (g, strip, juce::Colours::white.withAlpha (0.25f), 5.0f, seed);
}
} // namespace doodle
