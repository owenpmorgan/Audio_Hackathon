#include "EmbeddedSoundSource.h"

namespace overgrow
{

EmbeddedSoundSource::EmbeddedSoundSource (std::vector<Resource> resources)
    : resources_ (std::move (resources))
{
    formats_.registerBasicFormats();
}

PoolId EmbeddedSoundSource::poolFor (const juce::String& filename)
{
    if (filename.startsWithIgnoreCase ("bed"))
        return PoolId::Beds;
    return filename.startsWithIgnoreCase ("call") ? PoolId::Calls : PoolId::OneShots;
}

float EmbeddedSoundSource::pitchTag (const juce::String& filename)
{
    // "call-03-robin-singing-pitch-2840.m4a": the kit script stores the measured pitch in the name.
    if (! filename.containsIgnoreCase ("-pitch-"))
        return 0.0f;
    return juce::jmax (0.0f, filename.fromLastOccurrenceOf ("-pitch-", false, true).upToFirstOccurrenceOf (".", false, false).getFloatValue());
}

juce::String EmbeddedSoundSource::displayName (const juce::String& filename)
{
    auto name = filename.upToLastOccurrenceOf (".", false, false).upToLastOccurrenceOf ("-pitch-", false, true);
    for (const char* prefix : { "bed-", "bed_", "oneshot-", "oneshot_", "call-", "call_" })
        if (name.startsWithIgnoreCase (prefix))
            name = name.substring (static_cast<int> (std::strlen (prefix)));
    if (name.initialSectionContainingOnly ("0123456789").isNotEmpty() && name.containsChar ('-'))
        name = name.fromFirstOccurrenceOf ("-", false, false); // the kit's running number
    return name.replaceCharacter ('-', ' ').replaceCharacter ('_', ' ').trim();
}

int EmbeddedSoundSource::getNumSounds (PoolId pool) const noexcept
{
    int n = 0;
    for (const auto& r : resources_)
        n += poolFor (r.filename) == pool ? 1 : 0;
    return n;
}

void EmbeddedSoundSource::reset()
{
    // Beds first (a field recording is what you notice first), then calls, then hits; each pool shuffled.
    queue_.clear();
    std::vector<size_t> beds, calls, shots;
    for (size_t i = 0; i < resources_.size(); ++i)
    {
        const PoolId pool = poolFor (resources_[i].filename);
        (pool == PoolId::Beds ? beds : (pool == PoolId::Calls ? calls : shots)).push_back (i);
    }
    for (auto* list : { &beds, &calls, &shots })
    {
        for (size_t i = list->size(); i > 1; --i)
            std::swap ((*list)[i - 1], (*list)[static_cast<size_t> (random_.nextInt (static_cast<int> (i)))]);
        queue_.insert (queue_.end(), list->begin(), list->end());
    }
    next_ = 0;
    for (auto& d : delivered_)
        d = 0;
}

int EmbeddedSoundSource::service (SoundSink& sink, const PoolCapacities& capacities)
{
    if (! enabled_.load())
        return 1000;

    while (next_ < queue_.size())
    {
        const auto& r = resources_[queue_[next_++]];
        const PoolId pool = poolFor (r.filename);
        if (delivered_[static_cast<int> (pool)] >= capacities.forPool (pool))
            continue;

        std::unique_ptr<juce::AudioFormatReader> reader (
            formats_.createReaderFor (std::make_unique<juce::MemoryInputStream> (r.data, r.size, false)));
        if (reader == nullptr || reader->sampleRate <= 0.0 || reader->lengthInSamples <= 0)
            continue;

        DecodedSound sound;
        const int channels = juce::jlimit (1, 2, static_cast<int> (reader->numChannels));
        const auto frames = static_cast<int> (std::min<juce::int64> (reader->lengthInSamples, static_cast<juce::int64> (60.0 * reader->sampleRate)));
        sound.audio.setSize (channels, frames);
        if (! reader->read (&sound.audio, 0, frames, 0, true, channels > 1))
            continue;
        sound.pool = pool;
        sound.sampleRate = reader->sampleRate;
        sound.name = "Starter: " + displayName (r.filename);
        sound.playBudget = 0; // stock
        sound.pitchHz = pitchTag (r.filename);
        sink.submit (std::move (sound));
        ++delivered_[static_cast<int> (pool)];
        return 0;
    }
    return 1000;
}

} // namespace overgrow
