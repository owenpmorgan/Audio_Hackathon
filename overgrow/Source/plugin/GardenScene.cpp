#include "GardenScene.h"

#include "Doodle.h"

#include <cmath>

using namespace doodle;

namespace
{
constexpr float kPi = juce::MathConstants<float>::pi;
constexpr float kCorner = 16.0f;

// overgrow::BedKind values (kept as ints so the UI does not depend on the engine headers).
constexpr int kWater = 1, kAir = 2, kRain = 3, kLife = 4;

float approach (float value, float target, float dt, float seconds)
{
    return value + (target - value) * (1.0f - std::exp (-dt / juce::jmax (1.0e-3f, seconds)));
}

juce::Colour mix (juce::Colour a, juce::Colour b, float t)
{
    return a.interpolatedWith (b, juce::jlimit (0.0f, 1.0f, t));
}

const juce::Colour birdColours[] = { palette::coral, palette::sky, palette::butter, palette::pink, palette::lilac, palette::peach };

const juce::Colour flowerColours[] = { palette::pink, palette::butter, palette::lilac, palette::coral, palette::cloud, palette::peach };
} // namespace

GardenScene::GardenScene()
{
    setOpaque (false);
    setInterceptsMouseClicks (false, false);
    for (size_t i = 0; i < puffs.size(); ++i)
    {
        auto& p = puffs[i];
        p.x = 0.1f + 0.3f * static_cast<float> (i);
        p.y = 0.07f + 0.08f * static_cast<float> (i % 3);
        p.w = 0.11f + 0.04f * static_cast<float> (i % 2);
        p.speed = 0.004f + 0.003f * static_cast<float> (i % 3);
        p.seed = 40 + static_cast<int> (i) * 7;
    }
    for (auto& m : motes)
    {
        m.x = random.nextFloat();
        m.y = 0.35f + 0.55f * random.nextFloat();
        m.phase = random.nextFloat() * 6.0f;
        m.seed = random.nextFloat() * 100.0f;
    }
}

void GardenScene::resized()
{
    for (auto& l : lands)
        l.image = {};
    backdropBoil = -1;
}

juce::Rectangle<float> GardenScene::sceneArea() const
{
    return getLocalBounds().toFloat().withTrimmedTop (kMarginTop).withTrimmedBottom (kMarginBottom).reduced (kMarginSide, 0.0f);
}

juce::Point<float> GardenScene::tremble() const
{
    // Wear: the old film trembles a little (it moves with the boil).
    if (in.wear <= 0.3f)
        return {};
    const float amount = (in.wear - 0.3f) * 2.0f;
    return { amount * noise (static_cast<float> (boil) * 0.7f, 3), amount * noise (static_cast<float> (boil) * 0.7f, 9) };
}

//==============================================================================
float GardenScene::groundY (float x) const
{
    const float w = sceneW();
    const float h = sceneH();
    const float u = x / juce::jmax (1.0f, w);
    return h * (0.75f - 0.05f * std::sin (u * kPi * 1.5f + 1.2f) - 0.02f * std::sin (u * kPi * 4.3f));
}

juce::Point<float> GardenScene::pondCentre() const
{
    return { sceneW() * 0.5f, sceneH() * 0.885f };
}

juce::Point<float> GardenScene::perchPoint (int index) const
{
    const float w = sceneW();
    const float h = sceneH();
    switch (index)
    {
        case 0: return { w * 0.225f, h * 0.47f };            // the branch (whistler)
        case 1: return { w * 0.095f, h * 0.13f };            // tree crown, left
        case 2: return { w * 0.165f, h * 0.12f };            // tree crown, right
        default: break;
    }
    if (index >= 3 && index <= 6)
    {
        const float x = w * (0.745f + 0.045f * static_cast<float> (index - 3));
        return { x, groundY (x) - h * 0.115f - 4.0f };    // fence posts
    }
    // Far away: on the back hill
    const float x = w * (index == 7 ? 0.42f : 0.6f);
    return { x, h * 0.5f };
}

