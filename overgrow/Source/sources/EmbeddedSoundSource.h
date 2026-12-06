#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

#include "SoundSource.h"

#include <atomic>
#include <vector>

namespace overgrow
{

/**
    The starter kit: a few sounds compiled into the plugin (Resources/Starter),
    so Overgrow makes sound the moment it is loaded, before the generator has
    made anything. Files named "bed-*" go to the field recordings, everything
    else to the one-shots. They are stock sounds: fresh generated sounds are
    preferred over them and replace them first.
*/
class EmbeddedSoundSource : public SoundSource
{
public:
    struct Resource
    {
        const void* data = nullptr;
        size_t size = 0;
        juce::String filename;
    };

    explicit EmbeddedSoundSource (std::vector<Resource> resources);

    /** Any thread; takes effect at the next reload (the library's reset()). */
    void setEnabled (bool enabled) noexcept { enabled_.store (enabled); }
    bool isEnabled() const noexcept { return enabled_.load(); }

    int getNumSounds (PoolId pool) const noexcept;

    static PoolId poolFor (const juce::String& filename);
    static float pitchTag (const juce::String& filename);
    static juce::String displayName (const juce::String& filename);

    juce::String getName() const override { return "Starter kit"; }
    void reset() override;
    int service (SoundSink& sink, const PoolCapacities& capacities) override;

private:
    std::vector<Resource> resources_;
    std::vector<size_t> queue_;
    size_t next_ = 0;
    int delivered_[kNumPools] {};
    std::atomic<bool> enabled_ { true };
    juce::AudioFormatManager formats_;
    juce::Random random_;
};

} // namespace overgrow
