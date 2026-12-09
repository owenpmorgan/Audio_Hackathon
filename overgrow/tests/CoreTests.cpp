// Unit tests for the portable DSP core. No JUCE: this file only sees Source/core.

#include "OvergrowEngine.h"
#include "CounterMelody.h"
#include "EnvelopeFollower.h"
#include "GrainCloud.h"
#include "KeyEstimator.h"
#include "KeyResonator.h"
#include "OneShotPool.h"
#include "OnsetDetector.h"
#include "PitchTracker.h"
#include "ReverseSwell.h"
#include "SampleConditioner.h"
#include "SampleEq.h"
#include "SpaceReverb.h"
#include "SpectralBloom.h"
#include "SpscQueue.h"
#include "TapeWear.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <new>
#include <set>
#include <thread>
#include <tuple>
#include <vector>

using namespace overgrow;

//==============================================================================
// Allocation tripwire: counts heap activity on threads that set tlTrap.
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
void operator delete (void* p) noexcept
{
    if (tlTrap && p != nullptr)
        ++gTrappedHeapOps;
    std::free (p);
}
void operator delete[] (void* p) noexcept { operator delete (p); }
void operator delete (void* p, std::size_t) noexcept { operator delete (p); }
void operator delete[] (void* p, std::size_t) noexcept { operator delete (p); }