//==============================================================================
void GardenScene::advance (float dt, const Inputs& next)
{
    dt = juce::jlimit (0.0f, 0.1f, dt);
    in = next;
    time += dt;
    const float w = sceneW();
    const float h = sceneH();
    if (w < 10.0f || h < 10.0f)
        return;

    boilClock += dt;
    if (boilClock > 0.125f)
    {
        boilClock = 0.0f;
        ++boil;
    }

    // --- Moods ---------------------------------------------------------------------------
    dusk = approach (dusk, in.keyRoot >= 0 && in.minor ? 1.0f : 0.0f, dt, 3.0f);
    sunPulse = approach (sunPulse, in.open, dt, in.open > sunPulse ? 0.05f : 0.6f);

    for (int k = 1; k <= 4; ++k)
    {
        const bool present = (in.bedKind[0] == k && in.bedGain[0] > 1.0e-4f) || (in.bedKind[1] == k && in.bedGain[1] > 1.0e-4f);
        kinds[k] = approach (kinds[k], present ? 1.0f : 0.0f, dt, 2.0f);
    }
    const float anyKind = juce::jmin (1.0f, kinds[1] + kinds[2] + kinds[3] + kinds[4]);
    // The Nature knob sets the weather; the beds playing decide which weather; playing makes it swell.
    const float natureVis = in.nature * (0.35f + 0.65f * in.activity);
    auto weather = [&] (int k, float fallback) { return natureVis * (kinds[k] + (1.0f - anyKind) * fallback); };
    rainAmount = approach (rainAmount, weather (kRain, 0.3f), dt, 0.8f);
    windAmount = approach (windAmount, 0.15f + weather (kAir, 0.4f), dt, 0.8f);
    waterAmount = approach (waterAmount, weather (kWater, 0.4f), dt, 0.8f);
    lifeAmount = approach (lifeAmount, weather (kLife, 0.2f), dt, 0.8f);

    // --- Events from the engine --------------------------------------------------------------
    if (! primed)
    {
        lastCalls = in.calls;
        lastTriggers = in.triggers;
        lastSwells = in.swellCount;
        lastGrains = in.grainCount;
        lastMoves = in.whistleMoves;
        lastOnsets = in.onsets;
        primed = true;
    }

    if (in.calls != lastCalls)
    {
        spawnSinger (in.callPan, in.callDistance);
        lastCalls = in.calls;
    }
    if (in.onsets != lastOnsets)
    {
        bounce = 1.0f;
        lastOnsets = in.onsets;
    }
    bounce = approach (bounce, 0.0f, dt, 0.15f);

    if (in.triggers != lastTriggers)
    {
        // A hit: a dew drop sparkles somewhere on the flowers or the tree, and the pond plinks.
        lastTriggers = in.triggers;
        for (auto& s : sparkles)
            if (! s.alive)
            {
                const int flowers = juce::jmin (kNumFlowers, static_cast<int> (std::ceil (in.macro * static_cast<float> (kNumFlowers))));
                const bool onTree = flowers == 0 || random.nextFloat() < 0.35f;
                const auto onFlower = flowerBase (random.nextInt (juce::jmax (1, flowers)));
                s.x = onTree ? w * (0.07f + 0.13f * random.nextFloat()) : onFlower.x;
                s.y = onTree ? h * (0.12f + 0.3f * random.nextFloat()) : onFlower.y - 20.0f - 6.0f * random.nextFloat();
                s.age = 0.0f;
                s.size = 4.0f + 7.0f * in.tune;
                s.alive = true;
                break;
            }
        const auto c = pondCentre();
        addRing (c.x + (random.nextFloat() - 0.5f) * w * 0.16f, c.y + (random.nextFloat() - 0.5f) * h * 0.05f, 0.7f);
    }

    if (in.swellCount != lastSwells)
    {
        lastSwells = in.swellCount;
        for (int k = 0; k < 4; ++k)
            for (auto& b : bubbles)
                if (! b.alive)
                {
                    const auto c = pondCentre();
                    b = { c.x + (random.nextFloat() - 0.5f) * w * 0.15f, c.y - 2.0f, 2.5f + 4.0f * random.nextFloat(), -0.25f * static_cast<float> (k), random.nextFloat() * 6.0f, true };
                    break;
                }
    }
    bubbleCarry += dt * in.swells * 0.5f;
    while (bubbleCarry >= 1.0f)
    {
        bubbleCarry -= 1.0f;
        for (auto& b : bubbles)
            if (! b.alive)
            {
                const auto c = pondCentre();
                b = { c.x + (random.nextFloat() - 0.5f) * w * 0.15f, c.y - 2.0f, 2.0f + 2.5f * random.nextFloat(), 0.0f, random.nextFloat() * 6.0f, true };
                break;
            }
    }

    if (in.grainCount != lastGrains)
    {
        grainFlash = 1.0f;
        lastGrains = in.grainCount;
    }
    grainFlash = approach (grainFlash, 0.0f, dt, 0.25f);

    if (in.whistleMoves != lastMoves)
    {
        lastMoves = in.whistleMoves;
        if (in.whistles > 0.01f)
        {
            const auto p = perchPoint (0);
            addNote (p.x + 10.0f, p.y - 14.0f - (in.whistleNote >= 0 ? static_cast<float> ((in.whistleNote % 12)) : 0.0f), palette::lilac);
            whistleSing = 1.0f;
        }
    }
    whistleSing = approach (whistleSing, in.whistleNote >= 0 ? 0.35f : 0.0f, dt, 0.3f);

    // --- Rain -------------------------------------------------------------------------------
    rainCarry += dt * rainAmount * 110.0f;
    while (rainCarry >= 1.0f)
    {
        rainCarry -= 1.0f;
        for (auto& d : drops)
            if (! d.alive)
            {
                d.x = w * (0.27f + 0.24f * random.nextFloat());
                d.y = h * 0.2f + random.nextFloat() * 6.0f;
                d.vy = h * (1.7f + 0.5f * random.nextFloat());
                d.len = 6.0f + 5.0f * random.nextFloat();
                d.alive = true;
                break;
            }
    }
    for (auto& d : drops)
    {
        if (! d.alive)
            continue;
        d.y += d.vy * dt;
        d.x += windAmount * 30.0f * dt;
        const auto c = pondCentre();
        const bool inPond = std::abs (d.x - c.x) < w * 0.11f && d.y > c.y - h * 0.04f;
        if (d.y > groundY (d.x) + 6.0f || inPond)
        {
            d.alive = false;
            if (inPond || random.nextFloat() < 0.35f)
                addRing (d.x, d.y, inPond ? 0.45f : 0.25f);
        }
    }

    // --- Pond ripples -------------------------------------------------------------------------
    rippleCarry += dt * (0.2f + 2.2f * waterAmount);
    while (rippleCarry >= 1.0f)
    {
        rippleCarry -= 1.0f;
        const auto c = pondCentre();
        addRing (c.x + (random.nextFloat() - 0.5f) * w * 0.18f, c.y + (random.nextFloat() - 0.5f) * h * 0.06f, 0.5f + 0.5f * waterAmount);
    }
    for (auto& r : rings)
        if (r.alive && (r.age += dt) > 1.4f)
            r.alive = false;

    // --- Birds flying over (Wildlife) --------------------------------------------------------
    {
        int flying = 0;
        for (const auto& f : flyers)
            flying += f.alive ? 1 : 0;
        const int wanted = juce::roundToInt (in.wildlife * (1.5f + 2.5f * in.activity));
        if (flying < wanted && random.nextFloat() < dt * 0.8f)
            for (auto& f : flyers)
                if (! f.alive)
                {
                    const bool fromLeft = random.nextBool();
                    f.size = 6.0f + 5.0f * random.nextFloat();
                    f.x = fromLeft ? -20.0f : w + 20.0f;
                    f.y = h * (0.08f + 0.3f * random.nextFloat());
                    f.vx = (fromLeft ? 1.0f : -1.0f) * (35.0f + 40.0f * random.nextFloat()) * (0.6f + f.size / 12.0f);
                    f.phase = random.nextFloat() * 6.0f;
                    f.alive = true;
                    break;
                }
        for (auto& f : flyers)
        {
            if (! f.alive)
                continue;
            f.x += f.vx * dt;
            f.y += std::sin (time * 1.3f + f.phase) * 6.0f * dt;
            f.phase += dt * 9.0f;
            if (f.x < -40.0f || f.x > w + 40.0f)
                f.alive = false;
        }
    }

    // --- Singers: fly in to a perch, sing, fly off ----------------------------------------------
    for (auto& s : singers)
    {
        if (! s.alive)
            continue;
        s.t += dt;
        if (s.state == Singer::State::In)
        {
            const float k = juce::jmin (1.0f, s.t / 0.9f);
            const float e = 1.0f - (1.0f - k) * (1.0f - k);
            s.x = s.fromX + (s.toX - s.fromX) * e;
            s.y = s.fromY + (s.toY - s.fromY) * e - std::sin (k * kPi) * 25.0f;
            if (k >= 1.0f)
            {
                s.state = Singer::State::Perched;
                s.t = 0.0f;
                s.sing = 1.0f;
                addNote (s.x + (s.left ? -8.0f : 8.0f), s.y - s.size, s.colour);
            }
        }
        else if (s.state == Singer::State::Perched)
        {
            s.sing = approach (s.sing, 0.0f, dt, 0.3f);
            if (std::fmod (s.t, 0.7f) < dt && s.t < s.perchTime - 0.5f)
            {
                s.sing = 1.0f;
                addNote (s.x + (s.left ? -8.0f : 8.0f), s.y - s.size, s.colour);
            }
            if (s.t > s.perchTime)
            {
                s.state = Singer::State::Out;
                s.t = 0.0f;
                s.fromX = s.x;
                s.fromY = s.y;
                s.toX = s.left ? -40.0f : w + 40.0f;
                s.toY = h * 0.05f;
            }
        }
        else
        {
            const float k = juce::jmin (1.0f, s.t / 1.2f);
            s.x = s.fromX + (s.toX - s.fromX) * k * k;
            s.y = s.fromY + (s.toY - s.fromY) * k;
            if (k >= 1.0f)
                s.alive = false;
        }
    }

    // --- Wind: leaves and petals tumble across ------------------------------------------------
    blownCarry += dt * juce::jmax (0.0f, windAmount - 0.3f) * 7.0f;
    while (blownCarry >= 1.0f)
    {
        blownCarry -= 1.0f;
        for (auto& b : blown)
            if (! b.alive)
            {
                b.alive = true;
                b.petal = random.nextFloat() < in.macro * 0.6f;
                b.colour = b.petal ? flowerColours[random.nextInt (6)] : (random.nextBool() ? palette::leaf : palette::butter.interpolatedWith (palette::leaf, 0.4f));
                b.x = -15.0f;
                b.y = h * (0.25f + 0.5f * random.nextFloat());
                b.vx = (70.0f + 60.0f * random.nextFloat()) * (0.5f + windAmount);
                b.phase = random.nextFloat() * 6.0f;
                b.spin = (random.nextBool() ? 1.0f : -1.0f) * (3.0f + 4.0f * random.nextFloat());
                b.size = b.petal ? 4.0f + 2.0f * random.nextFloat() : 7.0f + 4.0f * random.nextFloat();
                break;
            }
    }
    for (auto& b : blown)
    {
        if (! b.alive)
            continue;
        b.x += b.vx * dt;
        b.phase += dt;
        b.y += (std::sin (b.phase * 2.3f) * 30.0f + 8.0f) * dt;
        if (b.x > w + 20.0f || b.y > h)
            b.alive = false;
    }

    // --- Water: now and then a fish jumps out of the pond --------------------------------------
    if (fish.alive)
    {
        fish.t += dt / 0.9f;
        if (fish.t >= 1.0f)
        {
            fish.alive = false;
            addRing (fish.x1, fish.y, 0.8f);
        }
    }
    else if (waterAmount > 0.25f && (fishClock += dt * waterAmount) > 2.5f)
    {
        fishClock = 0.0f;
        const auto c = pondCentre();
        const bool right = random.nextBool();
        fish.alive = true;
        fish.t = 0.0f;
        fish.x0 = c.x + (right ? -1.0f : 1.0f) * w * 0.06f;
        fish.x1 = c.x + (right ? 1.0f : -1.0f) * w * 0.04f;
        fish.y = c.y;
        fish.height = h * (0.12f + 0.06f * random.nextFloat());
        fish.colour = random.nextBool() ? palette::coral : palette::peach;
        addRing (fish.x0, fish.y, 0.8f);
    }

    // --- Notes, bubbles, sparkles ----------------------------------------------------------------
    for (auto& n : notes)
    {
        if (! n.alive)
            continue;
        n.age += dt;
        n.y -= 22.0f * dt;
        n.x += (n.vx + 6.0f * std::sin (n.age * 4.0f)) * dt;
        if (n.age > 1.8f)
            n.alive = false;
    }
    for (auto& b : bubbles)
    {
        if (! b.alive)
            continue;
        b.age += dt;
        if (b.age < 0.0f)
            continue;
        b.y -= (28.0f + 6.0f * b.r) * dt;
        b.x += std::sin (b.age * 3.0f + b.wobble) * 10.0f * dt;
        if (b.y < h * 0.42f || b.age > 4.0f)
            b.alive = false;
    }
    for (auto& s : sparkles)
        if (s.alive && (s.age += dt) > 0.7f)
            s.alive = false;

    // --- Clouds and fireflies drift ------------------------------------------------------------
    for (auto& p : puffs)
    {
        p.x += p.speed * (0.6f + windAmount) * dt;
        if (p.x > 1.15f)
            p.x = -0.2f;
    }
    for (auto& m : motes)
    {
        m.phase += dt;
        m.x += 0.02f * noise (m.phase * 0.3f, static_cast<int> (m.seed)) * dt;
        m.y += 0.02f * noise (m.phase * 0.3f + 50.0f, static_cast<int> (m.seed)) * dt;
        if (m.x < 0.0f) m.x += 1.0f;
        if (m.x > 1.0f) m.x -= 1.0f;
        m.y = juce::jlimit (0.3f, 0.92f, m.y);
    }

    repaint();
}

