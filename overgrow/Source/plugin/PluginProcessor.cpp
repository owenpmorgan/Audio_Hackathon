#include "PluginProcessor.h"

#include "Parameters.h"
#include "PluginEditor.h"
#include "StarterData.h"

namespace
{
const juce::Identifier kSoundFolderProperty { "soundFolder" };

overgrow::SampleLibrary::Settings librarySettings()
{
    overgrow::SampleLibrary::Settings s;
    s.capacities.oneShots = 32;
    s.capacities.beds = 8;
    s.capacities.calls = 16;
    s.oneShotMaxSeconds = 6.0f;
    s.bedMaxSeconds = 45.0f;
    return s;
}
} // namespace

//==============================================================================
OvergrowAudioProcessor::OvergrowAudioProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "OvergrowState", overgrow::params::createLayout())
{
    using namespace overgrow::params;
    pMacro = apvts.getRawParameterValue (kOvergrow);
    pBloom = apvts.getRawParameterValue (kBloom);
    pNature = apvts.getRawParameterValue (kNature);
    pWildlife = apvts.getRawParameterValue (kWildlife);
    pSwell = apvts.getRawParameterValue (kSwell);
    pGrains = apvts.getRawParameterValue (kGrains);
    pTune = apvts.getRawParameterValue (kTune);
    pWhistles = apvts.getRawParameterValue (kWhistles);
    pWear = apvts.getRawParameterValue (kWear);
    pSpace = apvts.getRawParameterValue (kSpace);
    pSensitivity = apvts.getRawParameterValue (kSensitivity);
    pAttack = apvts.getRawParameterValue (kAttack);
    pRelease = apvts.getRawParameterValue (kRelease);
    pBedInterval = apvts.getRawParameterValue (kBedInterval);
    pCrossfade = apvts.getRawParameterValue (kCrossfade);
    pTextureLevel = apvts.getRawParameterValue (kTextureLevel);
    pGuitarSpace = apvts.getRawParameterValue (kGuitarSpace);
    pAiSounds = apvts.getRawParameterValue (kAiSounds);
    pBody = apvts.getRawParameterValue (kBody);
    pEqLowCut = apvts.getRawParameterValue (kEqLowCut);
    pEqLow = apvts.getRawParameterValue (kEqLow);
    pEqMid = apvts.getRawParameterValue (kEqMid);
    pEqHigh = apvts.getRawParameterValue (kEqHigh);

    const auto settings = librarySettings();
    engine.SetPoolCapacities (settings.capacities.oneShots, settings.capacities.beds, settings.capacities.calls);

    // Stock sounds: the starter kit inside the plugin, or a folder you chose.
    std::vector<overgrow::EmbeddedSoundSource::Resource> kit;
    for (int i = 0; i < StarterData::namedResourceListSize; ++i)
    {
        int size = 0;
        const char* name = StarterData::namedResourceList[i];
        if (const char* data = StarterData::getNamedResource (name, size))
            kit.push_back ({ data, static_cast<size_t> (size), StarterData::getNamedResourceOriginalFilename (name) });
    }
    starterSource = std::make_shared<overgrow::EmbeddedSoundSource> (std::move (kit));
    folderSource = std::make_shared<overgrow::FolderSoundSource>();
    const auto folder = findDefaultSoundFolder();
    folderSource->setRootFolder (folder);
    starterSource->setEnabled (folder == juce::File());

    // Fresh sounds: the local Stable Audio generator replaces stock and used-up sounds as you play.
    overgrow::GeneratorSource::Options generatorOptions;
    // Development / tests: OVERGROW_GENERATOR_ROOT=<folder>, OVERGROW_GENERATOR_BACKEND=fake
    if (const auto root = juce::SystemStats::getEnvironmentVariable ("OVERGROW_GENERATOR_ROOT", {}); root.isNotEmpty())
        generatorOptions.root = juce::File (root);
    generatorOptions.backend = juce::SystemStats::getEnvironmentVariable ("OVERGROW_GENERATOR_BACKEND", "stable-audio");
    generatorSource = std::make_shared<overgrow::GeneratorSource> (engine.Telemetry(), generatorOptions);
    // Switching AI Sounds off brings the stock sounds back (runs on the loader thread).
    generatorSource->onSwitchedOff = [this] { library->requestReload(); };

    library = std::make_unique<overgrow::SampleLibrary> (engine.Commands(), engine.Retired(), settings);
    library->addSource (starterSource);
    library->addSource (folderSource);
    library->addSource (generatorSource);
    library->start();
}

