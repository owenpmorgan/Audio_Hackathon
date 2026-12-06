#include "FolderSoundSource.h"

#include <algorithm>

namespace overgrow
{
namespace
{
bool isAudioFile (const juce::File& f)
{
    const auto ext = f.getFileExtension().toLowerCase();
    return ext == ".wav" || ext == ".wave" || ext == ".aif" || ext == ".aiff" || ext == ".flac";
}

juce::String normalisedFolderName (const juce::File& dir)
{
    return dir.getFileName().toLowerCase().removeCharacters ("_- ");
}
} // namespace

FolderSoundSource::FolderSoundSource()
    : FolderSoundSource (Options {})
{
}

FolderSoundSource::FolderSoundSource (Options options)
    : options_ (options)
{
    formats_.registerBasicFormats();
}

void FolderSoundSource::setRootFolder (const juce::File& root)
{
    const std::lock_guard<std::mutex> lock (rootMutex_);
    root_ = root;
}

juce::File FolderSoundSource::getRootFolder() const
{
    const std::lock_guard<std::mutex> lock (rootMutex_);
    return root_;
}

juce::File FolderSoundSource::findPoolFolder (const juce::File& root, PoolId pool)
{
    if (! root.isDirectory())
        return {};

    for (const auto& dir : root.findChildFiles (juce::File::findDirectories, false))
    {
        const auto name = normalisedFolderName (dir);
        const bool match = pool == PoolId::OneShots ? (name == "oneshots" || name == "oneshot" || name == "hits")
                         : pool == PoolId::Beds  ? (name == "beds" || name == "bed")
                                                 : (name == "calls" || name == "call" || name == "birds" || name == "wildlife");
        if (match)
            return dir;
    }
    return {};
}

bool FolderSoundSource::looksLikeSoundFolder (const juce::File& root)
{
    return findPoolFolder (root, PoolId::OneShots).isDirectory() || findPoolFolder (root, PoolId::Beds).isDirectory()
        || findPoolFolder (root, PoolId::Calls).isDirectory();
}

void FolderSoundSource::reset()
{
    needsScan_ = true;
}

void FolderSoundSource::scan (const PoolCapacities& capacities)
{
    const auto root = getRootFolder();

    for (int p = 0; p < kNumPools; ++p)
    {
        const auto pool = static_cast<PoolId> (p);
        auto& pf = pools_[p];
        pf = {};

        const auto dir = findPoolFolder (root, pool);
        if (dir.isDirectory())
        {
            for (const auto& entry : juce::RangedDirectoryIterator (dir, true, "*", juce::File::findFiles,
                                                                    juce::File::FollowSymlinks::noCycles))
            {
                const auto file = entry.getFile();
                if (entry.isHidden() || file.getFileName().startsWithChar ('.') || ! isAudioFile (file))
                    continue;
                pf.files.push_back (file);
            }
        }

        // Fisher-Yates shuffle so every reload starts with a different selection.
        for (size_t i = pf.files.size(); i > 1; --i)
            std::swap (pf.files[i - 1], pf.files[static_cast<size_t> (random_.nextInt (static_cast<int> (i)))]);

        pf.initialRemaining = std::min (capacities.forPool (pool), static_cast<int> (pf.files.size()));
        found_[p].store (static_cast<int> (pf.files.size()));
    }

    nextInitialPool_ = static_cast<int> (PoolId::Beds);
    nextRotateMs_ = juce::Time::getMillisecondCounterHiRes() + options_.rotateSeconds * 1000.0;
}

int FolderSoundSource::service (SoundSink& sink, const PoolCapacities& capacities)
{
    if (needsScan_)
    {
        needsScan_ = false;
        scan (capacities);
    }

    // Initial fill, alternating pools so a bed is ready early.
    for (int attempt = 0; attempt < kNumPools; ++attempt)
    {
        const int p = nextInitialPool_;
        nextInitialPool_ = (nextInitialPool_ + 1) % kNumPools;

        if (pools_[p].initialRemaining > 0)
        {
            --pools_[p].initialRemaining;
            deliverNext (sink, static_cast<PoolId> (p));
            return 0;
        }
    }

    // Rotation: keep large folders evolving.
    const double now = juce::Time::getMillisecondCounterHiRes();
    if (now >= nextRotateMs_)
    {
        for (int p = 0; p < kNumPools; ++p)
            if (static_cast<int> (pools_[p].files.size()) > capacities.forPool (static_cast<PoolId> (p)))
                deliverNext (sink, static_cast<PoolId> (p));

        nextRotateMs_ = now + options_.rotateSeconds * 1000.0;
    }

    return static_cast<int> (juce::jlimit (10.0, 1000.0, nextRotateMs_ - now));
}

void FolderSoundSource::deliverNext (SoundSink& sink, PoolId pool)
{
    auto& pf = pools_[static_cast<int> (pool)];
    const size_t count = pf.files.size();

    for (size_t attempt = 0; attempt < std::min<size_t> (3, count); ++attempt)
    {
        if (pf.next >= count)
        {
            pf.next = 0;
            for (size_t i = count; i > 1; --i)
                std::swap (pf.files[i - 1], pf.files[static_cast<size_t> (random_.nextInt (static_cast<int> (i)))]);
        }

        const auto file = pf.files[pf.next++];
        DecodedSound sound;
        if (decode (file, pool, sound))
        {
            sink.submit (std::move (sound));
            return;
        }
    }
}

bool FolderSoundSource::decode (const juce::File& file, PoolId pool, DecodedSound& out)
{
    std::unique_ptr<juce::AudioFormatReader> reader (formats_.createReaderFor (file));
    if (reader == nullptr || reader->sampleRate <= 0.0 || reader->lengthInSamples <= 0 || reader->numChannels == 0)
        return false;

    const double maxReadSeconds = pool == PoolId::Beds ? options_.maxReadSecondsBed : options_.maxReadSecondsOneShot;
    const auto maxFrames = static_cast<juce::int64> (maxReadSeconds * reader->sampleRate);

    juce::int64 start = 0;
    juce::int64 frames = reader->lengthInSamples;
    if (frames > maxFrames)
    {
        if (pool == PoolId::Beds) // long ambience: take a random window
            start = static_cast<juce::int64> (random_.nextDouble() * static_cast<double> (frames - maxFrames));
        frames = maxFrames;
    }

    const int numChannels = juce::jlimit (1, 2, static_cast<int> (reader->numChannels));
    out.audio.setSize (numChannels, static_cast<int> (frames));
    if (! reader->read (&out.audio, 0, static_cast<int> (frames), start, true, numChannels > 1))
        return false;

    out.pool = pool;
    out.name = file.getFileNameWithoutExtension();
    out.sampleRate = reader->sampleRate;
    return true;
}

} // namespace overgrow