void GardenScene::spawnSinger (float pan, float distance)
{
    const float w = sceneW();
    for (auto& s : singers)
    {
        if (s.alive)
            continue;

        // Close calls land on the tree (left) or the fence (right); far ones on the back hill, small.
        int perch;
        if (distance > 0.7f)
            perch = pan < 0.0f ? 7 : 8;
        else if (pan < 0.0f)
            perch = 1 + random.nextInt (2);
        else
            perch = 3 + random.nextInt (4);

        // Not on a perch that is already taken.
        for (const auto& other : singers)
            if (other.alive && other.perch == perch && other.state != Singer::State::Out)
                return;

        const auto to = perchPoint (perch);
        s = {};
        s.alive = true;
        s.perch = perch;
        s.left = to.x > w * 0.5f; // face the middle
        s.size = 18.0f - 8.0f * distance;
        s.colour = birdColours[random.nextInt (6)];
        s.toX = to.x;
        s.toY = to.y - s.size * 0.55f;
        s.fromX = pan < 0.0f ? -30.0f : w + 30.0f;
        s.fromY = sceneH() * 0.1f;
        s.perchTime = 2.2f + 1.5f * random.nextFloat();
        return;
    }
}

void GardenScene::addNote (float x, float y, juce::Colour colour)
{
    for (auto& n : notes)
        if (! n.alive)
        {
            n = { x, y, (random.nextFloat() - 0.5f) * 14.0f, 0.0f, true, random.nextFloat() < 0.35f, colour };
            return;
        }
}

void GardenScene::addRing (float x, float y, float size)
{
    for (auto& r : rings)
        if (! r.alive)
        {
            r = { x, y, 0.0f, size, true };
            return;
        }
}

