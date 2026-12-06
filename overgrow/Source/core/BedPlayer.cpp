#include "BedPlayer.h"

#include <algorithm>

namespace overgrow
{

void BedPlayer::Init (float sampleRate) noexcept
{
    StopAll();
    sampleRate_ = sampleRate > 0.0f ? sampleRate : 48000.0f;
    fading_ = false;
    fadePos_ = 1.0f;
    samplesUntilChange_ = 0;
    gain_ = 0.0f;
    level_ = levelTarget_;
    SetCrossfadeSec (crossfadeSec_);
    SetGainSmoothingMs (gainAttackMs_, gainReleaseMs_);
}

void BedPlayer::SetChangeIntervalSec (float seconds) noexcept
{
    seconds = Clamp (seconds, 1.0f, 3600.0f);
    if (seconds != intervalSec_)
    {
        // Rescale the running countdown so a knob move takes effect promptly.
        const float ratio = seconds / intervalSec_;
        samplesUntilChange_ = static_cast<int64_t> (static_cast<float> (samplesUntilChange_) * ratio);
        intervalSec_ = seconds;
    }
}

void BedPlayer::SetCrossfadeSec (float seconds) noexcept
{
    crossfadeSec_ = Clamp (seconds, 0.05f, 30.0f);
    fadeInc_ = 1.0f / (crossfadeSec_ * sampleRate_);
}

void BedPlayer::SetGainSmoothingMs (float attackMs, float releaseMs) noexcept
{
    gainAttackMs_ = attackMs;
    gainReleaseMs_ = releaseMs;
    gainAttackCoeff_ = OnePoleCoeff (attackMs, sampleRate_);
    gainReleaseCoeff_ = OnePoleCoeff (releaseMs, sampleRate_);
}

void BedPlayer::Assign (Deck& deck, const Sample* sample, uint32_t position) noexcept
{
    if (deck.sample != nullptr)
        --deck.sample->playRefs;

    deck.sample = sample;
    deck.position = position;
    deck.heard = false;

    if (sample != nullptr)
        ++sample->playRefs;
}

void BedPlayer::ScheduleNextChange (Rng& rng) noexcept
{
    const float jitter = 0.8f + 0.4f * rng.Next01();
    float hold = intervalSec_ * jitter;

    // A short loop heard over and over becomes recognisable: move on after a couple of passes.
    if (const Sample* s = decks_[current_].sample)
    {
        const float loopSec = static_cast<float> (s->numFrames) / sampleRate_;
        hold = std::min (hold, std::max (maxLoops_ * loopSec * jitter, 2.0f * crossfadeSec_));
    }
    samplesUntilChange_ = static_cast<int64_t> ((hold + crossfadeSec_) * sampleRate_);
}

const Sample* BedPlayer::PickNext (Rng& rng) const noexcept
{
    // Never what this layer or its partner is playing; then a kind the partner is not playing;
    // then the freshest (fresh, stock, spent), the least played; random among equals.
    const Sample* mine = decks_[current_].sample;
    const Sample* theirs = partner_ != nullptr ? partner_->Current() : nullptr;
    const Sample* theirsOut = partner_ != nullptr ? partner_->Outgoing() : nullptr;
    const BedKind theirKind = theirs != nullptr ? theirs->kind : BedKind::Unknown;

    auto score = [&] (const Sample* s)
    {
        int sc = s->Staleness() * 4 + (s->plays > 3 ? 3 : static_cast<int> (s->plays));
        if (theirKind != BedKind::Unknown && s->kind == theirKind)
            sc += 16;
        return sc;
    };

    const Sample* best = nullptr;
    int bestScore = 1 << 30, ties = 0;
    for (int i = 0; i < pool_->Size(); ++i)
    {
        const Sample* s = pool_->At (i);
        if (s == theirs || s == theirsOut || (s == mine && pool_->Size() > 1))
            continue;
        const int sc = score (s);
        if (sc < bestScore)
        {
            best = s;
            bestScore = sc;
            ties = 1;
        }
        else if (sc == bestScore && rng.NextInt (static_cast<uint32_t> (++ties)) == 0)
        {
            best = s;
        }
    }
    return best;
}

void BedPlayer::BeginCrossfade (const Sample* next, Rng& rng) noexcept
{
    const int incoming = 1 - current_;
    const uint32_t start = next != nullptr ? rng.NextInt (next->numFrames) : 0u;

    Assign (decks_[incoming], next, start);
    current_ = incoming;
    fading_ = true;
    fadePos_ = 0.0f;
    ++crossfades_;
    ScheduleNextChange (rng);
}

void BedPlayer::Process (float* outL, float* outR, int numFrames, Rng& rng) noexcept
{
    // Scheduling happens at block rate.
    if (! fading_)
    {
        const Sample* playing = decks_[current_].sample;

        if (pool_->Empty())
        {
            if (playing != nullptr)
                BeginCrossfade (nullptr, rng); // pool was cleared: fade out
        }
        else if (playing == nullptr || samplesUntilChange_ <= 0)
        {
            const Sample* next = PickNext (rng);
            if (next != nullptr && next != playing)
                BeginCrossfade (next, rng);
            else
                ScheduleNextChange (rng); // nothing else to play yet: keep this one, look again later
        }
        else if (const Sample* theirs = partner_ != nullptr ? partner_->Current() : nullptr;
                 theirs != nullptr && playing->kind != BedKind::Unknown && playing->kind == theirs->kind)
        {
            // Same kind as the partner (it was all there was, e.g. while the pool was loading):
            // move on as soon as another kind is here, rather than holding the clash for a whole turn.
            const Sample* next = PickNext (rng);
            if (next != nullptr && next != playing && next->kind != theirs->kind)
                BeginCrossfade (next, rng);
        }
    }

    Deck& in = decks_[current_];
    Deck& out = decks_[1 - current_];

    const float* inL = in.sample != nullptr ? in.sample->Channel (0) : nullptr;
    const float* inR = in.sample != nullptr ? in.sample->Channel (1) : nullptr;
    const float* outSrcL = out.sample != nullptr ? out.sample->Channel (0) : nullptr;
    const float* outSrcR = out.sample != nullptr ? out.sample->Channel (1) : nullptr;

    const float coeff = gainTarget_ > gain_ ? gainAttackCoeff_ : gainReleaseCoeff_;
    const float levelStep = numFrames > 0 ? (levelTarget_ - level_) / static_cast<float> (numFrames) : 0.0f;

    for (int i = 0; i < numFrames; ++i)
    {
        gain_ = gainTarget_ + coeff * (gain_ - gainTarget_);
        level_ += levelStep;

        float gOut = 0.0f, gIn = 1.0f;
        if (fading_)
            EqualPowerGains (fadePos_, gOut, gIn);

        float l = 0.0f, r = 0.0f;

        if (inL != nullptr)
        {
            l += inL[in.position] * gIn;
            r += inR[in.position] * gIn;
            if (++in.position >= in.sample->numFrames)
                in.position = 0;
        }

        if (fading_ && outSrcL != nullptr)
        {
            l += outSrcL[out.position] * gOut;
            r += outSrcR[out.position] * gOut;
            if (++out.position >= out.sample->numFrames)
                out.position = 0;
        }

        const float g = gain_ * level_;
        outL[i] += l * g;
        outR[i] += r * g;

        if (fading_)
        {
            fadePos_ += fadeInc_;
            if (fadePos_ >= 1.0f)
            {
                fadePos_ = 1.0f;
                fading_ = false;
                Assign (out, nullptr, 0);
                outSrcL = outSrcR = nullptr;
            }
        }
    }

    level_ = levelTarget_;
    if (gain_ < 1.0e-9f)
        gain_ = 0.0f;

    // A loop is "played" once per time it is brought in, when it is first heard: in silence the
    // layers keep moving on, and a fresh (generated) loop must not be used up unheard.
    constexpr float kHeardGain = 0.2f, kHeardLevel = 0.01f;
    Deck& now = decks_[current_];
    if (now.sample != nullptr && ! now.heard && gain_ > kHeardGain && level_ > kHeardLevel)
    {
        ++now.sample->plays;
        now.heard = true;
    }

    samplesUntilChange_ -= numFrames;
}

void BedPlayer::StopAll() noexcept
{
    Assign (decks_[0], nullptr, 0);
    Assign (decks_[1], nullptr, 0);
    fading_ = false;
    fadePos_ = 1.0f;
}

} // namespace overgrow