//==============================================================================
namespace
{
int gFailures = 0;
int gChecks = 0;

#define CHECK(cond, ...)                                              \
    do                                                                \
    {                                                                 \
        ++gChecks;                                                    \
        if (! (cond))                                                 \
        {                                                             \
            ++gFailures;                                              \
            std::printf ("  FAIL %s:%d  %s  ", __FILE__, __LINE__, #cond); \
            std::printf (__VA_ARGS__);                                \
            std::printf ("\n");                                       \
        }                                                             \
    } while (false)

constexpr float kRate = 48000.0f;

/** Guitar-ish pluck: fast transient decay into a slower sustain, a few harmonics.
    Lasts `seconds`, then is damped over 5 ms (like the next note on the same string). */
void AddPluck (std::vector<float>& buf, size_t start, float amp, float freq, float seconds)
{
    const auto n = static_cast<size_t> (seconds * kRate);
    const auto damp = static_cast<size_t> (0.005f * kRate);
    for (size_t i = 0; i < n && start + i < buf.size(); ++i)
    {
        const float t = static_cast<float> (i) / kRate;
        const float mute = i + damp > n ? static_cast<float> (n - i) / static_cast<float> (damp) : 1.0f;
        const float env = mute * amp * (0.6f * std::exp (-t / 0.04f) + 0.4f * std::exp (-t / 0.8f));
        const float w = 2.0f * kPi * freq * t;
        buf[start + i] += env * (0.7f * std::sin (w) + 0.2f * std::sin (2.0f * w) + 0.1f * std::sin (3.0f * w));
    }
}

int CountOnsets (const std::vector<float>& signal, float thresholdDb, std::vector<float>* strengths = nullptr)
{
    EnvelopeFollower env;
    env.Init (kRate);
    env.SetAttackMs (0.5f); // same fast follower the engine uses for onsets
    env.SetReleaseMs (20.0f);
    OnsetDetector det;
    det.Init (kRate);
    det.SetThresholdDb (thresholdDb);

    int count = 0;
    for (float x : signal)
    {
        float strength = 0.0f;
        if (det.Process (env.Process (x), strength))
        {
            ++count;
            if (strengths != nullptr)
                strengths->push_back (strength);
        }
    }
    return count;
}

/** Synthetic decaying sine "ping", already at kRate. */
Sample* MakePing (uint32_t id, PoolId pool, float freq, float seconds)
{
    auto* s = new Sample();
    s->numFrames = static_cast<uint32_t> (seconds * kRate);
    s->numChannels = 1;
    s->sampleRate = kRate;
    s->id = id;
    s->pool = pool;
    s->data.resize (s->numFrames);
    for (uint32_t i = 0; i < s->numFrames; ++i)
    {
        const float t = static_cast<float> (i) / kRate;
        s->data[i] = 0.8f * std::exp (-t / (seconds * 0.3f)) * std::sin (2.0f * kPi * freq * t);
    }
    return s;
}

//==============================================================================
void TestSpscQueue()
{
    std::printf ("SpscQueue\n");

    SpscQueue<int, 8> q;
    for (int i = 0; i < 8; ++i)
        CHECK (q.Push (i), "push %d", i);
    CHECK (! q.Push (99), "push into full queue must fail");

    int v = -1;
    for (int i = 0; i < 8; ++i)
        CHECK (q.Pop (v) && v == i, "pop %d got %d", i, v);
    CHECK (! q.Pop (v), "pop from empty queue must fail");

    // Two-thread stress: order preserved, nothing lost.
    SpscQueue<uint32_t, 64> stress;
    constexpr uint32_t kCount = 500000;
    std::thread producer ([&]
    {
        for (uint32_t i = 0; i < kCount;)
            if (stress.Push (i))
                ++i;
    });

    uint32_t expected = 0;
    bool ordered = true;
    while (expected < kCount)
    {
        uint32_t got;
        if (stress.Pop (got))
        {
            ordered = ordered && got == expected;
            ++expected;
        }
    }
    producer.join();
    CHECK (ordered, "items arrived out of order");
}

void TestEnvelopeFollower()
{
    std::printf ("EnvelopeFollower\n");

    EnvelopeFollower env;
    env.Init (kRate);
    env.SetAttackMs (10.0f);
    env.SetReleaseMs (300.0f);

    float v = 0.0f;
    for (int i = 0; i < static_cast<int> (0.010f * kRate); ++i)
        v = env.Process (1.0f);
    CHECK (std::fabs (v - 0.632f) < 0.01f, "attack: after one time constant expected ~0.632, got %.4f", v);

    for (int i = 0; i < static_cast<int> (0.5f * kRate); ++i)
        env.Process (1.0f);
    for (int i = 0; i < static_cast<int> (0.300f * kRate); ++i)
        v = env.Process (0.0f);
    CHECK (std::fabs (v - 0.368f) < 0.01f, "release: after one time constant expected ~0.368, got %.4f", v);

    v = env.Process (-0.9f);
    CHECK (v > 0.0f, "negative input must rectify");
}

void TestOnsets()
{
    std::printf ("OnsetDetector\n");

    // 8 plucks, 500 ms apart, with realistic note-to-note dynamics (within ~12 dB),
    // over a -70 dB noise floor.
    const float amps[] = { 0.10f, 0.30f, 0.20f, 0.60f, 0.25f, 0.40f, 0.15f, 0.50f };
    std::vector<float> sig (static_cast<size_t> (4.5f * kRate), 0.0f);
    Rng rng (7);
    for (auto& x : sig)
        x = rng.NextBipolar() * DbToGain (-70.0f);
    for (int k = 0; k < 8; ++k)
        AddPluck (sig, static_cast<size_t> ((0.2f + 0.5f * static_cast<float> (k)) * kRate), amps[k], 196.0f, 0.5f);

    std::vector<float> strengths;
    const int n = CountOnsets (sig, -45.0f, &strengths);
    CHECK (n == 8, "expected 8 onsets, got %d", n);

    if (n == 8)
    {
        bool ordered = true;
        for (int a = 0; a < 8; ++a)
            for (int b = 0; b < 8; ++b)
                if (amps[a] > amps[b] * 1.5f && strengths[static_cast<size_t> (a)] <= strengths[static_cast<size_t> (b)])
                    ordered = false;
        CHECK (ordered, "louder plucks must report a larger strength");
    }

    // Fast 16th notes (125 ms) at a steady level: every note should register.
    std::vector<float> fast (static_cast<size_t> (2.2f * kRate), 0.0f);
    for (int k = 0; k < 16; ++k)
        AddPluck (fast, static_cast<size_t> ((0.1f + 0.125f * static_cast<float> (k)) * kRate), 0.4f, 247.0f, 0.125f);
    const int nf = CountOnsets (fast, -45.0f);
    CHECK (nf == 16, "expected 16 onsets for 16th notes, got %d", nf);

    // One long low-E note with a +/-1.5 dB, 6 Hz tremolo: exactly one onset, no ripple triggers.
    std::vector<float> lowE (static_cast<size_t> (3.0f * kRate), 0.0f);
    AddPluck (lowE, static_cast<size_t> (0.1f * kRate), 0.5f, 82.4f, 2.8f);
    for (size_t i = 0; i < lowE.size(); ++i)
        lowE[i] *= DbToGain (1.5f * std::sin (2.0f * kPi * 6.0f * static_cast<float> (i) / kRate));
    const int nl = CountOnsets (lowE, -45.0f);
    CHECK (nl == 1, "sustained low E with tremolo gave %d onsets", nl);

    // Noise well under the gate: nothing.
    std::vector<float> noise (static_cast<size_t> (2.0f * kRate));
    for (auto& x : noise)
        x = rng.NextBipolar() * DbToGain (-60.0f);
    const int nn = CountOnsets (noise, -45.0f);
    CHECK (nn == 0, "noise below threshold triggered %d onsets", nn);
}

void TestConditioner()
{
    std::printf ("SampleConditioner\n");
    const float src = 44100.0f;

    // One-shot: 0.2 s silence, 0.5 s quiet 1 kHz tone, 0.3 s silence. Resampled to 48 k.
    std::vector<float> shot (static_cast<size_t> (1.0f * src), 0.0f);
    for (size_t i = 0; i < static_cast<size_t> (0.5f * src); ++i)
        shot[static_cast<size_t> (0.2f * src) + i] = 0.1f * std::sin (2.0f * kPi * 1000.0f * static_cast<float> (i) / src);

    const float* ch[] = { shot.data() };
    ConditionSettings cs;
    cs.pool = PoolId::OneShots;
    cs.targetSampleRate = 48000.0f;
    auto s = ConditionSound (ch, 1, static_cast<int64_t> (shot.size()), src, cs);
    CHECK (s != nullptr, "one-shot rejected");
    if (s != nullptr)
    {
        const float seconds = static_cast<float> (s->numFrames) / s->sampleRate;
        CHECK (seconds > 0.49f && seconds < 0.52f, "trimmed length should be ~0.5 s, got %.3f", seconds);

        float peak = 0.0f;
        int crossings = 0;
        for (uint32_t i = 0; i < s->numFrames; ++i)
        {
            peak = std::max (peak, std::fabs (s->data[i]));
            if (i > 0 && (s->data[i - 1] < 0.0f) != (s->data[i] < 0.0f))
                ++crossings;
        }
        CHECK (std::fabs (GainToDb (peak) + 1.0f) < 0.2f, "peak should be -1 dBFS, got %.2f dB", GainToDb (peak));
        const float freq = static_cast<float> (crossings) * 0.5f / seconds;
        CHECK (std::fabs (freq - 1000.0f) < 15.0f, "resampling changed pitch: %.1f Hz", freq);
        CHECK (s->data[0] == 0.0f, "one-shot must start from a fade-in");
    }

    // Silence is rejected.
    std::vector<float> silent (4410, 0.0f);
    const float* sch[] = { silent.data() };
    const char* err = nullptr;
    CHECK (ConditionSound (sch, 1, 4410, src, cs, &err) == nullptr && err != nullptr, "silence must be rejected");

    // Bed: 3 s stereo sine with a non-integer number of cycles -> seamless loop.
    std::vector<float> l (static_cast<size_t> (3.0f * src)), r (l.size());
    for (size_t i = 0; i < l.size(); ++i)
    {
        const float t = static_cast<float> (i) / src;
        l[i] = 0.05f * std::sin (2.0f * kPi * 221.3f * t);
        r[i] = 0.05f * std::sin (2.0f * kPi * 331.7f * t);
    }
    const float* bch[] = { l.data(), r.data() };
    cs.pool = PoolId::Beds;
    cs.maxSeconds = 60.0f;
    auto bed = ConditionSound (bch, 2, static_cast<int64_t> (l.size()), src, cs);
    CHECK (bed != nullptr && bed->numChannels == 2, "bed rejected");
    if (bed != nullptr)
    {
        for (uint32_t c = 0; c < 2; ++c)
        {
            const float* x = bed->Channel (c);
            float maxStep = 0.0f;
            for (uint32_t i = 1; i < bed->numFrames; ++i)
                maxStep = std::max (maxStep, std::fabs (x[i] - x[i - 1]));
            const float wrapStep = std::fabs (x[0] - x[bed->numFrames - 1]);
            CHECK (wrapStep <= maxStep * 1.5f, "loop seam on channel %u: %.4f vs max step %.4f", c, wrapStep, maxStep);
        }
    }
}


//==============================================================================
float RmsOf (const std::vector<float>& x, size_t from, size_t to)
{
    double acc = 0.0;
    for (size_t i = from; i < to && i < x.size(); ++i)
        acc += static_cast<double> (x[i]) * x[i];
    return static_cast<float> (std::sqrt (acc / static_cast<double> (std::max<size_t> (1, to - from))));
}

/** Dominant frequency from zero crossings over [from, to). */
float ZeroCrossingHz (const std::vector<float>& x, size_t from, size_t to)
{
    int crossings = 0;
    for (size_t i = from + 1; i < to; ++i)
        if ((x[i - 1] < 0.0f) != (x[i] < 0.0f))
            ++crossings;
    return static_cast<float> (crossings) * 0.5f * kRate / static_cast<float> (to - from);
}

void TestSpectralBloom()
{
    std::printf ("SpectralBloom\n");

    SpectralBloom bloom;
    bloom.Init (kRate);
    bloom.SetSwellTimes (0.2f, 0.5f);
    bloom.SetGate (-32.0f, 0.0f);
    bloom.SetDiffusion (0.05f);
    bloom.SetTarget (1.0f);

    // 3 s of a 440 Hz tone is learned, then the input stops but the target stays: the
    // pad must hold the note (freeze) at the same pitch.
    const auto total = static_cast<size_t> (7.0f * kRate);
    std::vector<float> in (total, 0.0f), l (total, 0.0f), r (total, 0.0f);
    for (size_t i = 0; i < static_cast<size_t> (3.0f * kRate); ++i)
        in[i] = 0.3f * std::sin (2.0f * kPi * 440.0f * static_cast<float> (i) / kRate);

    gTrappedHeapOps = 0;
    for (size_t pos = 0; pos < total; pos += 256)
    {
        const int n = static_cast<int> (std::min<size_t> (256, total - pos));
        const float learn = pos < static_cast<size_t> (3.0f * kRate) ? 1.0f : 0.0f;
        tlTrap = true;
        bloom.Process (in.data() + pos, learn, l.data() + pos, r.data() + pos, n);
        tlTrap = false;
    }
    CHECK (gTrappedHeapOps.load() == 0, "bloom touched the heap %d times", gTrappedHeapOps.load());
    CHECK (bloom.HasSpectrum(), "nothing learned");

    const auto a = static_cast<size_t> (4.0f * kRate), b = static_cast<size_t> (6.0f * kRate);
    const float heldHz = ZeroCrossingHz (l, a, b);
    CHECK (std::fabs (heldHz - 440.0f) < 6.0f, "frozen pad should ring at 440 Hz, got %.1f Hz", heldHz);
    float partials[4] = {};
    const int found = bloom.TopPartials (partials, 4, 150.0f, 1500.0f);
    CHECK (found >= 1 && std::fabs (partials[0] - 440.0f) < 3.0f, "strongest partial should be 440 Hz (%d found, first %.1f)", found, partials[0]);
    const float heldDb = GainToDb (RmsOf (l, a, b));
    CHECK (heldDb > -32.0f && heldDb < -16.0f, "pad level at target 1 should be about -24 dBFS, got %.1f", heldDb);

    double cross = 0.0, ll = 0.0, rr = 0.0;
    for (size_t i = a; i < b; ++i)
    {
        cross += static_cast<double> (l[i]) * r[i];
        ll += static_cast<double> (l[i]) * l[i];
        rr += static_cast<double> (r[i]) * r[i];
    }
    const double correlation = cross / std::sqrt (ll * rr);
    CHECK (correlation < 0.9, "L and R should be decorrelated (wide), correlation %.2f", correlation);

    // Target 0: swells out and then outputs exact zeros.
    bloom.SetTarget (0.0f);
    std::vector<float> zeros (static_cast<size_t> (12.0f * kRate), 0.0f), l2 (zeros.size(), 0.0f), r2 (zeros.size(), 0.0f);
    for (size_t pos = 0; pos < zeros.size(); pos += 256)
    {
        const int n = static_cast<int> (std::min<size_t> (256, zeros.size() - pos));
        bloom.Process (zeros.data() + pos, 0.0f, l2.data() + pos, r2.data() + pos, n);
    }
    bool silent = true;
    for (size_t i = l2.size() - 4800; i < l2.size(); ++i)
        silent = silent && l2[i] == 0.0f && r2[i] == 0.0f;
    CHECK (silent && bloom.Level() == 0.0f, "bloom should settle to exact silence, level %g", bloom.Level());
}

void TestKeyResonator()
{
    std::printf ("KeyResonator\n");

    KeyResonator res;
    res.Init (kRate);
    res.SetDecaySec (1.0f);
    const float notes[] = { 440.0f };
    res.SetFrequencies (notes, 1);

    // A 20 ms noise click must come out ringing at 440 Hz, then decay to exact zero.
    const auto total = static_cast<size_t> (8.0f * kRate);
    std::vector<float> in (total, 0.0f), l (total, 0.0f), r (total, 0.0f);
    Rng rng (3);
    for (size_t i = 0; i < 960; ++i)
        in[i] = 0.5f * rng.NextBipolar();

    gTrappedHeapOps = 0;
    for (size_t pos = 0; pos < total; pos += 256)
    {
        const int n = static_cast<int> (std::min<size_t> (256, total - pos));
        tlTrap = true;
        res.Process (in.data() + pos, in.data() + pos, l.data() + pos, r.data() + pos, n);
        tlTrap = false;
    }
    CHECK (gTrappedHeapOps.load() == 0, "resonator touched the heap %d times", gTrappedHeapOps.load());

    const float ringHz = ZeroCrossingHz (l, static_cast<size_t> (0.2f * kRate), static_cast<size_t> (0.7f * kRate));
    CHECK (std::fabs (ringHz - 440.0f) < 2.0f, "click should ring at 440 Hz, got %.1f", ringHz);
    const float early = RmsOf (l, static_cast<size_t> (0.1f * kRate), static_cast<size_t> (0.3f * kRate));
    const float later = RmsOf (l, static_cast<size_t> (1.1f * kRate), static_cast<size_t> (1.3f * kRate));
    const float dropDb = GainToDb (early) - GainToDb (later);
    CHECK (dropDb > 6.0f && dropDb < 11.0f, "1 s ring decay should drop ~8.7 dB per second, got %.1f", dropDb);
    const float tailDb = GainToDb (RmsOf (l, total - 24000, total)) - GainToDb (early);
    CHECK (tailDb < -60.0f, "ring should die away, still %.1f dB after 8 s", tailDb);

    // A tone landing exactly on a band must not blow up: the ring is limited by the input level.
    {
        KeyResonator tonal;
        tonal.Init (kRate);
        tonal.SetDecaySec (1.4f);
        tonal.SetFrequencies (notes, 1);
        const auto len = static_cast<size_t> (2.0f * kRate);
        std::vector<float> tone (len), tl (len), tr (len);
        for (size_t i = 0; i < len; ++i)
            tone[i] = 0.3f * std::sin (2.0f * kPi * 440.0f * static_cast<float> (i) / kRate);
        for (size_t pos = 0; pos < len; pos += 256)
        {
            const int n = static_cast<int> (std::min<size_t> (256, len - pos));
            tonal.Process (tone.data() + pos, tone.data() + pos, tl.data() + pos, tr.data() + pos, n);
        }
        float peak = 0.0f;
        for (float v : tl)
            peak = std::max (peak, std::fabs (v));
        CHECK (peak <= 0.3f, "on-band tone must stay under the input level, peak %.3f", peak);
    }

    // Retuning a silent band jumps; changing count fades bands in/out without clicks.
    const float chord[] = { 261.6f, 329.6f, 392.0f };
    res.SetFrequencies (chord, 3);
    CHECK (res.ActiveBands() == 3 && std::fabs (res.BandFrequency (2) - 392.0f) < 0.01f, "silent bands jump to new notes");
}

void TestGrainCloud()
{
    std::printf ("GrainCloud\n");

    GrainCloud cloud;
    cloud.Init (kRate, 2.0f);
    cloud.SetDensity (8.0f);
    cloud.SetGain (1.0f);

    const auto total = static_cast<size_t> (12.0f * kRate);
    std::vector<float> in (total, 0.0f), l (total, 0.0f), r (total, 0.0f);
    for (size_t i = 0; i < static_cast<size_t> (8.0f * kRate); ++i)
        in[i] = 0.3f * std::sin (2.0f * kPi * 330.0f * static_cast<float> (i) / kRate);

    gTrappedHeapOps = 0;
    for (size_t pos = 0; pos < total; pos += 256)
    {
        if (pos >= static_cast<size_t> (8.0f * kRate))
            cloud.SetDensity (0.0f);
        const int n = static_cast<int> (std::min<size_t> (256, total - pos));
        tlTrap = true;
        cloud.Process (in.data() + pos, l.data() + pos, r.data() + pos, n);
        tlTrap = false;
    }
    CHECK (gTrappedHeapOps.load() == 0, "grains touched the heap %d times", gTrappedHeapOps.load());

    // ~8/s for the 5.5 s with enough history (needs 2 s + a grain of lookback).
    const auto started = cloud.GrainsStarted();
    CHECK (started > 25 && started < 70, "expected ~45 grains, got %u", started);
    const float level = RmsOf (l, static_cast<size_t> (3.0f * kRate), static_cast<size_t> (8.0f * kRate));
    CHECK (level > 0.01f, "cloud should be audible, rms %.4f", level);
    CHECK (RmsOf (l, 0, static_cast<size_t> (2.0f * kRate)) == 0.0f, "no grains before there is enough history");
    CHECK (cloud.ActiveGrains() == 0 && l.back() == 0.0f && r.back() == 0.0f, "cloud should end in exact silence");

    // A grain scheduled while the density was tiny (a quiet moment) must not block
    // the cloud once the density comes back up.
    {
        GrainCloud quiet;
        quiet.Init (kRate, 1.0f);
        quiet.SetGain (1.0f);
        quiet.SetDensity (0.02f);
        std::vector<float> tone (static_cast<size_t> (3.0f * kRate)), ql (tone.size(), 0.0f), qr (tone.size(), 0.0f);
        for (size_t i = 0; i < tone.size(); ++i)
            tone[i] = 0.3f * std::sin (2.0f * kPi * 330.0f * static_cast<float> (i) / kRate);
        quiet.Process (tone.data(), ql.data(), qr.data(), static_cast<int> (2.0f * kRate)); // fills the history
        const auto before = quiet.GrainsStarted();
        quiet.SetDensity (10.0f);
        quiet.Process (tone.data(), ql.data(), qr.data(), static_cast<int> (1.0f * kRate));
        CHECK (quiet.GrainsStarted() - before >= 5, "grains should resume within a second of the density rising (%u)",
               quiet.GrainsStarted() - before);
    }

    double cross = 0.0, ll = 0.0, rr = 0.0;
    for (size_t i = static_cast<size_t> (3.0f * kRate); i < static_cast<size_t> (8.0f * kRate); ++i)
    {
        cross += static_cast<double> (l[i]) * r[i];
        ll += static_cast<double> (l[i]) * l[i];
        rr += static_cast<double> (r[i]) * r[i];
    }
    CHECK (cross / std::sqrt (ll * rr) < 0.95, "grains should be spread in stereo");

    // In key: a 330 Hz tone may come back at 165/330/660 Hz, never a fifth up (495 Hz).
    auto toneLevel = [&] (float hz)
    {
        const size_t from = static_cast<size_t> (3.0f * kRate), to = static_cast<size_t> (8.0f * kRate);
        const float w = 2.0f * kPi * hz / kRate;
        double re = 0.0, im = 0.0;
        for (size_t i = from; i < to; ++i)
        {
            const double x = static_cast<double> (l[i]) + static_cast<double> (r[i]);
            re += x * std::cos (w * static_cast<float> (i - from));
            im += x * std::sin (w * static_cast<float> (i - from));
        }
        return std::sqrt (re * re + im * im) / static_cast<double> (to - from);
    };
    const double octave = toneLevel (660.0f), fifth = toneLevel (495.0f);
    CHECK (fifth < octave * 0.03, "grains must stay in key: fifth-up level %.2e vs octave %.2e", fifth, octave);
}

void TestTapeWear()
{
    std::printf ("TapeWear\n");

    const auto total = static_cast<size_t> (6.0f * kRate);
    std::vector<float> ref (total);
    for (size_t i = 0; i < total; ++i)
        ref[i] = 0.2f * std::sin (2.0f * kPi * 440.0f * static_cast<float> (i) / kRate);

    for (float amount : { 0.0f, 1.0f })
    {
        TapeWear wear;
        wear.Init (kRate);
        wear.SetAmount (amount);
        wear.Reset();

        std::vector<float> l (ref), r (ref);
        gTrappedHeapOps = 0;
        for (size_t pos = 0; pos < total; pos += 256)
        {
            const int n = static_cast<int> (std::min<size_t> (256, total - pos));
            tlTrap = true;
            wear.Process (l.data() + pos, r.data() + pos, n);
            tlTrap = false;
        }
        CHECK (gTrappedHeapOps.load() == 0, "wear touched the heap %d times", gTrappedHeapOps.load());

        const uint32_t d = wear.BaseDelaySamples();
        float maxErr = 0.0f;
        bool finite = true;
        for (size_t i = d; i < total; ++i)
        {
            maxErr = std::max (maxErr, std::fabs (l[i] - ref[i - d]));
            finite = finite && std::isfinite (l[i]) && std::isfinite (r[i]);
        }

        if (amount == 0.0f)
        {
            CHECK (maxErr == 0.0f, "Wear 0 must be an exact delay, max error %g", maxErr);
        }
        else
        {
            CHECK (finite, "wear produced NaN/inf");
            CHECK (maxErr > 0.01f, "Wear 1 should change the signal");
            const float levelDb = GainToDb (RmsOf (l, d, total)) - GainToDb (RmsOf (ref, 0, total));
            CHECK (std::fabs (levelDb) < 2.0f, "Wear should keep the level, changed by %.1f dB", levelDb);
            float maxStereoDiff = 0.0f;
            for (size_t i = 0; i < total; ++i)
                maxStereoDiff = std::max (maxStereoDiff, std::fabs (l[i] - r[i]));
            CHECK (maxStereoDiff == 0.0f, "L and R share one transport (identical input -> identical output)");
        }
    }
}

void TestReverseSwell()
{
    std::printf ("ReverseSwell\n");

    ReverseSwell swell;
    swell.Init (kRate, 2.0f);
    swell.SetLengthSec (1.0f);

    // A pluck at t = 0.5 s, triggered at its onset.
    const auto total = static_cast<size_t> (4.0f * kRate);
    std::vector<float> in (total, 0.0f), l (total, 0.0f), r (total, 0.0f);
    const auto onset = static_cast<size_t> (0.5f * kRate);
    AddPluck (in, onset, 0.5f, 330.0f, 2.0f);

    gTrappedHeapOps = 0;
    for (size_t pos = 0; pos < total; pos += 128)
    {
        const int n = static_cast<int> (std::min<size_t> (128, total - pos));
        tlTrap = true;
        if (pos <= onset && onset < pos + 128)
            CHECK (swell.Trigger (1.0f, 0.0f, static_cast<uint32_t> (onset - pos)), "trigger refused");
        swell.Process (in.data() + pos, l.data() + pos, r.data() + pos, n);
        tlTrap = false;
    }
    CHECK (gTrappedHeapOps.load() == 0, "swell touched the heap %d times", gTrappedHeapOps.load());

    // Silent while the segment is captured (1 s after the onset + 30 ms attack skip).
    const auto playStart = onset + static_cast<size_t> (1.03f * kRate);
    CHECK (RmsOf (l, 0, playStart - 64) == 0.0f, "swell must stay silent while capturing");

    // Then it rises: the reversed decay is quiet first, loud near the end.
    const size_t third = static_cast<size_t> (kRate / 3.0f);
    const float early = RmsOf (l, playStart, playStart + third);
    const float late = RmsOf (l, playStart + third, playStart + 2 * third + third / 2);
    CHECK (late > early * 2.0f, "swell should rise (early %.4f, late %.4f)", early, late);
    CHECK (swell.ActiveVoices() == 0, "voice should be done");
    CHECK (std::fabs (l.back()) < 1.0e-6f, "swell should end silent");
}

void TestSpaceReverb()
{
    std::printf ("SpaceReverb\n");

    SpaceReverb reverb;
    reverb.Init (kRate);
    reverb.SetDecaySec (3.0f);

    const auto total = static_cast<size_t> (8.0f * kRate);
    std::vector<float> inL (total, 0.0f), inR (total, 0.0f), l (total, 0.0f), r (total, 0.0f);
    for (size_t i = 0; i < 2400; ++i) // 50 ms tone burst
    {
        inL[i] = 0.5f * std::sin (static_cast<float> (i) * 0.06f) * std::sin (static_cast<float> (i) * 0.0013f); // ~460 Hz burst
        inR[i] = inL[i];
    }

    gTrappedHeapOps = 0;
    for (size_t pos = 0; pos < total; pos += 256)
    {
        const int n = static_cast<int> (std::min<size_t> (256, total - pos));
        tlTrap = true;
        reverb.Process (inL.data() + pos, inR.data() + pos, l.data() + pos, r.data() + pos, n);
        tlTrap = false;
    }
    CHECK (gTrappedHeapOps.load() == 0, "reverb touched the heap %d times", gTrappedHeapOps.load());

    bool finite = true;
    for (size_t i = 0; i < total; ++i)
        finite = finite && std::isfinite (l[i]) && std::isfinite (r[i]);
    CHECK (finite, "reverb produced NaN/inf");

    const float early = RmsOf (l, static_cast<size_t> (0.1f * kRate), static_cast<size_t> (0.6f * kRate));
    const float later = RmsOf (l, static_cast<size_t> (3.1f * kRate), static_cast<size_t> (3.6f * kRate));
    const float dropDb = GainToDb (early) - GainToDb (later);
    CHECK (early > 1.0e-4f, "reverb should respond");
    CHECK (dropDb > 45.0f && dropDb < 90.0f, "3 s after the burst the tail should be ~60 dB down, got %.1f dB", dropDb);
    CHECK (RmsOf (l, 0, static_cast<size_t> (0.04f * kRate)) == 0.0f, "pre-delay: nothing in the first 40 ms");
}

void TestOneShotPalette()
{
    std::printf ("OneShotPool palette\n");

    OneShotPool pool;
    pool.Pool().SetCapacity (20);
    pool.Init (kRate);
    pool.SetPaletteSize (3);

    std::vector<std::unique_ptr<Sample>> samples;
    for (uint32_t i = 0; i < 20; ++i)
    {
        samples.emplace_back (MakePing (i + 1, PoolId::OneShots, 300.0f + 20.0f * static_cast<float> (i), 0.5f));
        pool.Pool().Insert (samples.back().get());
    }

    Rng rng (11);
    std::set<const Sample*> used;
    for (int k = 0; k < 40; ++k)
    {
        pool.Trigger (0.5f, rng);
        for (auto& s : samples)
            if (s->playRefs > 0)
                used.insert (s.get());
        pool.StopAll();
    }
    CHECK (used.size() == 3, "palette of 3 should use exactly 3 samples, used %zu", used.size());

    std::set<const Sample*> afterRotation;
    for (int rotation = 0; rotation < 6; ++rotation)
        pool.RotatePalette (rng);
    for (int k = 0; k < 40; ++k)
    {
        pool.Trigger (0.5f, rng);
        for (auto& s : samples)
            if (s->playRefs > 0)
                afterRotation.insert (s.get());
        pool.StopAll();
    }
    bool changed = false;
    for (const Sample* s : afterRotation)
        changed = changed || used.count (s) == 0;
    CHECK (afterRotation.size() <= 3 && changed, "rotation should bring in new samples (%zu used)", afterRotation.size());
}

/** Generated sounds are used a few times, then make way: fresh first, spent replaced first. */
void TestFreshness()
{
    std::printf ("Fresh / stock / spent sounds\n");
    std::vector<std::unique_ptr<Sample>> samples;
    auto make = [&] (uint16_t budget)
    {
        samples.emplace_back (MakePing (static_cast<uint32_t> (samples.size() + 1), PoolId::OneShots, 400.0f, 0.2f));
        samples.back()->playBudget = budget;
        return samples.back().get();
    };

    // Replacement order: spent, then stock (most played first), never a fresh one while others exist.
    SamplePool pool;
    pool.SetCapacity (4);
    Sample* stockA = make (0);
    Sample* stockB = make (0);
    Sample* fresh = make (3);
    Sample* spent = make (2);
    for (Sample* x : { stockA, stockB, fresh, spent })
        pool.Insert (x);
    spent->plays = 2;
    stockB->plays = 5;
    int f = 0, st = 0, sp = 0;
    pool.CountFreshness (f, st, sp);
    CHECK (f == 1 && st == 2 && sp == 1, "counts fresh %d stock %d spent %d", f, st, sp);
    CHECK (pool.Insert (make (3)) == spent, "a new sound replaces the spent one first");
    CHECK (pool.Insert (make (3)) == stockB, "then the most played stock sound");
    CHECK (pool.Insert (make (3)) == stockA, "then the other stock sound");
    Sample* displaced = pool.Insert (make (3));
    CHECK (displaced != nullptr && ! displaced->IsStock(), "with only fresh sounds left, one of them makes way");

    // The palette plays fresh sounds first, each up to its budget, then moves on.
    OneShotPool shots;
    shots.Pool().SetCapacity (8);
    shots.Init (kRate);
    shots.SetPaletteSize (4);
    std::vector<Sample*> freshOnes, stockOnes;
    for (int i = 0; i < 4; ++i)
    {
        freshOnes.push_back (make (2));
        stockOnes.push_back (make (0));
    }
    for (int i = 0; i < 4; ++i)
    {
        shots.Pool().Insert (stockOnes[static_cast<size_t> (i)]);
        shots.Pool().Insert (freshOnes[static_cast<size_t> (i)]);
    }
    Rng rng (5);
    for (int k = 0; k < 8; ++k)
    {
        shots.Trigger (0.5f, rng);
        shots.StopAll();
    }
    bool freshUsedUp = true, stockUntouched = true;
    for (Sample* x : freshOnes)
        freshUsedUp = freshUsedUp && x->plays == 2;
    for (Sample* x : stockOnes)
        stockUntouched = stockUntouched && x->plays == 0;
    CHECK (freshUsedUp && stockUntouched, "8 hits: each fresh sound played exactly twice, no stock yet");
    for (int k = 0; k < 8; ++k)
    {
        shots.Trigger (0.5f, rng);
        shots.StopAll();
    }
    bool spentRested = true;
    for (Sample* x : freshOnes)
        spentRested = spentRested && x->plays == 2;
    CHECK (spentRested, "spent sounds rest while stock sounds are available");

    // A newly arrived fresh sound is played next.
    Sample* arrival = make (2);
    shots.Pool().Insert (arrival);
    shots.RotatePalette (rng);
    for (int k = 0; k < 8; ++k)
    {
        shots.Trigger (0.5f, rng);
        shots.StopAll();
    }
    CHECK (arrival->plays == 2, "a fresh arrival joins the palette and is used (%u plays)", arrival->plays);
}

//==============================================================================
struct Ledger
{
    std::set<Sample*> alive;
    static void Release (Sample* s, void* ctx)
    {
        auto* self = static_cast<Ledger*> (ctx);
        self->alive.erase (s);
        delete s;
    }
};

void RunBlocks (OvergrowEngine& engine, const std::vector<float>& in, std::vector<float>& outL, std::vector<float>& outR,
                Ledger& ledger, int blockSize = 200)
{
    outL.assign (in.size(), 0.0f);
    outR.assign (in.size(), 0.0f);

    for (size_t pos = 0; pos < in.size(); pos += static_cast<size_t> (blockSize))
    {
        const int n = static_cast<int> (std::min (in.size() - pos, static_cast<size_t> (blockSize)));
        tlTrap = true;
        engine.Process (in.data() + pos, outL.data() + pos, outR.data() + pos, n);
        tlTrap = false;

        // Play the loader's role: free whatever the engine retired.
        Sample* s = nullptr;
        while (engine.Retired().Pop (s))
            Ledger::Release (s, &ledger);
    }
}

float Rms (const std::vector<float>& x, size_t from, size_t to)
{
    double acc = 0.0;
    for (size_t i = from; i < to; ++i)
        acc += static_cast<double> (x[i]) * x[i];
    return static_cast<float> (std::sqrt (acc / static_cast<double> (std::max<size_t> (1, to - from))));
}

void TestEngine()
{
    std::printf ("OvergrowEngine\n");

    Ledger ledger;
    auto engine = std::make_unique<OvergrowEngine>();
    engine->SetPoolCapacities (8, 3, 4);
    engine->Init (kRate);

    // 12 one-shots into a pool of 8 (4 get displaced) and 4 beds into a pool of 3 (two layers play).
    uint32_t id = 1;
    for (int i = 0; i < 12; ++i)
    {
        Sample* s = MakePing (id++, PoolId::OneShots, 400.0f + 50.0f * static_cast<float> (i), 0.4f);
        ledger.alive.insert (s);
        CHECK (engine->Commands().Push ({ EngineCommand::Type::AddSample, PoolId::OneShots, s }), "queue full");
    }
    for (int i = 0; i < 4; ++i)
    {
        Sample* s = MakePing (id++, PoolId::Beds, 110.0f * static_cast<float> (i + 1), 6.0f);
        ledger.alive.insert (s);
        CHECK (engine->Commands().Push ({ EngineCommand::Type::AddSample, PoolId::Beds, s }), "queue full");
    }

    EngineParams p;
    p.macro = 1.0f;
    p.bedIntervalSec = 4.0f;
    p.crossfadeSec = 1.0f;
    engine->SetParams (p);

    // 20 s of playing: plucks every 400 ms.
    std::vector<float> in (static_cast<size_t> (20.0f * kRate), 0.0f);
    for (int k = 0; k < 48; ++k)
        AddPluck (in, static_cast<size_t> ((0.1f + 0.4f * static_cast<float> (k)) * kRate), 0.3f + 0.05f * static_cast<float> (k % 6), 220.0f, 0.4f);

    std::vector<float> outL, outR;
    gTrappedHeapOps = 0;
    RunBlocks (*engine, in, outL, outR, ledger);

    const auto& t = engine->Telemetry();
    CHECK (t.poolSize[0].load() == 8 && t.poolSize[1].load() == 3, "pools: %d one-shots, %d beds", t.poolSize[0].load(), t.poolSize[1].load());
    CHECK (t.currentBedId.load() != 0 && t.secondBedId.load() != 0 && t.currentBedId.load() != t.secondBedId.load(),
           "two bed layers play two different loops (%u, %u)", t.currentBedId.load(), t.secondBedId.load());
    CHECK (t.onsets.load() == 48, "expected 48 onsets, got %u", t.onsets.load());
    CHECK (t.triggers.load() >= t.onsets.load() * 2 / 5 && t.triggers.load() <= t.onsets.load(),
           "Overgrow=1 should fire on most (accent-weighted) onsets (%u of %u)", t.triggers.load(), t.onsets.load());
    CHECK (t.swells.load() >= 3 && t.swells.load() <= 9, "expected a few spaced reverse swells, got %u", t.swells.load());
    CHECK (t.grains.load() > 20, "grains should scatter while playing, got %u", t.grains.load());
    CHECK (t.tuneCount.load() >= 1 && std::fabs (t.tuneHz[0].load() / 220.0f - std::round (t.tuneHz[0].load() / 220.0f)) < 0.03f,
           "resonators should follow the 220 Hz plucks (%d notes, first %.1f Hz)", t.tuneCount.load(), t.tuneHz[0].load());
    CHECK (t.bloomLevel.load() > 0.2f, "bloom should be open while playing, level %.3f", t.bloomLevel.load());
    CHECK (t.bedChanges.load() >= 4, "bed should have changed several times, got %u", t.bedChanges.load());
    CHECK (Rms (outL, 0, outL.size()) > 0.01f, "textures should be audible");
    CHECK (ledger.alive.size() == 11, "4 displaced one-shots + 1 displaced bed should be freed, %zu alive", ledger.alive.size());

    // Bed and bloom follow the envelope: stop playing and they ring on for a while,
    // then fade to (near) silence.
    std::vector<float> silence (static_cast<size_t> (30.0f * kRate), 0.0f);
    RunBlocks (*engine, silence, outL, outR, ledger);
    CHECK (Rms (outL, static_cast<size_t> (1.0f * kRate), static_cast<size_t> (2.0f * kRate)) > 0.002f,
           "the pad should still ring a second after the guitar stops");
    CHECK (engine->Telemetry().bedGain.load() < 0.002f, "bed should settle when the guitar stops, gain %.4f", engine->Telemetry().bedGain.load());
    CHECK (engine->Telemetry().bloomLevel.load() < 0.001f, "bloom should settle when the guitar stops, level %.4f", engine->Telemetry().bloomLevel.load());
    CHECK (Rms (outL, outL.size() - 4800, outL.size()) < 0.001f, "wet layer should be silent after the guitar stops");

    // Overgrow = 0: no triggers and a texture layer of exact zeros.
    const uint32_t triggersBefore = engine->Telemetry().triggers.load();
    p.macro = 0.0f;
    engine->SetParams (p);
    RunBlocks (*engine, in, outL, outR, ledger);
    CHECK (engine->Telemetry().triggers.load() == triggersBefore, "Overgrow=0 must not trigger");
    bool allZero = true; // after the 30 ms knob smoothing has settled
    for (size_t i = static_cast<size_t> (0.5f * kRate); i < outL.size(); ++i)
        allZero = allZero && outL[i] == 0.0f && outR[i] == 0.0f;
    CHECK (allZero, "Overgrow=0 must produce an exactly silent wet layer");

    // ClearPool retires everything once it stops playing.
    engine->Commands().Push ({ EngineCommand::Type::ClearPool, PoolId::OneShots, nullptr });
    engine->Commands().Push ({ EngineCommand::Type::ClearPool, PoolId::Beds, nullptr });
    RunBlocks (*engine, silence, outL, outR, ledger);
    CHECK (ledger.alive.empty(), "%zu samples not retired after ClearPool", ledger.alive.size());

    CHECK (gTrappedHeapOps.load() == 0, "engine touched the heap %d times inside Process()", gTrappedHeapOps.load());

    // Rate change retires pooled samples; ReleaseAll hands back the rest.
    Sample* late = MakePing (id++, PoolId::OneShots, 500.0f, 0.3f);
    ledger.alive.insert (late);
    engine->Commands().Push ({ EngineCommand::Type::AddSample, PoolId::OneShots, late });
    RunBlocks (*engine, silence, outL, outR, ledger);
    engine->Init (44100.0f);
    Sample* stale = MakePing (id++, PoolId::OneShots, 500.0f, 0.3f); // conditioned for 48 k
    ledger.alive.insert (stale);
    engine->Commands().Push ({ EngineCommand::Type::AddSample, PoolId::OneShots, stale });
    std::vector<float> shortSilence (4410, 0.0f);
    RunBlocks (*engine, shortSilence, outL, outR, ledger);
    CHECK (engine->Telemetry().poolSize[0].load() == 0, "stale-rate sample must not enter the pool");

    engine->ReleaseAll (&Ledger::Release, &ledger);
    CHECK (ledger.alive.empty(), "leaked %zu samples", ledger.alive.size());
}

/** A sine and a guitar-like pluck are tracked to within a few cents; noise is not trusted. */
void TestPitchTracker()
{
    std::printf ("PitchTracker\n");
    PitchTracker tracker;
    tracker.Init (kRate);

    auto estimate = [&] (const std::vector<float>& x)
    {
        tracker.Reset();
        tracker.Push (x.data(), static_cast<int> (x.size()));
        float hz = 0.0f, clarity = 0.0f;
        const bool ok = tracker.Estimate (hz, clarity);
        return std::make_tuple (ok, hz, clarity);
    };

    std::vector<float> sine (static_cast<size_t> (0.2f * kRate));
    for (size_t i = 0; i < sine.size(); ++i)
        sine[i] = 0.4f * std::sin (2.0f * kPi * 220.0f * static_cast<float> (i) / kRate);
    gTrappedHeapOps = 0;
    tlTrap = true;
    auto [ok, hz, clarity] = estimate (sine);
    tlTrap = false;
    CHECK (gTrappedHeapOps.load() == 0, "pitch tracking touched the heap");
    CHECK (ok && std::fabs (hz / 220.0f - 1.0f) < 0.003f && clarity > 0.9f, "220 Hz sine: %.2f Hz, clarity %.2f", hz, clarity);

    for (const float f : { 82.4f, 329.6f, 987.8f })
    {
        std::vector<float> pluck (static_cast<size_t> (0.2f * kRate), 0.0f);
        AddPluck (pluck, 0, 0.5f, f, 0.2f);
        std::vector<float> settled (pluck.begin(), pluck.begin() + static_cast<long> (0.1f * kRate)); // ~50 ms after the attack
        auto [okP, hzP, clarityP] = estimate (settled);
        const float cents = 1200.0f * std::log2 (hzP / f);
        CHECK (okP && std::fabs (cents) < 15.0f && clarityP > 0.8f, "pluck at %.1f Hz read as %.1f Hz (%.1f cents, clarity %.2f)", f, hzP, cents, clarityP);
    }

    Rng rng (7);
    std::vector<float> noise (static_cast<size_t> (0.2f * kRate));
    for (auto& v : noise)
        v = 0.3f * rng.NextBipolar();
    auto [okN, hzN, clarityN] = estimate (noise);
    CHECK (! okN || clarityN < 0.8f, "white noise must not look like a clear pitch (clarity %.2f)", clarityN);
    (void) hzN;
}

/** The new note is heard through strings ringing underneath; noise is not taken for a note. */
void TestPitchTrackerNewNote()
{
    std::printf ("PitchTracker: new note over a drone\n");
    PitchTracker tracker;
    tracker.Init (kRate);

    // drone: two low strings ringing (~101 and ~193 Hz, like the open strings under harmonics), louder than the new note.
    auto drone = [] (std::vector<float>& buf, float amp)
    {
        for (size_t i = 0; i < buf.size(); ++i)
        {
            const float t = static_cast<float> (i) / kRate;
            buf[i] += amp * (0.6f * std::sin (2.0f * kPi * 101.0f * t) + 0.25f * std::sin (2.0f * kPi * 202.0f * t)
                             + 0.4f * std::sin (2.0f * kPi * 193.0f * t) + 0.15f * std::sin (2.0f * kPi * 386.0f * t));
        }
    };
    const size_t onset = static_cast<size_t> (0.5f * kRate);
    auto newNote = [&] (const std::vector<float>& buf, float& hz, float& salience)
    {
        tracker.Reset();
        // Feed in blocks like the engine; mark the onset inside the block that contains it.
        const size_t block = 256;
        bool marked = false;
        int countdown = 0;
        bool ok = false;
        for (size_t pos = 0; pos < buf.size(); pos += block)
        {
            const int n = static_cast<int> (std::min (block, buf.size() - pos));
            tlTrap = true;
            tracker.Push (buf.data() + pos, n);
            if (! marked && onset < pos + static_cast<size_t> (n))
            {
                const int i = static_cast<int> (onset - pos);
                tracker.MarkOnset (n - i);
                countdown = tracker.NoteDelaySamples() + i;
                marked = true;
            }
            else if (marked && countdown > 0)
            {
                countdown -= n;
                if (countdown <= 0)
                    ok = tracker.EstimateNewNote (hz, salience);
            }
            tlTrap = false;
            if (marked && countdown <= 0)
                break;
        }
        return ok;
    };
    auto cents = [] (float hz, float ref) { return 1200.0f * std::log2 (hz / ref); };
    // A string with a full set of partials (higher ones fade faster), as a real guitar note has.
    auto richPluck = [] (std::vector<float>& buf, size_t start, float amp, float freq)
    {
        for (size_t i = 0; start + i < buf.size(); ++i)
        {
            const float t = static_cast<float> (i) / kRate;
            float v = 0.0f;
            for (int h = 1; h <= 12 && static_cast<float> (h) * freq < 0.45f * kRate; ++h)
                v += std::exp (-t * (1.0f + 0.6f * static_cast<float> (h))) / std::pow (static_cast<float> (h), 1.1f)
                   * std::sin (2.0f * kPi * static_cast<float> (h) * freq * t);
            buf[start + i] += amp * v;
        }
    };

    gTrappedHeapOps = 0;
    for (const float f : { 82.4f, 110.0f, 146.8f, 196.0f, 329.6f, 493.9f, 659.3f, 987.8f })
    {
        std::vector<float> clean (static_cast<size_t> (0.8f * kRate), 0.0f);
        AddPluck (clean, onset, 0.4f, f, 0.3f);
        float hz = 0.0f, salience = 0.0f;
        const bool ok = newNote (clean, hz, salience);
        CHECK (ok && std::fabs (cents (hz, f)) < 30.0f && salience > 0.5f, "clean pluck %.1f Hz read as %.1f Hz (salience %.2f)", f, hz, salience);

        std::vector<float> over (static_cast<size_t> (0.8f * kRate), 0.0f);
        drone (over, 0.4f);
        richPluck (over, onset, 0.15f, f);
        const bool ok2 = newNote (over, hz, salience);
        CHECK (ok2 && std::fabs (cents (hz, f)) < 30.0f && salience > 0.5f, "pluck %.1f Hz over a drone read as %.1f Hz (salience %.2f)", f, hz, salience);
    }

    // Natural harmonics: nearly pure tones, quiet, over the drone.
    for (const float f : { 370.0f, 493.9f, 554.4f, 740.0f, 1108.7f, 1661.2f })
    {
        std::vector<float> buf (static_cast<size_t> (0.8f * kRate), 0.0f);
        drone (buf, 0.4f);
        for (size_t i = onset; i < buf.size(); ++i)
        {
            const float t = static_cast<float> (i - onset) / kRate;
            buf[i] += 0.08f * std::exp (-t / 1.5f) * (std::sin (2.0f * kPi * f * t) + 0.08f * std::sin (4.0f * kPi * f * t));
        }
        float hz = 0.0f, salience = 0.0f;
        const bool ok = newNote (buf, hz, salience);
        CHECK (ok && std::fabs (cents (hz, f)) < 30.0f && salience > 0.5f, "harmonic %.1f Hz over a drone read as %.1f Hz (salience %.2f)", f, hz, salience);
    }

    // A noise burst (a muted pick scrape) over the drone is not a note.
    {
        std::vector<float> buf (static_cast<size_t> (0.8f * kRate), 0.0f);
        drone (buf, 0.4f);
        Rng rng (11);
        for (size_t i = onset; i < onset + static_cast<size_t> (0.15f * kRate); ++i)
            buf[i] += 0.2f * rng.NextBipolar() * std::exp (-static_cast<float> (i - onset) / (0.05f * kRate));
        float hz = 0.0f, salience = 0.0f;
        const bool ok = newNote (buf, hz, salience);
        CHECK (! ok || salience < 0.35f, "noise burst over a drone must not read as a note (%.1f Hz, salience %.2f)", hz, salience);
    }

    // Nothing new: the drone alone.
    {
        std::vector<float> buf (static_cast<size_t> (0.8f * kRate), 0.0f);
        drone (buf, 0.4f);
        float hz = 0.0f, salience = 0.0f;
        const bool ok = newNote (buf, hz, salience);
        CHECK (! ok, "no new note in a steady drone (%.1f Hz, salience %.2f)", hz, salience);
    }
    CHECK (gTrappedHeapOps.load() == 0, "new-note pitch touched the heap");
}

void TestKeyEstimator()
{
    std::printf ("KeyEstimator\n");
    KeyEstimator key;
    key.Reset();
    CHECK (! key.Known(), "unknown before hearing anything");

    // A tune in D major (with C# and F#), the tonic and fifth leaned on.
    for (const int midi : { 62, 66, 69, 74, 73, 71, 69, 67, 66, 64, 62, 69, 62, 66, 64, 62 })
        key.AddNote (static_cast<float> (midi), 1.0f);
    key.Update (0.1f);
    CHECK (key.Known() && key.Root() == 2 && ! key.Minor(), "D major expected, got root %d %s", key.Root(), key.Minor() ? "minor" : "major");
    CHECK (key.InScale (6) && key.InScale (1) && ! key.InScale (5) && ! key.InScale (0), "D major scale has F# and C#, not F or C");
    CHECK (key.Degree (2) == 0 && key.Degree (9) == 4, "D is the tonic, A the fifth");

    // E E F G G F E D C: E leads, but F is played, so not E minor.
    key.Reset();
    for (const int midi : { 64, 64, 65, 67, 67, 65, 64, 62, 60, 60, 62, 64 })
        key.AddNote (static_cast<float> (midi), 1.0f);
    key.Update (0.1f);
    CHECK (key.Known() && key.InScale (5) && key.InScale (0) && ! key.InScale (6),
           "a tune with F and C must not be heard in a key with F# (root %d %s)", key.Root(), key.Minor() ? "minor" : "major");
}

/** Feeds a C-major tune to the counter-melody and checks the rules it promises. */
void TestCounterMelody()
{
    std::printf ("CounterMelody\n");

    struct Note { int midi; float seconds; };
    const Note tune[] = { { 64, .5f }, { 64, .5f }, { 65, .5f }, { 67, .5f }, { 67, .5f }, { 65, .5f }, { 64, .5f }, { 62, .5f },
                          { 60, .5f }, { 60, .5f }, { 62, .5f }, { 64, .5f }, { 64, .75f }, { 62, .25f }, { 62, 1.0f },
                          { 64, .5f }, { 64, .5f }, { 65, .5f }, { 67, .5f }, { 67, .5f }, { 65, .5f }, { 64, .5f }, { 62, .5f },
                          { 60, .5f }, { 60, .5f }, { 62, .5f }, { 64, .5f }, { 62, .75f }, { 60, .25f }, { 60, 1.0f } };
    const float cMajor[12] = { 1, 0, 0.3f, 0, 0.8f, 0.2f, 0, 0.7f, 0, 0.2f, 0, 0.1f };
    constexpr int kBlock = 480;

    struct Result
    {
        std::vector<int> whistle; // note at the end of each guitar note
        std::vector<int> melody;
        std::vector<float> audio;
        uint32_t moves = 0;
        bool heardBeforeKey = false;
    };

    auto run = [&] (float level)
    {
        Result r;
        CounterMelody cm;
        cm.Init (kRate);
        cm.SetLevel (level);
        std::vector<float> l (kBlock), rr (kBlock);
        auto render = [&] (float seconds)
        {
            for (int b = 0; b < static_cast<int> (seconds * kRate / kBlock); ++b)
            {
                std::fill (l.begin(), l.end(), 0.0f);
                std::fill (rr.begin(), rr.end(), 0.0f);
                tlTrap = true;
                cm.Process (l.data(), rr.data(), kBlock);
                tlTrap = false;
                r.audio.insert (r.audio.end(), l.begin(), l.end());
            }
        };
        for (const Note& n : tune)
        {
            cm.SetHarmony (cMajor, 0.15f);
            const bool knewKey = cm.Key().Known();
            cm.OnMelodyNote (static_cast<float> (n.midi), 0.7f);
            if (! knewKey && cm.CurrentNote() >= 0 && ! cm.Key().Known())
                r.heardBeforeKey = true;
            render (n.seconds);
            r.melody.push_back (n.midi);
            r.whistle.push_back (cm.CurrentNote());
        }
        render (12.0f); // the guitar stops
        r.moves = cm.Moves();
        r.whistle.push_back (cm.CurrentNote());
        return r;
    };

    gTrappedHeapOps = 0;
    const Result a = run (1.0f);
    const Result b = run (1.0f);
    CHECK (gTrappedHeapOps.load() == 0, "counter-melody touched the heap");
    CHECK (a.whistle == b.whistle && a.audio == b.audio, "the counter-melody must be deterministic");
    CHECK (! a.heardBeforeKey, "silent until the key is known");

    int sung = 0, consonant = 0, outOfKey = 0, harsh = 0;
    for (size_t i = 0; i < a.melody.size(); ++i)
    {
        const int w = a.whistle[i];
        if (w < 0)
            continue;
        ++sung;
        const int pc = w % 12;
        if (pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10)
            ++outOfKey;
        const int interval = ((w - a.melody[i]) % 12 + 12) % 12;
        if (interval == 3 || interval == 4 || interval == 8 || interval == 9 || interval == 0 || interval == 7)
            ++consonant;
        if (interval == 1 || interval == 6 || interval == 11)
            ++harsh;
        CHECK (w > a.melody[i], "the whistle sings above the guitar (%d vs %d)", w, a.melody[i]);
    }
    CHECK (sung >= 20, "the whistle should sing through most of the tune (%d of %zu notes)", sung, a.melody.size());
    CHECK (outOfKey == 0, "%d whistle notes out of C major", outOfKey);
    CHECK (harsh == 0, "%d minor seconds / tritones / major sevenths against the guitar", harsh);
    CHECK (consonant >= sung * 8 / 10, "mostly thirds, sixths, fifths and octaves against the guitar (%d of %d)", consonant, sung);
    CHECK (a.moves >= 6 && a.moves < static_cast<uint32_t> (a.melody.size()), "it moves, but less often than the guitar (%u moves, %zu notes)",
           a.moves, a.melody.size());
    const int last = a.whistle[a.whistle.size() - 2];
    CHECK (last % 12 == 0 || last % 12 == 4 || last % 12 == 7, "the phrase resolves to the tonic chord (ended on %d)", last);
    CHECK (a.whistle.back() == -1, "it goes quiet after the guitar stops");
    bool silentEnd = true;
    for (size_t i = a.audio.size() - static_cast<size_t> (kRate); i < a.audio.size(); ++i)
        silentEnd = silentEnd && a.audio[i] == 0.0f;
    CHECK (silentEnd, "exact silence once it has faded");
    const float level = RmsOf (a.audio, static_cast<size_t> (2.0f * kRate), static_cast<size_t> (8.0f * kRate));
    CHECK (level > 0.01f && level < 0.1f, "whistle level at 1.0: rms %.4f", level);

    const Result muted = run (0.0f);
    bool allZero = true;
    for (const float v : muted.audio)
        allZero = allZero && v == 0.0f;
    CHECK (allZero, "level 0 outputs exact silence");
}

void TestSampleEq()
{
    std::printf ("SampleEq\n");
    auto gainAt = [] (float hz, float lowCut, float lowDb, float midDb, float highDb)
    {
        SampleEq eq;
        eq.SetLowCut (lowCut);
        eq.SetGains (lowDb, midDb, highDb);
        eq.Init (kRate); // starts at the settings, no sweep
        const auto n = static_cast<size_t> (0.5f * kRate);
        std::vector<float> l (n), r (n);
        for (size_t i = 0; i < n; ++i)
            l[i] = r[i] = std::sin (2.0f * kPi * hz * static_cast<float> (i) / kRate);
        for (size_t pos = 0; pos < n; pos += 256)
            eq.Process (l.data() + pos, r.data() + pos, static_cast<int> (std::min<size_t> (256, n - pos)));
        return GainToDb (RmsOf (l, n / 2, n) * std::sqrt (2.0f));
    };

    CHECK (std::fabs (gainAt (1000.0f, SampleEq::kLowCutOffHz, 0, 0, 0)) < 0.1f, "flat by default at 1 kHz");
    CHECK (std::fabs (gainAt (100.0f, SampleEq::kLowCutOffHz, 0, 0, 0)) < 0.3f, "flat by default at 100 Hz");
    CHECK (gainAt (60.0f, 300.0f, 0, 0, 0) < -18.0f, "low cut at 300 Hz removes 60 Hz: %.1f dB", gainAt (60.0f, 300.0f, 0, 0, 0));
    CHECK (std::fabs (gainAt (3000.0f, 300.0f, 0, 0, 0)) < 0.5f, "low cut leaves 3 kHz alone");
    CHECK (gainAt (80.0f, SampleEq::kLowCutOffHz, -12, 0, 0) < -10.0f, "low shelf -12 dB cuts 80 Hz: %.1f dB", gainAt (80.0f, SampleEq::kLowCutOffHz, -12, 0, 0));
    CHECK (std::fabs (gainAt (1000.0f, SampleEq::kLowCutOffHz, 0, 6, 0) - 6.0f) < 0.3f, "mid +6 dB at 1 kHz");
    CHECK (gainAt (12000.0f, SampleEq::kLowCutOffHz, 0, 0, -12) < -10.0f, "high shelf -12 dB cuts 12 kHz");
}

/** Bodies: a Kalimba note rings with its tine overtone (x6.27), a Pure one does not. */
void TestResonatorBodies()
{
    std::printf ("KeyResonator bodies\n");
    auto ring = [] (ResonatorBody body, float probeHz)
    {
        KeyResonator res;
        res.Init (kRate);
        res.SetDecaySec (0.12f);
        res.SetBody (body);
        const float note = 440.0f;
        res.SetFrequencies (&note, 1);
        const auto n = static_cast<size_t> (1.0f * kRate);
        std::vector<float> in (n, 0.0f), l (n), r (n);
        for (size_t i = 0; i < 64; ++i)
            in[i] = (i % 2 == 0 ? 0.5f : -0.5f) * (1.0f - static_cast<float> (i) / 64.0f); // a click
        for (size_t pos = 0; pos < n; pos += 256)
        {
            const int k = static_cast<int> (std::min<size_t> (256, n - pos));
            res.Process (in.data() + pos, in.data() + pos, l.data() + pos, r.data() + pos, k);
        }
        double re = 0.0, im = 0.0;
        for (size_t i = 0; i < n; ++i)
        {
            re += l[i] * std::cos (2.0 * 3.141592653589793 * probeHz * static_cast<double> (i) / kRate);
            im += l[i] * std::sin (2.0 * 3.141592653589793 * probeHz * static_cast<double> (i) / kRate);
        }
        return std::sqrt (re * re + im * im);
    };

    const double kalimbaFund = ring (ResonatorBody::Kalimba, 440.0f), kalimbaTine = ring (ResonatorBody::Kalimba, 440.0f * 6.27f);
    const double pureFund = ring (ResonatorBody::Pure, 440.0f), pureTine = ring (ResonatorBody::Pure, 440.0f * 6.27f);
    CHECK (kalimbaFund > 0.0 && kalimbaTine > kalimbaFund * 0.02, "kalimba has its tine overtone (%.3g vs %.3g)", kalimbaTine, kalimbaFund);
    CHECK (pureTine < pureFund * 0.01, "pure has no overtone (%.3g vs %.3g)", pureTine, pureFund);
    const double marimbaBar = ring (ResonatorBody::Marimba, 440.0f * 3.99f), glassBar = ring (ResonatorBody::Glass, 440.0f * 2.76f);
    CHECK (marimbaBar > ring (ResonatorBody::Pure, 440.0f * 3.99f) * 5.0, "marimba has its x3.99 bar mode");
    CHECK (glassBar > ring (ResonatorBody::Pure, 440.0f * 2.76f) * 5.0, "glass has its x2.76 mode");
}

/** Whistles = 0 means no counter-melody; Nature = 0 means no samples. */
void TestEngineWhistles()
{
    std::printf ("OvergrowEngine: Whistles / Nature\n");

    struct Run { float tail; uint32_t triggers; int whistleNote; uint32_t moves; int keyRoot; };
    auto playThenListen = [] (float whistles, float nature)
    {
        Ledger ledger;
        auto engine = std::make_unique<OvergrowEngine>();
        engine->SetPoolCapacities (8, 2, 4);
        engine->Init (kRate);
        for (uint32_t id = 1; id <= 4; ++id)
        {
            Sample* s = MakePing (id, PoolId::OneShots, 300.0f + 100.0f * static_cast<float> (id), 0.3f);
            ledger.alive.insert (s);
            engine->Commands().Push ({ EngineCommand::Type::AddSample, PoolId::OneShots, s });
        }

        // Only the one-shots and the whistle: no pad, swells, grains, tune, space or wear.
        EngineParams p;
        p.macro = 1.0f;
        p.bloomAmount = p.swellAmount = p.grainAmount = p.spaceAmount = p.guitarSend = p.wearAmount = p.tuneAmount = 0.0f;
        p.whistleAmount = whistles;
        p.natureAmount = nature;
        engine->SetParams (p);

        // A little tune in A major, then silence.
        const float notes[] = { 220.0f, 277.2f, 329.6f, 277.2f, 246.9f, 220.0f, 329.6f, 293.7f, 277.2f, 246.9f, 220.0f, 220.0f, 277.2f, 329.6f, 440.0f, 220.0f };
        std::vector<float> in (static_cast<size_t> (8.0f * kRate), 0.0f);
        for (int k = 0; k < 16; ++k)
            AddPluck (in, static_cast<size_t> ((0.1f + 0.4f * static_cast<float> (k)) * kRate), 0.5f, notes[k], 0.38f);
        std::vector<float> outL, outR;
        RunBlocks (*engine, in, outL, outR, ledger);

        Run r {};
        r.triggers = engine->Telemetry().triggers.load();
        r.whistleNote = engine->Telemetry().whistleNote.load();
        r.moves = engine->Telemetry().whistleMoves.load();
        r.keyRoot = engine->Telemetry().keyRoot.load();
        // The last pluck is at 6.1 s; its one-shot (0.3 s) is over by 6.5 s.
        r.tail = Rms (outL, static_cast<size_t> (6.9f * kRate), static_cast<size_t> (7.9f * kRate));
        engine->ReleaseAll (&Ledger::Release, &ledger);
        return r;
    };

    const Run off = playThenListen (0.0f, 0.5f);
    const Run on = playThenListen (1.0f, 0.5f);
    const Run noNature = playThenListen (1.0f, 0.0f);
    const Run nothing = playThenListen (0.0f, 0.0f);
    CHECK (on.keyRoot == 9, "the engine should hear A major from the plucks (root %d)", on.keyRoot);
    CHECK (on.moves >= 3 && on.whistleNote >= 0, "the counter-melody sings (%u moves, note %d)", on.moves, on.whistleNote);
    CHECK (on.tail > 1.0e-3f, "Whistles = 100 %% sings on after the guitar (cadence), rms %.5f", on.tail);
    CHECK (off.tail < on.tail * 0.03f, "Whistles = 0 is silent after the guitar: %.6f vs %.5f", off.tail, on.tail);
    CHECK (off.triggers > 4 && noNature.triggers == 0, "Nature = 0 fires no one-shots (%u vs %u)", noNature.triggers, off.triggers);
    CHECK (noNature.tail > 1.0e-3f, "the whistle does not depend on Nature");
    CHECK (nothing.tail == 0.0f, "Whistles = 0 and Nature = 0: silence (%g)", nothing.tail);
}

} // namespace


/** A full pool replaces its stalest sound, and never trades a fresh one for something staler. */
void TestPoolInsertOrder()
{
    std::printf ("SamplePool insert order\n");
    std::vector<std::unique_ptr<Sample>> samples;
    auto make = [&] (uint16_t budget)
    {
        samples.emplace_back (MakePing (static_cast<uint32_t> (samples.size() + 1), PoolId::Beds, 300.0f, 0.2f));
        samples.back()->playBudget = budget;
        return samples.back().get();
    };

    // The drain we heard: a spent bed still sounding, three fresh ones waiting.
    SamplePool pool;
    pool.SetCapacity (4);
    Sample* spentPlaying = make (1);
    spentPlaying->plays = 1;
    spentPlaying->playRefs = 1;
    Sample* fresh[3] = { make (1), make (1), make (1) };
    pool.Insert (spentPlaying);
    for (Sample* f : fresh)
        pool.Insert (f);
    Sample* arrival = make (1);
    CHECK (pool.Insert (arrival) == spentPlaying, "the spent bed makes way, even while it still sounds");
    CHECK (pool.Contains (fresh[0]) && pool.Contains (fresh[1]) && pool.Contains (fresh[2]), "no fresh bed was thrown away");

    // A stock sound arriving at a pool of fresh ones is turned away.
    Sample* stock = make (0);
    CHECK (pool.Insert (stock) == stock && ! pool.Contains (stock), "stock does not replace fresh sounds");
    spentPlaying->playRefs = 0;
}

/** No sound repeats while the palette has others, even a lone fresh one among stock sounds. */
void TestNoRepeats()
{
    std::printf ("OneShotPool: no repeats\n");
    std::vector<std::unique_ptr<Sample>> samples;
    OneShotPool shots;
    shots.Pool().SetCapacity (8);
    shots.Init (kRate);
    shots.SetPaletteSize (4);
    for (int i = 0; i < 4; ++i)
    {
        samples.emplace_back (MakePing (static_cast<uint32_t> (i + 1), PoolId::OneShots, 300.0f + 40.0f * static_cast<float> (i), 0.1f));
        samples.back()->playBudget = i == 0 ? 3 : 0; // one fresh, three stock
        shots.Pool().Insert (samples.back().get());
    }

    Rng rng (21);
    std::vector<const Sample*> order;
    for (int k = 0; k < 40; ++k)
    {
        shots.Trigger (0.5f, rng);
        order.push_back (shots.LastSample());
        shots.StopAll();
    }
    int closeRepeats = 0;
    for (size_t k = 1; k < order.size(); ++k)
        for (size_t j = (k >= 3 ? k - 3 : 0); j < k; ++j)
            closeRepeats += order[k] == order[j] ? 1 : 0;
    CHECK (closeRepeats == 0, "%d repeats within 4 hits", closeRepeats);
    CHECK (order[0] == samples[0].get(), "the fresh sound is still played first");
}

/** Tonal sounds are played onto the nearest note of the key, at trigger time. */
void TestKeyTuning()
{
    std::printf ("Key tuning\n");
    auto near = [] (float a, float b) { return std::fabs (a - b) < 1.0e-3f; };
    const float eFlat = 440.0f * std::exp2 (-6.0f / 12.0f);
    CHECK (near (KeyEstimator::TuningRatio (440.0f, 9, true), 1.0f), "A stays in A minor");
    CHECK (near (KeyEstimator::TuningRatio (450.0f, 9, true), 440.0f / 450.0f), "450 Hz moves down to A");
    const float inC = KeyEstimator::TuningRatio (eFlat, 0, false);
    CHECK (near (inC, std::exp2 (-1.0f / 12.0f)) || near (inC, std::exp2 (1.0f / 12.0f)), "Eb moves a semitone in C major (%.4f)", inC);
    CHECK (near (KeyEstimator::TuningRatio (eFlat, 0, true), 1.0f), "Eb stays in C minor");
    CHECK (near (KeyEstimator::TuningRatio (0.0f, 4, true), 1.0f) && near (KeyEstimator::TuningRatio (500.0f, -1, true), 1.0f),
           "untonal sounds and unknown keys are left alone");

    // A 466 Hz (Bb) ping in a pool tuned to A minor plays at 440 or 493.9 Hz.
    OneShotPool shots;
    shots.Pool().SetCapacity (2);
    shots.Init (kRate);
    shots.SetVariation (0.0f, 0.0f);
    std::unique_ptr<Sample> ping (MakePing (1, PoolId::OneShots, 466.16f, 0.5f));
    ping->pitchHz = 466.16f;
    shots.Pool().Insert (ping.get());
    shots.SetKey (9, true);
    Rng rng (3);
    shots.Trigger (1.0f, rng);
    std::vector<float> l (static_cast<size_t> (0.4f * kRate), 0.0f), r (l.size(), 0.0f);
    shots.Process (l.data(), r.data(), static_cast<int> (l.size()));
    int crossings = 0;
    for (size_t i = static_cast<size_t> (0.05f * kRate); i + 1 < static_cast<size_t> (0.35f * kRate); ++i)
        crossings += (l[i] <= 0.0f && l[i + 1] > 0.0f) ? 1 : 0;
    const float hz = static_cast<float> (crossings) / 0.3f;
    CHECK (std::fabs (hz - 440.0f) < 8.0f || std::fabs (hz - 493.9f) < 8.0f, "Bb ping heard at %.1f Hz in A minor", hz);
    shots.StopAll();
}

/** Two bed layers share one pool: different loops, preferably different kinds; short loops move on. */
void TestBedLayers()
{
    std::printf ("Bed layers\n");
    CHECK (BedKindFromText ("steady light rain in a forest") == BedKind::Rain, "rain");
    CHECK (BedKindFromText ("A calm river flowing") == BedKind::Water, "water");
    CHECK (BedKindFromText ("bamboo grove rustling in a light breeze") == BedKind::Air, "air");
    CHECK (BedKindFromText ("crickets at night") == BedKind::Life, "life");

    Ledger ledger;
    auto engine = std::make_unique<OvergrowEngine>();
    engine->SetPoolCapacities (4, 6, 4);
    engine->Init (kRate);
    const BedKind kinds[] = { BedKind::Water, BedKind::Water, BedKind::Water, BedKind::Air };
    for (uint32_t i = 0; i < 4; ++i)
    {
        Sample* s = MakePing (i + 1, PoolId::Beds, 150.0f + 30.0f * static_cast<float> (i), 3.0f); // 3 s loops
        s->kind = kinds[i];
        ledger.alive.insert (s);
        engine->Commands().Push ({ EngineCommand::Type::AddSample, PoolId::Beds, s });
    }
    EngineParams p;
    p.macro = 1.0f;
    p.bedIntervalSec = 60.0f; // long: the loop length decides
    p.crossfadeSec = 0.5f;
    engine->SetParams (p);

    std::vector<float> in (static_cast<size_t> (20.0f * kRate), 0.0f);
    for (int k = 0; k < 50; ++k)
        AddPluck (in, static_cast<size_t> ((0.1f + 0.4f * static_cast<float> (k)) * kRate), 0.4f, 220.0f, 0.4f);
    std::vector<float> outL, outR;

    int differentKinds = 0, checks = 0;
    for (size_t pos = 0; pos < in.size(); pos += 4800)
    {
        std::vector<float> chunk (in.begin() + static_cast<std::ptrdiff_t> (pos), in.begin() + static_cast<std::ptrdiff_t> (pos + 4800));
        RunBlocks (*engine, chunk, outL, outR, ledger);
        const auto& t = engine->Telemetry();
        if (t.currentBedId.load() != 0 && t.secondBedId.load() != 0)
        {
            ++checks;
            CHECK (t.currentBedId.load() != t.secondBedId.load(), "both layers on the same loop");
            differentKinds += t.bedKind[0].load() != t.bedKind[1].load() ? 1 : 0;
        }
    }
    CHECK (checks > 30, "both layers should play (%d)", checks);
    CHECK (differentKinds * 10 >= checks * 6, "mostly water + air, not water + water (%d of %d)", differentKinds, checks);
    CHECK (engine->Telemetry().bedChanges.load() >= 6, "3 s loops with a 60 s interval still move on (%u changes)",
           engine->Telemetry().bedChanges.load());
    engine->ReleaseAll (&Ledger::Release, &ledger);
    CHECK (ledger.alive.empty(), "leaked %zu samples", ledger.alive.size());
}

/** Wildlife calls happen on their own while you play, never with Wildlife at 0, and trail off after. */
void TestCalls()
{
    std::printf ("Wildlife calls\n");
    auto run = [] (float wildlife, float playSeconds, float quietSeconds, uint32_t& callsWhilePlaying, uint32_t& callsLate)
    {
        Ledger ledger;
        auto engine = std::make_unique<OvergrowEngine>();
        engine->SetPoolCapacities (4, 2, 8);
        engine->Init (kRate);
        for (uint32_t i = 0; i < 6; ++i)
        {
            Sample* s = MakePing (i + 1, PoolId::Calls, 2000.0f + 300.0f * static_cast<float> (i), 0.6f);
            ledger.alive.insert (s);
            engine->Commands().Push ({ EngineCommand::Type::AddSample, PoolId::Calls, s });
        }
        EngineParams p;
        p.macro = 0.8f;
        p.wildlifeAmount = wildlife;
        engine->SetParams (p);

        std::vector<float> in (static_cast<size_t> (playSeconds * kRate), 0.0f);
        for (int k = 0; static_cast<float> (k) * 0.5f + 0.1f < playSeconds - 0.5f; ++k)
            AddPluck (in, static_cast<size_t> ((0.1f + 0.5f * static_cast<float> (k)) * kRate), 0.4f, 196.0f, 0.45f);
        std::vector<float> outL, outR;
        gTrappedHeapOps = 0;
        RunBlocks (*engine, in, outL, outR, ledger);
        callsWhilePlaying = engine->Telemetry().calls.load();
        std::vector<float> quiet (static_cast<size_t> (quietSeconds * kRate), 0.0f);
        RunBlocks (*engine, quiet, outL, outR, ledger);
        const uint32_t afterQuiet = engine->Telemetry().calls.load();
        std::vector<float> lastBit (static_cast<size_t> (20.0f * kRate), 0.0f);
        RunBlocks (*engine, lastBit, outL, outR, ledger);
        callsLate = engine->Telemetry().calls.load() - afterQuiet;
        CHECK (gTrappedHeapOps.load() == 0, "calls touched the heap %d times inside Process()", gTrappedHeapOps.load());
        engine->ReleaseAll (&Ledger::Release, &ledger);
        return ledger.alive.empty();
    };

    uint32_t playing = 0, late = 0;
    CHECK (run (1.0f, 30.0f, 40.0f, playing, late), "leak");
    CHECK (playing >= 8 && playing <= 40, "Wildlife 100 %%: a lively forest while you play (%u calls in 30 s)", playing);
    CHECK (late == 0, "a minute after you stop, the birds are quiet (%u)", late);
    CHECK (run (0.0f, 30.0f, 1.0f, playing, late), "leak");
    CHECK (playing == 0, "Wildlife 0 %%: no calls (%u)", playing);
}

/** Beds arriving one by one (loading): when the second layer had to take a loop of its partner's kind,
    it moves to another kind as soon as one arrives, instead of holding the clash for its whole turn. */
void TestBedKindsWhileLoading()
{
    std::printf ("Bed layers: kinds sort themselves out while loading\n");
    Ledger ledger;
    auto engine = std::make_unique<OvergrowEngine>();
    engine->SetPoolCapacities (4, 6, 4);
    engine->Init (kRate);
    EngineParams p;
    p.macro = 0.8f;
    p.bedIntervalSec = 40.0f;
    p.crossfadeSec = 2.0f;
    engine->SetParams (p);

    auto add = [&] (uint32_t id, BedKind kind)
    {
        Sample* s = MakePing (id, PoolId::Beds, 120.0f + 20.0f * static_cast<float> (id), 20.0f); // 20 s loops: long holds
        s->kind = kind;
        ledger.alive.insert (s);
        engine->Commands().Push ({ EngineCommand::Type::AddSample, PoolId::Beds, s });
    };
    std::vector<float> outL, outR;
    std::vector<float> second (static_cast<size_t> (kRate), 0.0f);
    add (1, BedKind::Air);
    RunBlocks (*engine, second, outL, outR, ledger);
    add (2, BedKind::Air); // all there is for the second layer: same kind for now
    RunBlocks (*engine, second, outL, outR, ledger);
    CHECK (engine->Telemetry().bedKind[0].load() == engine->Telemetry().bedKind[1].load(), "setup: both layers on air");
    add (3, BedKind::Rain);
    add (4, BedKind::Water);

    // Allow one crossfade, then the kinds must differ for the next 25 s.
    std::vector<float> settle (static_cast<size_t> (5.0f * kRate), 0.0f);
    RunBlocks (*engine, settle, outL, outR, ledger);
    int same = 0, checks = 0;
    for (int k = 0; k < 25; ++k)
    {
        RunBlocks (*engine, second, outL, outR, ledger);
        const auto& t = engine->Telemetry();
        ++checks;
        same += t.bedKind[0].load() == t.bedKind[1].load() ? 1 : 0;
    }
    CHECK (same == 0, "layers still on the same kind %d of %d s after other kinds arrived", same, checks);

    engine->ReleaseAll (&Ledger::Release, &ledger);
    CHECK (ledger.alive.empty(), "leaked %zu samples", ledger.alive.size());
}

/** A fresh (generated) bed is only used up once it has been heard, not while the layers cycle in silence. */
void TestBedHeardBeforeSpent()
{
    std::printf ("Bed freshness: used up only when heard\n");
    Ledger ledger;
    auto engine = std::make_unique<OvergrowEngine>();
    engine->SetPoolCapacities (4, 4, 4);
    engine->Init (kRate);
    Sample* fresh = MakePing (1, PoolId::Beds, 150.0f, 3.0f);
    fresh->playBudget = 1;
    fresh->kind = BedKind::Water;
    const BedKind stockKinds[] = { BedKind::Air, BedKind::Rain };
    for (Sample* s : { fresh, MakePing (2, PoolId::Beds, 180.0f, 3.0f), MakePing (3, PoolId::Beds, 210.0f, 3.0f) })
    {
        if (s != fresh)
            s->kind = stockKinds[s->id - 2];
        ledger.alive.insert (s);
        engine->Commands().Push ({ EngineCommand::Type::AddSample, PoolId::Beds, s });
    }
    EngineParams p;
    p.macro = 0.8f;
    p.bedIntervalSec = 2.0f;
    p.crossfadeSec = 0.5f;
    engine->SetParams (p);

    std::vector<float> outL, outR;
    std::vector<float> silence (static_cast<size_t> (30.0f * kRate), 0.0f);
    RunBlocks (*engine, silence, outL, outR, ledger);
    CHECK (engine->Telemetry().bedChanges.load() >= 4, "the layers move on in silence too (%u)", engine->Telemetry().bedChanges.load());
    CHECK (fresh->plays == 0 && ! fresh->IsSpent(), "30 s of silence: the fresh bed is not used up unheard (%u plays)", fresh->plays);

    std::vector<float> in (static_cast<size_t> (12.0f * kRate), 0.0f);
    for (int k = 0; k < 24; ++k)
        AddPluck (in, static_cast<size_t> ((0.1f + 0.5f * static_cast<float> (k)) * kRate), 0.4f, 220.0f, 0.45f);
    RunBlocks (*engine, in, outL, outR, ledger);
    CHECK (fresh->IsSpent(), "playing: the fresh bed is heard, then used up (%u plays)", fresh->plays);

    engine->ReleaseAll (&Ledger::Release, &ledger);
    CHECK (ledger.alive.empty(), "leaked %zu samples", ledger.alive.size());
}

/** Calls in detail: spacing, no call twice in a row, the EQ on distant calls, clearing the pool. */
void TestCallDetails()
{
    std::printf ("Wildlife calls: spacing, repeats, EQ, clearing\n");

    struct Run
    {
        std::vector<int> callBlocks; // block index of each call start
        std::vector<uint32_t> callIds;
        float rms = 0.0f;
        bool leakFree = false;
        uint32_t callsAfterClear = 0;
    };
    constexpr int kBlock = 200;
    auto run = [] (float freq, bool eqOn, bool clearHalfway)
    {
        Run result;
        Ledger ledger;
        auto engine = std::make_unique<OvergrowEngine>();
        engine->SetPoolCapacities (4, 2, 8);
        EngineParams p;
        p.macro = 1.0f;
        p.wildlifeAmount = 1.0f;
        p.bloomAmount = p.swellAmount = p.grainAmount = p.whistleAmount = p.wearAmount = p.tuneAmount = 0.0f;
        p.guitarSend = 0.0f;
        if (eqOn)
        {
            p.eqLowCutHz = 1000.0f;
            p.eqLowDb = -12.0f;
        }
        engine->SetParams (p);
        engine->Init (kRate);
        for (uint32_t i = 0; i < 6; ++i)
        {
            Sample* s = MakePing (i + 1, PoolId::Calls, freq * (1.0f + 0.05f * static_cast<float> (i)), 0.6f);
            ledger.alive.insert (s);
            engine->Commands().Push ({ EngineCommand::Type::AddSample, PoolId::Calls, s });
        }

        const float seconds = 40.0f;
        std::vector<float> in (static_cast<size_t> (seconds * kRate), 0.0f);
        for (int k = 0; static_cast<float> (k) * 0.5f + 0.6f < seconds; ++k)
            AddPluck (in, static_cast<size_t> ((0.1f + 0.5f * static_cast<float> (k)) * kRate), 0.4f, 196.0f, 0.45f);

        std::vector<float> outL (in.size(), 0.0f), outR (in.size(), 0.0f);
        uint32_t lastCount = 0;
        double energy = 0.0;
        for (size_t pos = 0, block = 0; pos < in.size(); pos += kBlock, ++block)
        {
            if (clearHalfway && pos == static_cast<size_t> (20.0f * kRate) / kBlock * kBlock)
                engine->Commands().Push ({ EngineCommand::Type::ClearPool, PoolId::Calls, nullptr });
            const int n = static_cast<int> (std::min (in.size() - pos, static_cast<size_t> (kBlock)));
            tlTrap = true;
            engine->Process (in.data() + pos, outL.data() + pos, outR.data() + pos, n);
            tlTrap = false;
            Sample* s = nullptr;
            while (engine->Retired().Pop (s))
                Ledger::Release (s, &ledger);

            const auto& t = engine->Telemetry();
            const uint32_t count = t.calls.load();
            if (count != lastCount)
            {
                for (uint32_t c = lastCount; c < count; ++c)
                    result.callBlocks.push_back (static_cast<int> (block));
                result.callIds.push_back (t.lastCallId.load());
                if (clearHalfway && pos > static_cast<size_t> (20.5f * kRate))
                    result.callsAfterClear += count - lastCount;
                lastCount = count;
            }
            for (int i = 0; i < n; ++i)
                energy += static_cast<double> (outL[pos + static_cast<size_t> (i)]) * outL[pos + static_cast<size_t> (i)]
                        + static_cast<double> (outR[pos + static_cast<size_t> (i)]) * outR[pos + static_cast<size_t> (i)];
        }
        result.rms = static_cast<float> (std::sqrt (energy / static_cast<double> (2 * in.size())));
        engine->ReleaseAll (&Ledger::Release, &ledger);
        result.leakFree = ledger.alive.empty();
        return result;
    };

    gTrappedHeapOps = 0;
    const Run busy = run (2400.0f, false, false);
    CHECK (busy.leakFree, "leak");
    CHECK (busy.callBlocks.size() >= 15, "Wildlife 100 %%: busy (%zu calls in 40 s)", busy.callBlocks.size());
    int minGapBlocks = 1 << 30;
    for (size_t k = 1; k < busy.callBlocks.size(); ++k)
        minGapBlocks = std::min (minGapBlocks, busy.callBlocks[k] - busy.callBlocks[k - 1]);
    CHECK (static_cast<float> (minGapBlocks * kBlock) >= 0.5f * kRate - static_cast<float> (kBlock),
           "calls at least 0.5 s apart (closest %.3f s)", static_cast<float> (minGapBlocks * kBlock) / kRate);
    int repeats = 0;
    for (size_t k = 1; k < busy.callIds.size(); ++k)
        repeats += busy.callIds[k] == busy.callIds[k - 1] ? 1 : 0;
    CHECK (busy.callIds.size() == busy.callBlocks.size() && repeats == 0, "the same call twice in a row %d times", repeats);
    CHECK (gTrappedHeapOps.load() == 0, "calls touched the heap %d times inside Process()", gTrappedHeapOps.load());

    // Low calls with a 1 kHz low cut and -12 dB lows: near and far calls alike must be cut.
    const Run flat = run (200.0f, false, false);
    const Run cut = run (200.0f, true, false);
    CHECK (flat.rms > 1.0e-4f, "low calls are heard with a flat EQ (rms %.5f)", flat.rms);
    CHECK (cut.rms < 0.1f * flat.rms, "EQ low cut removes low calls, distant ones too (%.1f dB)",
           20.0f * std::log10 (std::max (cut.rms, 1.0e-9f) / flat.rms));

    // Clearing the calls pool mid-flight: sounding calls finish, nothing new starts, nothing leaks.
    const Run cleared = run (2400.0f, false, true);
    CHECK (cleared.leakFree, "clearing the calls pool leaked");
    CHECK (cleared.callsAfterClear == 0, "no calls from an empty pool (%u)", cleared.callsAfterClear);

    // Tuning never moves a sound more than a semitone, whatever its pitch and the key.
    float worst = 0.0f;
    for (int root = 0; root < 12; ++root)
        for (bool minor : { false, true })
            for (float hz = 40.0f; hz < 12000.0f; hz *= 1.0123f)
                worst = std::max (worst, std::fabs (12.0f * std::log2 (KeyEstimator::TuningRatio (hz, root, minor))));
    CHECK (worst <= 1.0001f, "tuning moves at most a semitone (worst %.4f)", worst);
}

int main()
{
    TestSpscQueue();
    TestEnvelopeFollower();
    TestOnsets();
    TestConditioner();
    TestSpectralBloom();
    TestKeyResonator();
    TestResonatorBodies();
    TestPitchTracker();
    TestPitchTrackerNewNote();
    TestKeyEstimator();
    TestCounterMelody();
    TestSampleEq();
    TestGrainCloud();
    TestTapeWear();
    TestReverseSwell();
    TestSpaceReverb();
    TestOneShotPalette();
    TestFreshness();
    TestPoolInsertOrder();
    TestNoRepeats();
    TestKeyTuning();
    TestBedLayers();
    TestCalls();
    TestCallDetails();
    TestBedHeardBeforeSpent();
    TestBedKindsWhileLoading();
    TestEngine();
    TestEngineWhistles();

    std::printf ("\n%d checks, %d failures\n", gChecks, gFailures);
    return gFailures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