//==============================================================================
void GardenScene::paint (juce::Graphics& g)
{
    const auto area = sceneArea();
    if (area.getWidth() < 10.0f || area.getHeight() < 10.0f)
        return;

    // The scenery (and the frame) is one cached picture, redrawn with each boil;
    // only the things that move quickly are drawn every frame.
    const float scale = juce::jmax (1.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
    if (backdrop.isNull() || backdropBoil != boil || std::abs (backdropScale - scale) > 0.01f
        || backdrop.getWidth() != juce::roundToInt (static_cast<float> (getWidth()) * scale)
        || backdrop.getHeight() != juce::roundToInt (static_cast<float> (getHeight()) * scale))
        renderBackdrop (scale);

    g.setOpacity (1.0f); // drawImage uses the current colour's alpha
    g.setImageResamplingQuality (juce::Graphics::lowResamplingQuality);
    g.drawImage (backdrop, getLocalBounds().toFloat());

    {
        juce::Graphics::ScopedSaveState state (g);
        g.reduceClipRegion (area.reduced (2.5f).toNearestInt()); // inside the ink frame
        const auto shake = tremble();
        g.addTransform (juce::AffineTransform::translation (area.getX() + shake.x, area.getY() + shake.y));
        drawMovers (g);
    }

    // Washi tape holding the picture down, on top of everything.
    tape (g, { area.getX() + 34.0f, area.getY() + 6.0f }, -0.28f, 62.0f, palette::pink, 3);
    tape (g, { area.getRight() - 34.0f, area.getY() + 6.0f }, 0.26f, 58.0f, palette::butter, 4);
}

void GardenScene::renderBackdrop (float scale)
{
    backdropScale = scale;
    backdropBoil = boil;
    backdrop = juce::Image (juce::Image::ARGB, juce::jmax (1, juce::roundToInt (static_cast<float> (getWidth()) * scale)),
                            juce::jmax (1, juce::roundToInt (static_cast<float> (getHeight()) * scale)), true);
    juce::Graphics g (backdrop);
    g.addTransform (juce::AffineTransform::scale (scale));

    const auto area = sceneArea();
    juce::Path frame;
    frame.addRoundedRectangle (area, kCorner);
    {
        // A rectangle clip (a rounded one would slow every fill down); the corners are papered over below.
        juce::Graphics::ScopedSaveState state (g);
        g.reduceClipRegion (area.toNearestInt());
        const auto shake = tremble();
        g.addTransform (juce::AffineTransform::translation (area.getX() + shake.x, area.getY() + shake.y));
        drawScenery (g);

        // Wear: yellowed paper, and a scratch or two.
        if (in.wear > 0.01f)
        {
            const float w = sceneW(), h = sceneH();
            g.setColour (juce::Colour (0xffc9a066).withAlpha (0.25f * in.wear));
            g.fillRect (-10.0f, -10.0f, w + 20.0f, h + 20.0f);
            if (in.wear > 0.45f && (boil % 5) < 2)
            {
                const float x = w * (0.5f + 0.45f * noise (static_cast<float> (boil) * 1.7f, 21));
                g.setColour (palette::ink.withAlpha (0.15f * in.wear));
                g.drawLine (x, 0.0f, x + 3.0f, h, 1.0f);
            }
        }
    }
    // Round the corners: paper outside the frame's curve.
    for (int corner = 0; corner < 4; ++corner)
    {
        const bool right = (corner & 1) != 0, bottom = (corner & 2) != 0;
        const juce::Rectangle<float> square (right ? area.getRight() - kCorner : area.getX(), bottom ? area.getBottom() - kCorner : area.getY(), kCorner, kCorner);
        const juce::Point<float> centre (right ? square.getX() : square.getRight(), bottom ? square.getY() : square.getBottom());
        juce::Path outside;
        outside.setUsingNonZeroWinding (false);
        outside.addRectangle (square.expanded (1.0f));
        outside.addEllipse (juce::Rectangle<float> (2.0f * kCorner, 2.0f * kCorner).withCentre (centre));
        juce::Graphics::ScopedSaveState state (g);
        g.reduceClipRegion (square.expanded (1.0f).getSmallestIntegerContainer());
        g.setColour (palette::paper);
        g.fillPath (outside);
    }
    inkStroke (g, frame, 2.4f, 1.2f, 77 + (boil & 1));
}

void GardenScene::drawScenery (juce::Graphics& g)
{
    const float w = sceneW();
    const float h = sceneH();

    // --- Sky ------------------------------------------------------------------------------
    g.setGradientFill (juce::ColourGradient (mix (palette::skyTop, palette::duskTop, dusk), 0.0f, 0.0f,
                                             mix (palette::skyBottom, palette::duskBottom, dusk), 0.0f, h * 0.7f, false));
    g.fillRect (-10.0f, -10.0f, w + 20.0f, h * 0.7f + 10.0f); // the hills cover the rest

    // Pad: soft ribbons of light.
    const float glow = in.pad * (0.25f + 0.75f * juce::jlimit (0.0f, 1.0f, in.padLevel * 2.0f));
    if (glow > 0.01f)
    {
        const juce::Colour bands[] = { palette::mint, palette::lilac, palette::pink };
        for (int b = 0; b < 3; ++b)
        {
            juce::Path ribbon;
            const float base = h * (0.16f + 0.07f * static_cast<float> (b));
            const float thick = h * (0.035f + 0.02f * glow);
            const float speed = 0.25f + 0.1f * static_cast<float> (b);
            ribbon.startNewSubPath (-10.0f, base);
            for (float x = -10.0f; x <= w + 10.0f; x += 12.0f)
                ribbon.lineTo (x, base + h * 0.05f * std::sin (x * 0.008f + time * speed + static_cast<float> (b) * 2.0f));
            for (float x = w + 10.0f; x >= -10.0f; x -= 12.0f)
                ribbon.lineTo (x, base + thick + h * 0.05f * std::sin (x * 0.008f + time * speed + static_cast<float> (b) * 2.0f + 0.4f));
            ribbon.closeSubPath();
            g.setColour (bands[b].withAlpha (0.5f * glow));
            g.fillPath (ribbon);
        }
    }

    // Sun by day, moon at dusk; both breathe with your playing.
    {
        const juce::Point<float> c (w * 0.9f, h * 0.22f);
        const float r = h * 0.085f * (1.0f + 0.12f * sunPulse);
        if (dusk < 0.98f)
        {
            const float a = 1.0f - dusk;
            g.setColour (palette::butter.withAlpha (0.35f * a));
            g.fillEllipse (juce::Rectangle<float> (r * 3.0f, r * 3.0f).withCentre (c));
            juce::Path rays;
            for (int i = 0; i < 10; ++i)
            {
                const float ang = time * 0.15f + static_cast<float> (i) * kPi * 0.2f;
                rays.startNewSubPath (c.getPointOnCircumference (r * 1.25f, ang));
                rays.lineTo (c.getPointOnCircumference (r * (1.6f + 0.15f * sunPulse), ang));
            }
            inkStroke (g, rays, 1.6f, 0.6f, boil, palette::ink.withAlpha (a));
            juce::Path disc;
            disc.addEllipse (juce::Rectangle<float> (2.0f * r, 2.0f * r).withCentre (c));
            scribble (g, disc, palette::butter.withAlpha (a), 0.9f, boil, 2.0f, palette::ink.withAlpha (a), false);
            // A sleepy little smile, and rosy cheeks.
            juce::Path smile;
            smile.addCentredArc (c.x, c.y + r * 0.1f, r * 0.4f, r * 0.3f, 0.0f, kPi * 0.6f, kPi * 1.4f, true);
            g.setColour (palette::ink.withAlpha (a));
            g.strokePath (smile, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.fillEllipse (c.x - r * 0.35f - 1.5f, c.y - r * 0.2f - 1.5f, 3.0f, 3.0f);
            g.fillEllipse (c.x + r * 0.35f - 1.5f, c.y - r * 0.2f - 1.5f, 3.0f, 3.0f);
            g.setColour (palette::coral.withAlpha (0.45f * a));
            g.fillEllipse (c.x - r * 0.72f, c.y + r * 0.05f, r * 0.34f, r * 0.2f);
            g.fillEllipse (c.x + r * 0.38f, c.y + r * 0.05f, r * 0.34f, r * 0.2f);
        }
        if (dusk > 0.02f)
        {
            // Stars
            for (int i = 0; i < 9; ++i)
            {
                const float sx = w * (0.05f + 0.1f * static_cast<float> (i)) + 20.0f * noise (static_cast<float> (i), 5);
                const float sy = h * (0.05f + 0.16f * std::abs (noise (static_cast<float> (i) * 3.0f, 6)));
                const float tw = 0.5f + 0.5f * std::sin (time * 2.0f + static_cast<float> (i) * 1.7f);
                const float sr = 1.6f + 1.4f * tw;
                juce::Path star;
                star.startNewSubPath (sx - sr * 1.6f, sy);
                star.lineTo (sx + sr * 1.6f, sy);
                star.startNewSubPath (sx, sy - sr * 1.6f);
                star.lineTo (sx, sy + sr * 1.6f);
                g.setColour (palette::cloud.withAlpha (dusk * (0.5f + 0.5f * tw)));
                g.strokePath (star, juce::PathStrokeType (1.3f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            }

            // A crescent: the moon minus a bite, outlined on both edges.
            juce::Path moon;
            moon.addEllipse (juce::Rectangle<float> (2.0f * r, 2.0f * r).withCentre (c));
            juce::Path bite;
            bite.addEllipse (juce::Rectangle<float> (2.0f * r, 2.0f * r).withCentre (c.translated (r * 0.55f, -r * 0.3f)));
            juce::Path outside;
            outside.setUsingNonZeroWinding (false);
            outside.addRectangle (moon.getBounds().expanded (6.0f));
            outside.addPath (bite);
            juce::Graphics::ScopedSaveState state (g);
            g.reduceClipRegion (moon.getBounds().expanded (6.0f).toNearestInt());
            g.beginTransparencyLayer (dusk);
            {
                juce::Graphics::ScopedSaveState clip (g);
                g.reduceClipRegion (outside);
                g.setColour (palette::butter.withAlpha (0.3f));
                g.fillEllipse (juce::Rectangle<float> (r * 2.8f, r * 2.8f).withCentre (c));
                scribble (g, moon, palette::cloud, 0.9f, boil, 2.0f, palette::ink, false);
            }
            {
                juce::Graphics::ScopedSaveState clip (g);
                g.reduceClipRegion (moon);
                inkStroke (g, bite, 2.0f, 0.9f, boil + 1);
            }
            g.endTransparencyLayer();
        }
    }

    // Fair-weather clouds drifting.
    for (const auto& p : puffs)
    {
        const juce::Rectangle<float> area (p.x * w, p.y * h, p.w * w, p.w * w * 0.45f);
        puffy (g, cloud (area, p.seed), mix (palette::cloud, palette::duskBottom, dusk * 0.4f), 0.8f, p.seed + boil, 1.6f);
    }

    // The rain cloud gathers with the rain.
    if (rainAmount > 0.02f)
    {
        const float a = juce::jmin (1.0f, rainAmount * 3.0f);
        const juce::Rectangle<float> area (w * 0.25f, h * 0.03f, w * 0.28f, h * 0.2f);
        juce::Graphics::ScopedSaveState state (g);
        g.reduceClipRegion (area.expanded (8.0f).toNearestInt());
        g.beginTransparencyLayer (a);
        puffy (g, cloud (area, 11), mix (palette::cloud, juce::Colour (0xffb8c4d6), juce::jmin (1.0f, rainAmount * 1.5f)), 1.0f, 11 + boil, 1.8f);
        g.endTransparencyLayer();
    }

    // --- Land (cached: it boils at half the rate) ---------------------------------------------
    {
        const float scale = g.getInternalContext().getPhysicalPixelScaleFactor();
        const int variant = (boil / 2) % kLandVariants;
        auto& l = lands[static_cast<size_t> (variant)];
        if (l.image.isNull() || std::abs (l.scale - scale) > 0.01f || std::abs (l.dusk - dusk) > 0.04f
            || l.image.getWidth() != juce::roundToInt (w * scale))
        {
            l.scale = scale;
            l.dusk = dusk;
            renderLand (variant);
        }
        g.setOpacity (1.0f);
        g.setImageResamplingQuality (juce::Graphics::lowResamplingQuality); // drawn 1:1
        g.drawImage (l.image, { 0.0f, 0.0f, w, h });
    }

    // Mist (Reverb) over the valley
    if (in.space > 0.02f)
    {
        for (int i = 0; i < 3; ++i)
        {
            const float y = h * (0.5f + 0.07f * static_cast<float> (i));
            const float drift = std::sin (time * 0.1f + static_cast<float> (i)) * 30.0f;
            juce::Path band;
            band.addRoundedRectangle (-40.0f + drift + static_cast<float> (i) * 60.0f, y, w * 0.8f, h * 0.06f, h * 0.03f);
            g.setColour (palette::cloud.withAlpha (0.28f * in.space));
            g.fillPath (band);
        }
    }

    // Grass, leaning with the wind
    {
        juce::Path grass;
        const auto c = pondCentre();
        for (float x = 6.0f; x < w; x += 17.0f)
        {
            if (std::abs (x - c.x) < w * 0.13f && groundY (x) > c.y - h * 0.08f)
                continue;
            const float base = groundY (x) + 3.0f;
            for (int b = -1; b <= 1; ++b)
            {
                const float lean = (windAmount * 7.0f + 2.0f) * std::sin (time * (1.2f + windAmount * 2.0f) + x * 0.05f + static_cast<float> (b))
                                   + static_cast<float> (b) * 3.0f;
                const float len = 7.0f + 4.0f * std::abs (noise (x * 0.1f + static_cast<float> (b), 4));
                grass.startNewSubPath (x + static_cast<float> (b) * 2.5f, base);
                grass.quadraticTo (x + static_cast<float> (b) * 2.5f + lean * 0.3f, base - len * 0.6f, x + static_cast<float> (b) * 2.5f + lean, base - len);
            }
        }
        // Little tufts in the meadow below.
        for (int i = 0; i < 14; ++i)
        {
            const float x = w * (0.04f + 0.068f * static_cast<float> (i)) + 9.0f * noise (static_cast<float> (i), 41);
            if (std::abs (x - c.x) < w * 0.15f)
                continue;
            const float base = h * (0.86f + 0.08f * std::abs (noise (static_cast<float> (i) * 2.3f, 42)));
            for (int b = -1; b <= 1; ++b)
            {
                const float lean = (windAmount * 5.0f + 1.5f) * std::sin (time * (1.2f + windAmount * 2.0f) + x * 0.05f) + static_cast<float> (b) * 2.5f;
                grass.startNewSubPath (x + static_cast<float> (b) * 2.0f, base);
                grass.quadraticTo (x + static_cast<float> (b) * 2.0f + lean * 0.3f, base - 4.0f, x + static_cast<float> (b) * 2.0f + lean, base - 7.0f);
            }
        }
        g.setColour (mix (palette::leafDark, palette::leafDark.darker (0.3f), dusk));
        g.strokePath (grass, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // Flowers open with Overgrow (along the hill, then in the meadow) and hop on each pick
    {
        const float grown = in.macro * static_cast<float> (kNumFlowers);
        const int count = juce::jmin (kNumFlowers, static_cast<int> (std::ceil (grown)));
        for (int i = 0; i < count; ++i)
        {
            const float open = juce::jlimit (0.0f, 1.0f, grown - static_cast<float> (i));
            const auto base = flowerBase (i);
            const float stem = (13.0f + 7.0f * static_cast<float> (i % 3)) * (0.4f + 0.6f * open) + bounce * 3.0f;
            const float sway = windAmount * 3.5f * std::sin (time * 1.6f + static_cast<float> (i));
            juce::Path s;
            s.startNewSubPath (base);
            s.quadraticTo (base.x + sway * 0.5f, base.y - stem * 0.5f, base.x + sway, base.y - stem);
            g.setColour (palette::leafDark);
            g.strokePath (s, juce::PathStrokeType (1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            if (i % 2 == 0)
                scribble (g, leaf ({ base.x + sway * 0.25f, base.y - stem * 0.3f }, 8.0f, 3.0f, (i % 4 == 0) ? -0.5f : kPi + 0.5f),
                          palette::leaf, 0.2f, i + 500, 1.0f, palette::ink, false);
            flower (g, { base.x + sway, base.y - stem }, (6.0f + 2.0f * static_cast<float> (i % 3)) * (0.3f + 0.7f * open),
                    flowerColours[i % 6], i * 13 + boil % 2, open);
        }
    }

    // Vines climbing the frame with Overgrow
    {
        const float growth = juce::jlimit (0.0f, 1.0f, in.macro * 1.15f);
        for (int side = 0; side < 2 && growth >= 0.02f; ++side)
        {
            const float x0 = side == 0 ? 6.0f : w - 6.0f;
            const float top = h - growth * h * 0.95f;
            juce::Path vine;
            vine.startNewSubPath (x0, h + 4.0f);
            int leafIndex = 0;
            for (float y = h; y >= top; y -= 6.0f)
            {
                const float x = x0 + (side == 0 ? 1.0f : -1.0f) * (6.0f + 5.0f * std::sin (y * 0.06f + static_cast<float> (side)));
                vine.lineTo (x, y);
                if (static_cast<int> (y) % 28 < 6 && y < h - 8.0f)
                {
                    const bool outward = (leafIndex++ % 2 == 0);
                    const float dir = side == 0 ? (outward ? -0.5f : 0.5f) : (outward ? kPi + 0.5f : kPi - 0.5f);
                    scribble (g, leaf ({ x, y }, 15.0f, 5.0f, dir - kPi * 0.15f + 0.12f * std::sin (time + y)),
                              palette::leaf, 0.3f, static_cast<int> (y) + side * 100, 1.1f, palette::ink, false);
                }
            }
            inkStroke (g, vine, 2.2f, 0.4f, side + 3, palette::leafDark);
            if (growth > 0.6f)
                flower (g, { x0 + (side == 0 ? 9.0f : -9.0f), top + 4.0f }, 6.0f + 3.0f * (growth - 0.6f) / 0.4f,
                        side == 0 ? palette::pink : palette::lilac, 90 + side, 1.0f);
        }
    }
}

juce::Point<float> GardenScene::flowerBase (int index) const
{
    // Along the crest of the hill first, then down in the meadow on either side of the pond.
    constexpr float crest[] = { 0.30f, 0.68f, 0.45f, 0.92f, 0.24f, 0.56f, 0.36f, 0.73f };
    constexpr float meadow[] = { 0.22f, 0.80f, 0.31f, 0.70f, 0.12f, 0.90f, 0.27f, 0.75f };
    constexpr float meadowY[] = { 0.90f, 0.93f, 0.97f, 0.88f, 0.95f, 0.89f, 0.84f, 0.98f };
    const float w = sceneW();
    const float h = sceneH();
    const int k = index / 2;
    if (index % 2 == 0)
    {
        const float x = w * crest[k % 8];
        return { x, groundY (x) + 3.0f };
    }
    return { w * meadow[k % 8], h * meadowY[k % 8] };
}

void GardenScene::renderLand (int variant)
{
    const float fw = sceneW();
    const float fh = sceneH();
    auto& target = lands[static_cast<size_t> (variant)];
    const float s = target.scale > 0.0f ? target.scale : 1.0f;
    target.image = juce::Image (juce::Image::ARGB, juce::jmax (1, juce::roundToInt (fw * s)), juce::jmax (1, juce::roundToInt (fh * s)), true);
    juce::Graphics g (target.image);
    g.addTransform (juce::AffineTransform::scale (s));
    const int seed = variant * 7;
    const auto night = [this] (juce::Colour c) { return mix (c, c.withMultipliedSaturation (0.8f).darker (0.25f).withRotatedHue (0.03f), dusk); };

    // Back hill
    {
        juce::Path hill;
        hill.startNewSubPath (-10.0f, fh + 10.0f);
        for (float x = -10.0f; x <= fw + 10.0f; x += 8.0f)
        {
            const float u = x / fw;
            hill.lineTo (x, fh * (0.56f - 0.07f * std::sin (u * kPi * 1.2f + 0.3f) - 0.03f * std::sin (u * kPi * 3.1f)));
        }
        hill.lineTo (fw + 10.0f, fh + 10.0f);
        hill.closeSubPath();
        scribble (g, hill, night (palette::hillBack), 1.2f, seed + 1, 2.0f);
    }

    // Fence on the right (perches for birds)
    {
        juce::Path posts, rails;
        for (int i = 0; i < 4; ++i)
        {
            const float x = fw * (0.745f + 0.045f * static_cast<float> (i));
            const float top = groundY (x) - fh * 0.115f;
            juce::Path post;
            post.addRoundedRectangle (x - 4.0f, top, 8.0f, fh * 0.13f, 2.0f);
            scribble (g, post, night (palette::bark.brighter (0.2f)), 0.6f, seed + 30 + i, 1.6f, palette::ink, false);
        }
        for (const float level : { 0.04f, 0.085f })
        {
            juce::Path rail;
            const float x0 = fw * 0.745f, x1 = fw * (0.745f + 0.045f * 3.0f);
            rail.startNewSubPath (x0, groundY (x0) - fh * level);
            rail.lineTo (x1, groundY (x1) - fh * level);
            inkStroke (g, rail, 2.2f, 0.7f, seed + 40 + static_cast<int> (level * 100.0f));
        }
    }

    // Front hill
    {
        juce::Path hill;
        hill.startNewSubPath (-10.0f, fh + 10.0f);
        for (float x = -10.0f; x <= fw + 10.0f; x += 8.0f)
            hill.lineTo (x, groundY (x));
        hill.lineTo (fw + 10.0f, fh + 10.0f);
        hill.closeSubPath();
        scribble (g, hill, night (palette::hillFront), 1.2f, seed + 2, 2.0f);
    }

    // Pond
    {
        const auto c = pondCentre();
        juce::Path pond;
        pond.addEllipse (c.x - fw * 0.12f, c.y - fh * 0.065f, fw * 0.24f, fh * 0.13f);
        scribble (g, pond, night (palette::water), 1.0f, seed + 3, 2.0f);
        juce::Path shine;
        shine.addCentredArc (c.x - fw * 0.04f, c.y - fh * 0.01f, fw * 0.05f, fh * 0.025f, 0.0f, -2.2f, -1.0f, true);
        g.setColour (palette::cloud.withAlpha (0.8f));
        g.strokePath (shine, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // Tree: trunk, branch, crown
    {
        const float tx = fw * 0.13f;
        juce::Path trunk;
        trunk.startNewSubPath (tx - 9.0f, groundY (tx) + 6.0f);
        trunk.quadraticTo (tx - 5.0f, fh * 0.55f, tx - 6.0f, fh * 0.3f);
        trunk.lineTo (tx + 7.0f, fh * 0.3f);
        trunk.quadraticTo (tx + 5.0f, fh * 0.55f, tx + 11.0f, groundY (tx) + 6.0f);
        trunk.closeSubPath();
        scribble (g, trunk, night (palette::bark), 0.8f, seed + 4, 2.0f);

        juce::Path branch;
        branch.startNewSubPath (tx + 4.0f, fh * 0.56f);
        branch.quadraticTo (fw * 0.18f, fh * 0.5f, fw * 0.245f, fh * 0.48f);
        branch.lineTo (fw * 0.243f, fh * 0.495f);
        branch.quadraticTo (fw * 0.18f, fh * 0.53f, tx + 4.0f, fh * 0.6f);
        branch.closeSubPath();
        scribble (g, branch, night (palette::bark), 0.6f, seed + 5, 1.6f, palette::ink, false);
        // A leaf on the branch tip
        scribble (g, leaf ({ fw * 0.244f, fh * 0.485f }, 14.0f, 5.0f, -0.6f), night (palette::leaf), 0.4f, seed + 6, 1.2f, palette::ink, false);

        juce::Path crown;
        const juce::Point<float> cc (tx, fh * 0.27f);
        const float rx = fw * 0.07f, ry = fh * 0.13f;
        crown.addEllipse (cc.x - rx, cc.y - ry, 2.0f * rx, 2.0f * ry);
        crown.addEllipse (cc.x - rx * 1.6f, cc.y - ry * 0.3f, 1.6f * rx, 1.4f * ry);
        crown.addEllipse (cc.x, cc.y - ry * 0.35f, 1.6f * rx, 1.4f * ry);
        crown.addEllipse (cc.x - rx * 0.9f, cc.y - ry * 1.25f, 1.8f * rx, 1.3f * ry);
        crown.addEllipse (cc.x - rx * 0.8f, cc.y + ry * 0.2f, 1.6f * rx, 1.2f * ry);
        puffy (g, crown, night (palette::leaf), 1.2f, seed + 7, 2.0f);
        // A few apples / blossoms on the crown
        for (int i = 0; i < 4; ++i)
        {
            const float ax = cc.x + rx * (-1.0f + 0.65f * static_cast<float> (i)) + 4.0f * noise (static_cast<float> (i), 8);
            const float ay = cc.y + ry * (0.1f + 0.35f * std::sin (static_cast<float> (i) * 2.1f));
            juce::Path apple;
            apple.addEllipse (ax - 3.5f, ay - 3.5f, 7.0f, 7.0f);
            scribble (g, apple, palette::coral, 0.3f, seed + 60 + i, 1.0f, palette::ink, false);
        }
    }
}

void GardenScene::drawMovers (juce::Graphics& g)
{
    const float w = sceneW();
    const float h = sceneH();

    // Wind: curly strokes drifting across.
    if (windAmount > 0.25f)
    {
        const float a = juce::jmin (1.0f, (windAmount - 0.25f) * 2.0f);
        for (int i = 0; i < 3; ++i)
        {
            const float x = std::fmod (time * (50.0f + 15.0f * static_cast<float> (i)) + static_cast<float> (i) * w * 0.37f, w + 160.0f) - 80.0f;
            const float y = h * (0.3f + 0.08f * static_cast<float> (i));
            juce::Path curl;
            curl.startNewSubPath (x - 60.0f, y);
            curl.cubicTo (x - 30.0f, y - 8.0f, x - 10.0f, y + 8.0f, x + 10.0f, y);
            curl.addCentredArc (x + 10.0f, y - 7.0f, 7.0f, 7.0f, 0.0f, kPi, kPi * 2.6f, false);
            inkStroke (g, curl, 1.5f, 0.5f, boil + i, palette::ink.withAlpha (0.45f * a));
        }
    }

    // Pond ripples
    for (const auto& r : rings)
    {
        if (! r.alive)
            continue;
        const float k = r.age / 1.4f;
        const float rx = (6.0f + 26.0f * k) * r.size;
        g.setColour (palette::cloud.withAlpha (0.9f * (1.0f - k)));
        g.drawEllipse (r.x - rx, r.y - rx * 0.35f, 2.0f * rx, rx * 0.7f, 1.4f);
    }

    // Bees (life beds) drifting around the flowers
    {
        const int bees = juce::roundToInt (lifeAmount * 5.0f);
        for (int i = 0; i < bees; ++i)
        {
            const float bx = w * (0.3f + 0.4f * (0.5f + 0.5f * noise (time * 0.25f + static_cast<float> (i) * 10.0f, 31)));
            const float by = h * (0.6f + 0.12f * noise (time * 0.4f + static_cast<float> (i) * 7.0f, 32));
            const float flapping = std::sin (time * 40.0f + static_cast<float> (i)) * 2.0f;
            g.setColour (palette::cloud.withAlpha (0.9f));
            g.fillEllipse (bx - 4.0f, by - 9.0f - flapping, 6.0f, 6.0f);
            g.fillEllipse (bx - 0.5f, by - 9.5f + flapping, 6.0f, 6.0f);
            g.setColour (palette::ink.withAlpha (0.6f));
            g.drawEllipse (bx - 4.0f, by - 9.0f - flapping, 6.0f, 6.0f, 0.8f);
            g.drawEllipse (bx - 0.5f, by - 9.5f + flapping, 6.0f, 6.0f, 0.8f);
            juce::Path body;
            body.addEllipse (bx - 5.5f, by - 3.5f, 11.0f, 7.5f);
            g.setColour (palette::butter);
            g.fillPath (body);
            g.setColour (palette::ink);
            g.strokePath (body, juce::PathStrokeType (1.2f));
            g.drawLine (bx - 1.0f, by - 3.3f, bx - 1.0f, by + 3.8f, 1.6f);
            g.drawLine (bx + 2.5f, by - 3.0f, bx + 2.5f, by + 3.5f, 1.6f);
        }
    }

    // Rain
    {
        juce::Path rain;
        for (const auto& d : drops)
            if (d.alive)
            {
                rain.startNewSubPath (d.x, d.y);
                rain.lineTo (d.x - windAmount * 3.0f, d.y - d.len);
            }
        g.setColour (juce::Colour (0xff6fa8d6));
        g.strokePath (rain, juce::PathStrokeType (1.7f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // Leaves and petals in the wind
    for (const auto& b : blown)
    {
        if (! b.alive)
            continue;
        const float angle = b.phase * b.spin;
        if (b.petal)
        {
            juce::Path petal;
            petal.addEllipse (-b.size, -b.size * 0.55f, 2.0f * b.size, 1.1f * b.size);
            petal.applyTransform (juce::AffineTransform::rotation (angle).translated (b.x, b.y));
            g.setColour (b.colour);
            g.fillPath (petal);
            g.setColour (palette::ink.withAlpha (0.7f));
            g.strokePath (petal, juce::PathStrokeType (1.0f));
        }
        else
        {
            auto l = leaf ({ b.x - b.size * 0.5f * std::cos (angle), b.y - b.size * 0.5f * std::sin (angle) }, b.size, b.size * 0.38f, angle);
            g.setColour (b.colour);
            g.fillPath (l);
            g.setColour (palette::ink);
            g.strokePath (l, juce::PathStrokeType (1.1f));
        }
    }

    // A fish jumping
    if (fish.alive)
    {
        const float t = fish.t;
        const float x = fish.x0 + (fish.x1 - fish.x0) * t;
        const float y = fish.y - fish.height * 4.0f * t * (1.0f - t);
        const float dir = fish.x1 > fish.x0 ? 1.0f : -1.0f;
        const float tilt = dir * (-1.1f + 2.2f * t);
        juce::Path body;
        body.addEllipse (-8.0f, -4.5f, 16.0f, 9.0f);
        body.startNewSubPath (-7.0f, 0.0f);
        body.lineTo (-13.0f, -5.0f);
        body.lineTo (-12.0f, 5.0f);
        body.closeSubPath();
        auto transform = juce::AffineTransform::rotation (tilt).translated (x, y);
        if (dir < 0.0f)
            transform = juce::AffineTransform::scale (-1.0f, 1.0f).rotated (tilt).translated (x, y);
        body.applyTransform (transform);
        g.setColour (fish.colour);
        g.fillPath (body);
        g.setColour (palette::ink);
        g.strokePath (body, juce::PathStrokeType (1.3f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        const auto eye = juce::Point<float> (4.0f, -1.0f).transformedBy (transform);
        g.fillEllipse (eye.x - 1.2f, eye.y - 1.2f, 2.4f, 2.4f);
        // Drops flung off it
        g.setColour (juce::Colour (0xff6fa8d6));
        for (int i = 0; i < 3; ++i)
            g.fillEllipse (x - dir * (10.0f + 5.0f * static_cast<float> (i)), y + 4.0f + 3.0f * std::sin (t * 9.0f + static_cast<float> (i)), 2.5f, 2.5f);
    }

    // Bubbles (Swells)
    for (const auto& b : bubbles)
    {
        if (! b.alive || b.age < 0.0f)
            continue;
        const float a = juce::jlimit (0.0f, 1.0f, 1.0f - b.age / 4.0f);
        g.setColour (palette::cloud.withAlpha (0.45f * a));
        g.fillEllipse (b.x - b.r, b.y - b.r, 2.0f * b.r, 2.0f * b.r);
        g.setColour (palette::waterDeep.darker (0.3f).withAlpha (0.8f * a));
        g.drawEllipse (b.x - b.r, b.y - b.r, 2.0f * b.r, 2.0f * b.r, 1.1f);
        g.setColour (palette::cloud.withAlpha (a));
        g.fillEllipse (b.x - b.r * 0.45f, b.y - b.r * 0.55f, b.r * 0.5f, b.r * 0.5f);
    }

    // Fireflies (Grains): glow brighter at dusk
    {
        const int count = juce::roundToInt (in.grains * static_cast<float> (motes.size()));
        const float night = 0.6f + 0.4f * dusk;
        for (int i = 0; i < count; ++i)
        {
            const auto& m = motes[static_cast<size_t> (i)];
            const float tw = 0.5f + 0.5f * std::sin (m.phase * 3.0f + m.seed);
            const float a = juce::jlimit (0.0f, 1.0f, (0.25f + 0.5f * tw + 0.5f * grainFlash) * night);
            const float x = m.x * w, y = m.y * h;
            g.setColour (palette::butter.withAlpha (0.4f * a));
            g.fillEllipse (x - 5.0f, y - 5.0f, 10.0f, 10.0f);
            g.setColour (juce::Colour (0xfffff2a0).withAlpha (a));
            g.fillEllipse (x - 1.8f, y - 1.8f, 3.6f, 3.6f);
        }
    }

    // The whistler on its branch
    if (in.whistles > 0.01f)
    {
        const auto p = perchPoint (0);
        const float bob = std::sin (time * 2.0f) * 1.0f + whistleSing * 1.5f;
        const float a = juce::jmin (1.0f, in.whistles * 4.0f);
        juce::Graphics::ScopedSaveState state (g);
        if (a < 0.99f)
        {
            g.reduceClipRegion (juce::Rectangle<float> (60.0f, 50.0f).withCentre (p).toNearestInt());
            g.beginTransparencyLayer (a);
        }
        bird (g, { p.x, p.y - 7.0f - bob }, 15.0f, whistleSing, true, palette::lilac, false, whistleSing > 0.4f);
        if (a < 0.99f)
            g.endTransparencyLayer();
    }

    // Singers (Wildlife calls)
    for (const auto& s : singers)
    {
        if (! s.alive)
            continue;
        const bool perched = s.state == Singer::State::Perched;
        const float flap = perched ? s.sing : 0.5f + 0.5f * std::sin (time * 18.0f);
        if (perched)
            bird (g, { s.x, s.y }, s.size, s.sing, true, s.colour, s.left, s.sing > 0.4f);
        else
            bird (g, { s.x, s.y }, s.size * 0.8f, flap, false, s.colour, s.left);
    }

    // Birds flying over
    for (const auto& f : flyers)
        if (f.alive)
            bird (g, { f.x, f.y }, f.size, 0.5f + 0.5f * std::sin (f.phase), false, palette::ink, f.vx < 0.0f);

    // Notes
    for (const auto& n : notes)
        if (n.alive)
            musicNote (g, { n.x, n.y }, 12.0f, n.colour, n.beamed, juce::jlimit (0.0f, 1.0f, 1.6f - n.age));

    // Sparkles (Tune)
    for (const auto& s : sparkles)
    {
        if (! s.alive)
            continue;
        const float k = s.age / 0.7f;
        const float r = s.size * (0.4f + 0.8f * std::sin (k * kPi));
        juce::Path star;
        for (int i = 0; i < 8; ++i)
        {
            const float ang = static_cast<float> (i) * kPi * 0.25f;
            const float rr = (i % 2 == 0) ? r : r * 0.3f;
            const juce::Point<float> p (s.x + rr * std::sin (ang), s.y - rr * std::cos (ang));
            if (i == 0)
                star.startNewSubPath (p);
            else
                star.lineTo (p);
        }
        star.closeSubPath();
        g.setColour (palette::cloud.withAlpha (1.0f - k));
        g.fillPath (star);
        g.setColour (palette::sky.darker (0.3f).withAlpha (1.0f - k));
        g.strokePath (star, juce::PathStrokeType (1.0f));
    }
}