OvergrowAudioProcessor::~OvergrowAudioProcessor()
{
    // Order matters: stop the loader, then hand everything the engine still
    // owns back to the library for deletion, then destroy the library.
    library->stop();
    engine.ReleaseAll (&overgrow::SampleLibrary::releaseSample, library.get());
    library.reset();
}

//==============================================================================
void OvergrowAudioProcessor::prepareToPlay (double sampleRate, int)
{
    updateEngineParams();
    engine.Init (static_cast<float> (sampleRate));
    scratch.setSize (3, kMaxChunk, false, true, false);
    library->setTargetSampleRate (sampleRate);
}

void OvergrowAudioProcessor::releaseResources()
{
}

bool OvergrowAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& in = layouts.getMainInputChannelSet();
    const auto& out = layouts.getMainOutputChannelSet();

    const bool outOk = out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo();
    const bool inOk = in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo();
    return outOk && inOk && in.size() <= out.size();
}

void OvergrowAudioProcessor::updateEngineParams() noexcept
{
    overgrow::EngineParams p;
    p.macro = pMacro->load();
    p.bloomAmount = pBloom->load();
    p.natureAmount = pNature->load();
    p.wildlifeAmount = pWildlife->load();
    p.swellAmount = pSwell->load();
    p.grainAmount = pGrains->load();
    p.tuneAmount = pTune->load();
    p.whistleAmount = pWhistles->load();
    p.wearAmount = pWear->load();
    p.spaceAmount = pSpace->load();
    p.guitarSend = pGuitarSpace->load();
    p.thresholdDb = overgrow::params::sensitivityToThresholdDb (pSensitivity->load());
    p.attackMs = pAttack->load();
    p.releaseMs = pRelease->load();
    p.bedIntervalSec = pBedInterval->load();
    p.crossfadeSec = pCrossfade->load();
    p.textureGainDb = pTextureLevel->load();

    // Body choice index -> resonator body (the menu lists Kalimba first, Pure last).
    static constexpr overgrow::ResonatorBody kBodies[] = { overgrow::ResonatorBody::Kalimba, overgrow::ResonatorBody::Marimba,
                                                          overgrow::ResonatorBody::Glass, overgrow::ResonatorBody::Pure };
    p.tuneBody = kBodies[juce::jlimit (0, 3, juce::roundToInt (pBody->load()))];

    p.eqLowCutHz = pEqLowCut->load(); // its lowest setting (20 Hz, shown as "Off") leaves the lows alone
    p.eqLowDb = pEqLow->load();
    p.eqMidDb = pEqMid->load();
    p.eqHighDb = pEqHigh->load();
    engine.SetParams (p);
}

void OvergrowAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    const int numIn = getTotalNumInputChannels();
    const int numOut = getTotalNumOutputChannels();
    const int numFrames = buffer.getNumSamples();

    // Outputs without a matching input: mono guitar goes to both sides.
    for (int ch = numIn; ch < numOut; ++ch)
    {
        if (numIn > 0)
            buffer.copyFrom (ch, 0, buffer, 0, 0, numFrames);
        else
            buffer.clear (ch, 0, numFrames);
    }

    updateEngineParams();

    generatorSource->setEnabled (pAiSounds->load() > 0.5f);
    if (auto* playHead = getPlayHead())
        if (const auto position = playHead->getPosition())
            generatorSource->setHostPlaying (position->getIsPlaying());

    float* mono = scratch.getWritePointer (0);
    float* wetL = scratch.getWritePointer (1);
    float* wetR = scratch.getWritePointer (2);

    const float inputScale = numIn > 0 ? 1.0f / static_cast<float> (numIn) : 0.0f;

    for (int start = 0; start < numFrames; start += kMaxChunk)
    {
        const int n = juce::jmin (kMaxChunk, numFrames - start);

        // Mono guitar for the engine (analysis, bloom, swells, reverb send).
        if (numIn == 0)
        {
            juce::FloatVectorOperations::clear (mono, n);
        }
        else
        {
            juce::FloatVectorOperations::copy (mono, buffer.getReadPointer (0, start), n);
            for (int ch = 1; ch < numIn; ++ch)
                juce::FloatVectorOperations::add (mono, buffer.getReadPointer (ch, start), n);
            if (numIn > 1)
                juce::FloatVectorOperations::multiply (mono, inputScale, n);
        }

        engine.Process (mono, wetL, wetR, n);

        // Add on top of the untouched dry guitar.
        if (numOut > 1)
        {
            juce::FloatVectorOperations::add (buffer.getWritePointer (0, start), wetL, n);
            juce::FloatVectorOperations::add (buffer.getWritePointer (1, start), wetR, n);
        }
        else if (numOut == 1)
        {
            float* out = buffer.getWritePointer (0, start);
            for (int i = 0; i < n; ++i)
                out[i] += 0.5f * (wetL[i] + wetR[i]);
        }
    }
}

