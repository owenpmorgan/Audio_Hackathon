#include "OneShotPool.h"

#include "KeyEstimator.h"

namespace overgrow
{

void OneShotPool::Init (float sampleRate) noexcept
{
    StopAll();
    sampleRate_ = sampleRate > 0.0f ? sampleRate : 48000.0f;
    stealFadeStep_ = 1.0f / (0.015f * sampleRate_); // 15 ms fade when stealing
    last_ = nullptr;
    paletteCount_ = 0;
    for (auto& r : recent_)
        r = nullptr;
}

bool OneShotPool::RecentlyPlayed (const Sample* sample) const noexcept
{
    // History as long as the palette allows: with 4 sounds in play, none repeats within 4 hits.
    const int depth = paletteCount_ - 1 < kMaxHistory ? paletteCount_ - 1 : kMaxHistory;
    for (int k = 1; k <= depth; ++k)
        if (recent_[(recentNext_ - k + kMaxHistory) % kMaxHistory] == sample)
            return true;
    return false;
}

void OneShotPool::SetPaletteSize (int size) noexcept
{
    paletteSize_ = size < 0 ? 0 : (size > kMaxPalette ? kMaxPalette : size);
    if (paletteCount_ > paletteSize_)
        paletteCount_ = paletteSize_;
}

bool OneShotPool::InPalette (const Sample* sample) const noexcept
{
    for (int i = 0; i < paletteCount_; ++i)
        if (palette_[i] == sample)
            return true;
    return false;
}

void OneShotPool::PrunePalette() noexcept
{
    // Drop entries that left the pool (the loader replaces sounds in the background), and
    // entries that are used up when the pool has something less worn to put in their place.
    bool fresherOutside = false;
    for (int i = 0; i < pool_.Size() && ! fresherOutside; ++i)
    {
        const Sample* s = pool_.At (i);
        fresherOutside = ! s->IsSpent() && ! InPalette (s);
    }

    int kept = 0;
    for (int i = 0; i < paletteCount_; ++i)
        if (pool_.Contains (palette_[i]) && ! (fresherOutside && palette_[i]->IsSpent()))
            palette_[kept++] = palette_[i];
    paletteCount_ = kept;
}

void OneShotPool::RotatePalette (Rng& rng) noexcept
{
    PrunePalette();
    if (paletteCount_ == 0 || pool_.Size() <= paletteCount_)
        return;

    // Swap the most worn palette entry for the freshest sound not in the palette.
    Sample* candidate = pool_.PickFreshest (rng, palette_, paletteCount_);
    if (candidate == nullptr || InPalette (candidate))
        return;
    int stalest = 0;
    for (int i = 1; i < paletteCount_; ++i)
    {
        const Sample* a = palette_[i];
        const Sample* b = palette_[stalest];
        if (a->Staleness() > b->Staleness() || (a->Staleness() == b->Staleness() && a->plays > b->plays))
            stalest = i;
    }
    palette_[stalest] = candidate;
}

const Sample* OneShotPool::PickSample (Rng& rng) noexcept
{
    if (paletteSize_ <= 0)
    {
        const Sample* avoid[1] = { last_ };
        return pool_.PickFreshest (rng, avoid, 1);
    }

    PrunePalette();

    const int wanted = pool_.Size() < paletteSize_ ? pool_.Size() : paletteSize_;
    while (paletteCount_ < wanted)
    {
        Sample* candidate = pool_.PickFreshest (rng, palette_, paletteCount_);
        if (candidate == nullptr || InPalette (candidate))
            break;
        palette_[paletteCount_++] = candidate;
    }

    if (paletteCount_ == 0)
        return nullptr;

    // Random among the freshest palette entries (fresh before stock before spent) that
    // were not among the last few played, when there is a choice.
    bool anyNotRecent = false;
    for (int i = 0; i < paletteCount_ && ! anyNotRecent; ++i)
        anyNotRecent = ! RecentlyPlayed (palette_[i]);

    int best = 3;
    for (int i = 0; i < paletteCount_; ++i)
        if (! (anyNotRecent && RecentlyPlayed (palette_[i])))
            best = palette_[i]->Staleness() < best ? palette_[i]->Staleness() : best;
    int choices[kMaxPalette];
    int numChoices = 0;
    for (int i = 0; i < paletteCount_; ++i)
        if (palette_[i]->Staleness() == best && ! (anyNotRecent && RecentlyPlayed (palette_[i])))
            choices[numChoices++] = i;
    if (numChoices == 0)
        return nullptr;

    auto index = static_cast<int> (rng.NextInt (static_cast<uint32_t> (numChoices)));
    if (numChoices > 1 && palette_[choices[index]] == last_)
        index = (index + 1 + static_cast<int> (rng.NextInt (static_cast<uint32_t> (numChoices - 1)))) % numChoices;
    return palette_[choices[index]];
}

void OneShotPool::SetVariation (float panSpread, float rateSpread) noexcept
{
    panSpread_ = Clamp01 (panSpread);
    rateSpread_ = Clamp (rateSpread, 0.0f, 0.5f);
}

bool OneShotPool::Trigger (float gain, Rng& rng, float distance) noexcept
{
    const Sample* sample = PickSample (rng);
    if (sample == nullptr)
        return false;

    Voice* freeVoice = nullptr;
    Voice* oldestActive = nullptr;
    Voice* quietestFading = nullptr;
    int active = 0;

    for (auto& v : voices_)
    {
        if (v.sample == nullptr)
        {
            if (freeVoice == nullptr)
                freeVoice = &v;
        }
        else if (v.fadeStep >= 0.0f)
        {
            ++active;
            if (oldestActive == nullptr || v.order < oldestActive->order)
                oldestActive = &v;
        }
        else if (quietestFading == nullptr || v.fade < quietestFading->fade)
        {
            quietestFading = &v;
        }
    }

    if (active >= kMaxActive && oldestActive != nullptr)
        oldestActive->fadeStep = -stealFadeStep_;

    if (freeVoice == nullptr)
    {
        // Every slot busy: hard-reuse the voice that is closest to silence.
        Voice* victim = quietestFading != nullptr ? quietestFading : oldestActive;
        if (victim == nullptr)
            return false;
        EndVoice (*victim);
        freeVoice = victim;
    }

    StartVoice (*freeVoice, sample, gain, distance, rng);
    last_ = sample;
    recent_[recentNext_] = sample;
    recentNext_ = (recentNext_ + 1) % kMaxHistory;
    return true;
}

void OneShotPool::StartVoice (Voice& voice, const Sample* sample, float gain, float distance, Rng& rng) noexcept
{
    ++sample->playRefs;
    ++sample->plays;
    voice.sample = sample;
    voice.position = 0.0;
    const float spread = rng.NextBipolar() * rateSpread_;
    // A tonal sound lands on a note of the key (no random detune on top of that).
    const float tuning = KeyEstimator::TuningRatio (sample->pitchHz, keyRoot_, keyMinor_);
    voice.rate = static_cast<double> (sample->pitchHz > 0.0f && keyRoot_ >= 0 ? tuning : 1.0f + spread);
    voice.far = Clamp01 (distance);
    voice.fade = 1.0f;
    voice.fadeStep = 0.0f;
    voice.order = ++counter_;

    const float pan = rng.NextBipolar() * panSpread_; // -1 .. 1
    lastPan_ = pan;

    if (sample->numChannels == 1)
    {
        // Equal-power pan for mono material.
        const float angle = (pan + 1.0f) * 0.5f * kHalfPi;
        voice.gainL = gain * SinQuarter (kHalfPi - angle);
        voice.gainR = gain * SinQuarter (angle);
    }
    else
    {
        // Balance for stereo material.
        voice.gainL = gain * (pan > 0.0f ? 1.0f - pan : 1.0f);
        voice.gainR = gain * (pan < 0.0f ? 1.0f + pan : 1.0f);
    }
}

void OneShotPool::EndVoice (Voice& voice) noexcept
{
    if (voice.sample != nullptr)
        --voice.sample->playRefs;
    voice.sample = nullptr;
}

void OneShotPool::Process (float* outL, float* outR, int numFrames, float* farL, float* farR) noexcept
{
    for (auto& v : voices_)
    {
        if (v.sample == nullptr)
            continue;

        const Sample& s = *v.sample;
        const float* srcL = s.Channel (0);
        const float* srcR = s.Channel (1);
        const double lastIndex = static_cast<double> (s.numFrames) - 1.0;

        // Near and far parts of the voice (all near when there are no far outputs).
        const bool split = farL != nullptr && farR != nullptr && v.far > 0.0f;
        float* nearOutL = outL;
        float* nearOutR = outR;
        const float nearShare = split ? 1.0f - v.far : 1.0f;
        const float farShare = split ? v.far : 0.0f;

        for (int i = 0; i < numFrames; ++i)
        {
            if (v.position >= lastIndex)
            {
                EndVoice (v);
                break;
            }

            const auto idx = static_cast<uint32_t> (v.position);
            const auto frac = static_cast<float> (v.position - static_cast<double> (idx));

            const float l = (srcL[idx] + frac * (srcL[idx + 1] - srcL[idx])) * v.gainL * v.fade;
            const float r = (srcR[idx] + frac * (srcR[idx + 1] - srcR[idx])) * v.gainR * v.fade;

            nearOutL[i] += l * nearShare;
            nearOutR[i] += r * nearShare;
            if (split)
            {
                farL[i] += l * farShare;
                farR[i] += r * farShare;
            }

            v.position += v.rate;

            if (v.fadeStep < 0.0f)
            {
                v.fade += v.fadeStep;
                if (v.fade <= 0.0f)
                {
                    EndVoice (v);
                    break;
                }
            }
        }
    }
}

void OneShotPool::StopAll() noexcept
{
    for (auto& v : voices_)
        EndVoice (v);
}

int OneShotPool::ActiveVoices() const noexcept
{
    int n = 0;
    for (const auto& v : voices_)
        if (v.sample != nullptr)
            ++n;
    return n;
}

} // namespace overgrow
