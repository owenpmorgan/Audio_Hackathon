#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "OvergrowEngine.h"
#include "EmbeddedSoundSource.h"
#include "FolderSoundSource.h"
#include "GeneratorSource.h"
#include "SampleLibrary.h"

#include <memory>

/**
    JUCE wrapper around overgrow::OvergrowEngine.

        out = dry guitar (untouched) + engine wet layer

    The wet layer (nature one-shots and field recordings, tune and whistle
    resonators, the pad, reverse swells, grains, the reverb and tape wear) is
    rendered entirely by the portable core. The dry guitar is never attenuated
    or processed.
*/
class OvergrowAudioProcessor : public juce::AudioProcessor
{
public:
    OvergrowAudioProcessor();
    ~OvergrowAudioProcessor() override;

    //==============================================================================
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    //==============================================================================
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Overgrow"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 8.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    //==============================================================================
    juce::AudioProcessorValueTreeState& getParameters() noexcept { return apvts; }
    const overgrow::EngineTelemetry& getTelemetry() const noexcept { return engine.Telemetry(); }

    /** Message thread. Points the folder source at a new root and reloads the pools.
        An empty File() means the starter kit built into the plugin. */
    void setSoundFolder (const juce::File& folder);
    juce::File getSoundFolder() const;
    bool isUsingStarterKit() const;
    /** Reloads the pools, and lets the generator start right away if it was waiting (e.g. for the model). */
    void reloadSounds();

    overgrow::GeneratorSource::Status getGeneratorStatus() const { return generatorSource->getStatus(); }

    juce::String getCurrentBedName() const;
    /** Name of the second bed layer's loop (empty if it is silent). */
    juce::String getSecondBedName() const;
    /** Name of a sample by id (e.g. the last wildlife call). */
    juce::String getSampleName (uint32_t id) const;
    int getFilesFound (overgrow::PoolId pool) const;
    juce::String getLoaderError() const;
    int getPoolCapacity (overgrow::PoolId pool) const;

    /** Message thread. Sets the sound knobs to a factory preset (see Parameters.h), as one host gesture per knob. */
    void applyPreset (int index);

    /** ~/Music/Overgrow/Sounds if it has sounds, else none (the starter kit). */
    static juce::File findDefaultSoundFolder();

    static constexpr int kMaxChunk = overgrow::OvergrowEngine::kMaxChunk;

private:
    void updateEngineParams() noexcept;

    juce::AudioProcessorValueTreeState apvts;

    overgrow::OvergrowEngine engine;
    std::shared_ptr<overgrow::EmbeddedSoundSource> starterSource;
    std::shared_ptr<overgrow::FolderSoundSource> folderSource;
    std::shared_ptr<overgrow::GeneratorSource> generatorSource;
    std::unique_ptr<overgrow::SampleLibrary> library;

    juce::AudioBuffer<float> scratch; // 0: mono guitar, 1-2: wet layer

    std::atomic<float>* pMacro = nullptr;
    std::atomic<float>* pBloom = nullptr;
    std::atomic<float>* pNature = nullptr;
    std::atomic<float>* pWildlife = nullptr;
    std::atomic<float>* pSwell = nullptr;
    std::atomic<float>* pGrains = nullptr;
    std::atomic<float>* pTune = nullptr;
    std::atomic<float>* pWhistles = nullptr;
    std::atomic<float>* pWear = nullptr;
    std::atomic<float>* pSpace = nullptr;
    std::atomic<float>* pSensitivity = nullptr;
    std::atomic<float>* pAttack = nullptr;
    std::atomic<float>* pRelease = nullptr;
    std::atomic<float>* pBedInterval = nullptr;
    std::atomic<float>* pCrossfade = nullptr;
    std::atomic<float>* pTextureLevel = nullptr;
    std::atomic<float>* pBody = nullptr;
    std::atomic<float>* pEqLowCut = nullptr;
    std::atomic<float>* pEqLow = nullptr;
    std::atomic<float>* pEqMid = nullptr;
    std::atomic<float>* pEqHigh = nullptr;
    std::atomic<float>* pGuitarSpace = nullptr;
    std::atomic<float>* pAiSounds = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (OvergrowAudioProcessor)
};