//==============================================================================
juce::AudioProcessorEditor* OvergrowAudioProcessor::createEditor()
{
    return new OvergrowAudioProcessorEditor (*this);
}

void OvergrowAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.setProperty (kSoundFolderProperty, isUsingStarterKit() ? juce::String() : getSoundFolder().getFullPathName(), nullptr);

    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void OvergrowAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    const auto xml = getXmlFromBinary (data, sizeInBytes);
    if (xml == nullptr || ! xml->hasTagName (apvts.state.getType()))
        return;

    const auto tree = juce::ValueTree::fromXml (*xml);
    const auto folderPath = tree.getProperty (kSoundFolderProperty).toString();
    apvts.replaceState (tree);

    if (folderPath.isNotEmpty() && juce::File::isAbsolutePath (folderPath))
    {
        const juce::File folder (folderPath);
        if (folder.isDirectory() && folder != getSoundFolder())
            setSoundFolder (folder);
    }
    else if (tree.hasProperty (kSoundFolderProperty) && folderPath.isEmpty() && ! isUsingStarterKit())
    {
        setSoundFolder ({}); // saved with the starter kit
    }
}

//==============================================================================
void OvergrowAudioProcessor::setSoundFolder (const juce::File& folder)
{
    const bool useFolder = folder != juce::File() && overgrow::FolderSoundSource::looksLikeSoundFolder (folder);
    folderSource->setRootFolder (useFolder ? folder : juce::File());
    starterSource->setEnabled (! useFolder);
    library->requestReload();
}

juce::File OvergrowAudioProcessor::getSoundFolder() const
{
    return folderSource->getRootFolder();
}

bool OvergrowAudioProcessor::isUsingStarterKit() const
{
    return starterSource->isEnabled();
}

void OvergrowAudioProcessor::reloadSounds()
{
    generatorSource->requestLaunch();
    library->requestReload();
}

juce::String OvergrowAudioProcessor::getCurrentBedName() const
{
    const auto id = engine.Telemetry().currentBedId.load (std::memory_order_relaxed);
    return id != 0 ? library->getSampleName (id) : juce::String();
}

juce::String OvergrowAudioProcessor::getSecondBedName() const
{
    const auto id = engine.Telemetry().secondBedId.load (std::memory_order_relaxed);
    return id != 0 ? library->getSampleName (id) : juce::String();
}

juce::String OvergrowAudioProcessor::getSampleName (uint32_t id) const
{
    return id != 0 ? library->getSampleName (id) : juce::String();
}

int OvergrowAudioProcessor::getFilesFound (overgrow::PoolId pool) const
{
    return folderSource->getNumFilesFound (pool);
}

juce::String OvergrowAudioProcessor::getLoaderError() const
{
    return library->getLastError();
}

int OvergrowAudioProcessor::getPoolCapacity (overgrow::PoolId pool) const
{
    return library->getSettings().capacities.forPool (pool);
}

void OvergrowAudioProcessor::applyPreset (int index)
{
    using namespace overgrow::params;
    const auto& list = presets();
    if (index < 0 || index >= static_cast<int> (list.size()))
        return;

    const Preset& preset = list[static_cast<size_t> (index)];
    const std::pair<const char*, float> values[] = {
        { kOvergrow, preset.overgrow }, { kBloom, preset.pad },     { kNature, preset.nature },
        { kSwell, preset.swells },      { kGrains, preset.grains }, { kWhistles, preset.whistles },
        { kTune, preset.tune },         { kWear, preset.wear },     { kSpace, preset.reverb },
        { kGuitarSpace, preset.guitarReverb }, { kWildlife, preset.wildlife },
    };

    for (const auto& [id, value] : values)
    {
        if (auto* param = apvts.getParameter (id))
        {
            param->beginChangeGesture();
            param->setValueNotifyingHost (param->convertTo0to1 (value));
            param->endChangeGesture();
        }
    }
}

juce::File OvergrowAudioProcessor::findDefaultSoundFolder()
{
    const auto music = juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("Overgrow/Sounds");
    return overgrow::FolderSoundSource::looksLikeSoundFolder (music) ? music : juce::File();
}

//==============================================================================
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new OvergrowAudioProcessor();
}
