#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

#include "SoundSource.h"

#include <atomic>
#include <mutex>
#include <vector>

namespace overgrow
{

/**
    Loads WAV/AIFF files from a sound folder laid out as

        <root>/oneshots/...   (any depth, symlinks followed)
        <root>/beds/...

    On reset() it rescans, shuffles, and delivers enough files to fill each
    pool. If a folder holds more files than its pool, one new file per pool is
    rotated in every `rotateSeconds`, so large libraries keep evolving without
    loading everything into memory.
*/
class FolderSoundSource : public SoundSource
{
public:
    struct Options
    {
        double rotateSeconds = 20.0;
        double maxReadSecondsOneShot = 10.0; // decode at most this much of a one-shot file
        double maxReadSecondsBed = 50.0;     // longer bed files: a random window of this length
    };

    FolderSoundSource();
    explicit FolderSoundSource (Options options);

    /** Any thread. Takes effect on the next reset() (the library triggers one). */
    void setRootFolder (const juce::File& root);
    juce::File getRootFolder() const;

    /** Files found by the last scan. */
    int getNumFilesFound (PoolId pool) const noexcept { return found_[static_cast<int> (pool)].load(); }

    juce::String getName() const override { return "Folder"; }
    void reset() override;
    int service (SoundSink& sink, const PoolCapacities& capacities) override;

    /** <root>/oneshots or <root>/beds (a few spelling variants accepted). */
    static juce::File findPoolFolder (const juce::File& root, PoolId pool);

    /** True if `root` has at least one of the pool folders. */
    static bool looksLikeSoundFolder (const juce::File& root);

private:
    struct PoolFiles
    {
        std::vector<juce::File> files;
        size_t next = 0;
        int initialRemaining = 0;
    };

    void scan (const PoolCapacities& capacities);
    void deliverNext (SoundSink& sink, PoolId pool);
    bool decode (const juce::File& file, PoolId pool, DecodedSound& out);

    Options options_;
    juce::AudioFormatManager formats_;
    juce::Random random_;

    mutable std::mutex rootMutex_;
    juce::File root_;

    bool needsScan_ = true;
    PoolFiles pools_[kNumPools];
    double nextRotateMs_ = 0.0;
    int nextInitialPool_ = static_cast<int> (PoolId::Beds); // start the bed first
    std::atomic<int> found_[kNumPools] {};
};

} // namespace overgrow
