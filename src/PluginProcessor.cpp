#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "params/ParameterIds.h"
#include "params/ParameterLayout.h"

#include <BinaryData.h>

#include <cmath>

//==============================================================================
namespace
{
    // The small, Overture-specific config surface PresetManager needs (see
    // src/presets/PresetManager.h's class docs) - everything else about the
    // preset system is fully generic and portable across the Basilica Audio
    // suite (see docs/preset-system-notes.md, copied from the Nave pilot).
    basilica::presets::PresetManagerConfig makePresetManagerConfig()
    {
        // JucePlugin_CFBundleIdentifier expands to a raw (unquoted) token
        // sequence, not a string literal - JUCE_STRINGIFY() is the
        // documented way to turn it into one. Always
        // "com.yvesvogl.overture" here (BUNDLE_ID in CMakeLists.txt),
        // matching the "plugin" field baked into every
        // presets/factory/*.json file.
        basilica::presets::PresetManagerConfig config;
        config.pluginId = JUCE_STRINGIFY (JucePlugin_CFBundleIdentifier);
        config.pluginName = JucePlugin_Name;
        config.manufacturerName = "Basilica Audio";
        // Presets saved before the suite adopted its trading name still live
        // under the old folder. PresetManager copies them across on first
        // construction - copies, never moves, so an older build still finds
        // its own. See docs/branding.md.
        config.legacyManufacturerName = "Yves Vogl";
        config.pluginVersion = JucePlugin_VersionString;
        // userPresetsDirectoryOverrideForTests intentionally left
        // default-constructed (empty) - production instances always use the
        // real platform-standard preset location (see PresetManager.h).
        return config;
    }

    // BinaryData symbol names are derived from the presets/factory/*.json
    // file names passed to juce_add_binary_data() in CMakeLists.txt (dots
    // become underscores) - this list must stay in sync with that SOURCES
    // list. Order here only affects factory-preset iteration order before
    // getAllPresets() re-sorts alphabetically, so it isn't otherwise
    // significant.
    std::vector<basilica::presets::FactoryPresetAsset> makeFactoryPresetAssets()
    {
        return {
            { BinaryData::default_json, BinaryData::default_jsonSize },
            { BinaryData::classicBoost_json, BinaryData::classicBoost_jsonSize },
            { BinaryData::cleanPush_json, BinaryData::cleanPush_jsonSize },
            { BinaryData::dropTuneTight_json, BinaryData::dropTuneTight_jsonSize },
            { BinaryData::smoothPush_json, BinaryData::smoothPush_jsonSize },
            { BinaryData::ownDistortion_json, BinaryData::ownDistortion_jsonSize },
            { BinaryData::fuzzAdjacentLead_json, BinaryData::fuzzAdjacentLead_jsonSize },
            { BinaryData::parallelGrit_json, BinaryData::parallelGrit_jsonSize },
            { BinaryData::deFizzCleanup_json, BinaryData::deFizzCleanup_jsonSize },
            { BinaryData::tightRhythmGate_json, BinaryData::tightRhythmGate_jsonSize },
            { BinaryData::circuitDrive_json, BinaryData::circuitDrive_jsonSize },
        };
    }
}

namespace
{
    // The v0.3.0 parameter push shared by prepareToPlay() and processBlock().
    // Kept in one place so the engine can never be prepared with one set of
    // modes and then processed with another (the Feedback voicing and the
    // gate both carry state that is seeded at prepare time).
    // A damaged preset or host can put NaN into a choice parameter, and
    // casting NaN to int is undefined behaviour.
    // Bite Tilt before stateSchema 4: the cut side applied 1 dB of shelf gain per
    // percent and the boost side 0.12 dB per percent. Now both sides are 0.15 dB
    // per percent. A saved value keeps the shelf gain it had (equal gain at the
    // 3 kHz corner's asymptote), clamped to the new range, so -6 % old (6 dB)
    // becomes -40 %, and anything beyond -15 % old becomes -100 %.
    float migrateLegacyBiteTilt (float legacyPercent)
    {
        const auto legacyShelfDb = legacyPercent < 0.0f ? legacyPercent : legacyPercent * 0.12f;
        return juce::jlimit (-100.0f, 100.0f, legacyShelfDb / OvertureEngine::getBiteTiltMaxDb() * 100.0f);
    }

    int choiceIndex (float value, int maxIndex, int fallback = 0) noexcept
    {
        return std::isfinite (value) ? static_cast<int> (juce::jlimit (0.0f, static_cast<float> (maxIndex), value))
                                     : fallback;
    }

    void pushV3Parameters (OvertureEngine& engine,
                           float gateOn,
                           float thresholdDb,
                           float releaseChoice,
                           float kneeResponse,
                           float clipQuality,
                           float toneStage)
    {
        engine.setGateEnabled (gateOn >= 0.5f);
        engine.setGateThresholdDb (thresholdDb);
        engine.setGateReleaseMode (static_cast<basilica::dsp::NoiseGate::ReleaseMode> (
            choiceIndex (releaseChoice, 2)));
        engine.setKneeResponseMode (static_cast<KneeResponseMode> (choiceIndex (kneeResponse, 1)));
        engine.setClipQualityMode (static_cast<ClipQualityMode> (choiceIndex (clipQuality, 1)));
        engine.setToneStageOpen (choiceIndex (toneStage, 1) == 1);
    }
}

//==============================================================================
OvertureAudioProcessor::OvertureAudioProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMETERS", createParameterLayout()),
      presetManager (apvts, makePresetManagerConfig(), makeFactoryPresetAssets())
{
    tightHz = apvts.getRawParameterValue (ParamIDs::tight);
    driveDb = apvts.getRawParameterValue (ParamIDs::drive);
    biteAmountPercent = apvts.getRawParameterValue (ParamIDs::biteAmount);
    kneeSoftenPercent = apvts.getRawParameterValue (ParamIDs::kneeSoften);
    asymmetryAmountPercent = apvts.getRawParameterValue (ParamIDs::asymmetryAmount);
    biteTiltPercent = apvts.getRawParameterValue (ParamIDs::biteTilt);
    levelDb = apvts.getRawParameterValue (ParamIDs::level);
    mixPercent = apvts.getRawParameterValue (ParamIDs::mix);
    bypassFlag = apvts.getRawParameterValue (ParamIDs::bypass);
    voicingChoice = apvts.getRawParameterValue (ParamIDs::voicing);
    oversamplingChoice = apvts.getRawParameterValue (ParamIDs::oversampling);
    gateFlag = apvts.getRawParameterValue (ParamIDs::gate);
    gateThresholdDb = apvts.getRawParameterValue (ParamIDs::gateThreshold);
    gateReleaseChoice = apvts.getRawParameterValue (ParamIDs::gateRelease);
    kneeResponseChoice = apvts.getRawParameterValue (ParamIDs::kneeResponse);
    clipQualityChoice = apvts.getRawParameterValue (ParamIDs::clipQuality);
    toneStageChoice = apvts.getRawParameterValue (ParamIDs::toneStage);

    jassert (tightHz != nullptr);
    jassert (driveDb != nullptr);
    jassert (biteAmountPercent != nullptr);
    jassert (kneeSoftenPercent != nullptr);
    jassert (asymmetryAmountPercent != nullptr);
    jassert (biteTiltPercent != nullptr);
    jassert (levelDb != nullptr);
    jassert (mixPercent != nullptr);
    jassert (bypassFlag != nullptr);
    jassert (voicingChoice != nullptr);
    jassert (oversamplingChoice != nullptr);
    jassert (gateFlag != nullptr);
    jassert (gateThresholdDb != nullptr);
    jassert (gateReleaseChoice != nullptr);
    jassert (kneeResponseChoice != nullptr);
    jassert (clipQualityChoice != nullptr);
    jassert (toneStageChoice != nullptr);

    // M2 default resolution: user "Default" preset > factory "Default"
    // preset (there isn't one here - see docs/presets.md) > the
    // ParameterLayout defaults apvts was just constructed with above (see
    // PresetManager::applyStartupDefault()'s docs).
    presetManager.applyStartupDefault();
}

OvertureAudioProcessor::~OvertureAudioProcessor() = default;

//==============================================================================
juce::AudioProcessorValueTreeState::ParameterLayout OvertureAudioProcessor::createParameterLayout()
{
    return tbst::createParameterLayout();
}

//==============================================================================
const juce::String OvertureAudioProcessor::getName() const
{
    return JucePlugin_Name;
}

bool OvertureAudioProcessor::acceptsMidi() const
{
    return false;
}

bool OvertureAudioProcessor::producesMidi() const
{
    return false;
}

bool OvertureAudioProcessor::isMidiEffect() const
{
    return false;
}

double OvertureAudioProcessor::getTailLengthSeconds() const
{
    return 0.0;
}

int OvertureAudioProcessor::getNumPrograms()
{
    return 1;
}

int OvertureAudioProcessor::getCurrentProgram()
{
    return 0;
}

void OvertureAudioProcessor::setCurrentProgram (int)
{
}

const juce::String OvertureAudioProcessor::getProgramName (int)
{
    return {};
}

void OvertureAudioProcessor::changeProgramName (int, const juce::String&)
{
}

//==============================================================================
void OvertureAudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    juce::dsp::ProcessSpec spec;
    spec.sampleRate = sampleRate;
    spec.maximumBlockSize = static_cast<juce::uint32> (samplesPerBlock);
    spec.numChannels = static_cast<juce::uint32> (getTotalNumOutputChannels());

    // Seed the engine's parameters from the current APVTS state before
    // prepare() primes the filter coefficients, so the very first block
    // after prepareToPlay() already reflects the host/session's actual
    // parameter values rather than the engine's built-in defaults.
    engine.setTightFrequencyHz (tightHz->load (std::memory_order_relaxed));
    engine.setDriveDb (driveDb->load (std::memory_order_relaxed));
    engine.setBiteAmountPercent (biteAmountPercent->load (std::memory_order_relaxed));
    engine.setKneeSoftenPercent (kneeSoftenPercent->load (std::memory_order_relaxed));
    engine.setAsymmetryAmountPercent (asymmetryAmountPercent->load (std::memory_order_relaxed));
    engine.setBiteTiltPercent (biteTiltPercent->load (std::memory_order_relaxed));
    engine.setLevelDb (levelDb->load (std::memory_order_relaxed));
    engine.setMixProportion (mixPercent->load (std::memory_order_relaxed) * 0.01f);
    engine.setClipperVoicing (static_cast<ClipperVoicing> (choiceIndex (voicingChoice->load (std::memory_order_relaxed), 3)));
    engine.setVoicingLevelMatch (! legacyVoicingLevels.load (std::memory_order_relaxed));

    pushV3Parameters (engine,
                      gateFlag->load (std::memory_order_relaxed),
                      gateThresholdDb->load (std::memory_order_relaxed),
                      gateReleaseChoice->load (std::memory_order_relaxed),
                      kneeResponseChoice->load (std::memory_order_relaxed),
                      clipQualityChoice->load (std::memory_order_relaxed),
                      toneStageChoice->load (std::memory_order_relaxed));

    // Oversampling factor: reconstructing the internal juce::dsp::Oversampling
    // instance allocates, so it is only ever (re)constructed here, inside
    // engine.prepare() below - never from processBlock(). This means a
    // mid-stream change to the Oversampling parameter only takes effect the
    // next time the host calls prepareToPlay() (transport stop/start,
    // sample-rate change, etc.), not instantaneously - documented in
    // docs/manual.md.
    const auto oversamplingChoiceIndex = choiceIndex (oversamplingChoice->load (std::memory_order_relaxed), 2, 1);
    engine.setOversamplingFactorPow2 (oversamplingChoiceIndex + 1); // index 0/1/2 -> 2x/4x/8x

    engine.prepare (spec);

    // Oversampling (4x by default, applied around the clipper) is the only
    // source of reported latency; the dry path is compensated against it
    // internally by OvertureEngine's DryWetMixer (see docs/architecture.md).
    setLatencySamples (engine.getLatencySamples());
}

void OvertureAudioProcessor::releaseResources()
{
}

void OvertureAudioProcessor::reset()
{
    engine.reset();
}

bool OvertureAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto mono = juce::AudioChannelSet::mono();
    const auto stereo = juce::AudioChannelSet::stereo();

    const auto mainOut = layouts.getMainOutputChannelSet();
    const auto mainIn = layouts.getMainInputChannelSet();

    if (mainOut != mono && mainOut != stereo)
        return false;

    if (mainOut != mainIn)
        return false;

    return true;
}

void OvertureAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();

    // Buses are constrained to in == out (mono or stereo), so this is
    // normally a no-op, but it's cheap insurance against stray channels.
    for (auto channel = totalNumInputChannels; channel < totalNumOutputChannels; ++channel)
        buffer.clear (channel, 0, buffer.getNumSamples());

    engine.setTightFrequencyHz (tightHz->load (std::memory_order_relaxed));
    engine.setDriveDb (driveDb->load (std::memory_order_relaxed));
    engine.setBiteAmountPercent (biteAmountPercent->load (std::memory_order_relaxed));
    engine.setKneeSoftenPercent (kneeSoftenPercent->load (std::memory_order_relaxed));
    engine.setAsymmetryAmountPercent (asymmetryAmountPercent->load (std::memory_order_relaxed));
    engine.setBiteTiltPercent (biteTiltPercent->load (std::memory_order_relaxed));
    engine.setLevelDb (levelDb->load (std::memory_order_relaxed));
    engine.setClipperVoicing (static_cast<ClipperVoicing> (choiceIndex (voicingChoice->load (std::memory_order_relaxed), 3)));
    engine.setVoicingLevelMatch (! legacyVoicingLevels.load (std::memory_order_relaxed));

    pushV3Parameters (engine,
                      gateFlag->load (std::memory_order_relaxed),
                      gateThresholdDb->load (std::memory_order_relaxed),
                      gateReleaseChoice->load (std::memory_order_relaxed),
                      kneeResponseChoice->load (std::memory_order_relaxed),
                      clipQualityChoice->load (std::memory_order_relaxed),
                      toneStageChoice->load (std::memory_order_relaxed));

    // Soft bypass: force the wet chain's effective mix to 0% instead of
    // skipping engine.process() outright, so the oversampler keeps running
    // and the plugin's reported latency (host PDC) stays valid and
    // glitch-free while bypassed - see ParamIDs::bypass and
    // getBypassParameter().
    const auto isBypassed = bypassFlag->load (std::memory_order_relaxed) >= 0.5f;
    const auto requestedMixProportion = mixPercent->load (std::memory_order_relaxed) * 0.01f;
    engine.setMixProportion (isBypassed ? 0.0f : requestedMixProportion);

    juce::dsp::AudioBlock<float> block (buffer);
    engine.process (block);
}

//==============================================================================
juce::AudioProcessorParameter* OvertureAudioProcessor::getBypassParameter() const
{
    return apvts.getParameter (ParamIDs::bypass);
}

//==============================================================================
bool OvertureAudioProcessor::hasEditor() const
{
    return true;
}

juce::AudioProcessorEditor* OvertureAudioProcessor::createEditor()
{
    return new OvertureAudioProcessorEditor (*this);
}

//==============================================================================
void OvertureAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    const auto state = apvts.copyState();
    const std::unique_ptr<juce::XmlElement> xml (state.createXml());

    // Stamp the state-schema version (see PluginProcessor.h). v0.3.0 needs
    // no value rewriting on load - every new parameter's default IS the
    // neutral, v0.2.0-equivalent value - so this attribute exists purely so
    // a future migration can branch on an explicit version instead of
    // sniffing for individual PARAM nodes.
    xml->setAttribute (stateSchemaAttribute, juce::String (currentStateSchemaVersion));

    // A session loaded from before the per-voicing level trim keeps its level.
    if (legacyVoicingLevels.load (std::memory_order_relaxed))
        xml->setAttribute (legacyVoicingLevelsAttribute, 1);

    copyXmlToBinary (*xml, destData);
}

void OvertureAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    const std::unique_ptr<juce::XmlElement> xmlState (getXmlFromBinary (data, sizeInBytes));

    if (xmlState == nullptr || ! xmlState->hasTagName (apvts.state.getType()))
        return;

    // Drop NaN/Inf values from a damaged session; replaceState() then leaves
    // those parameters at their defaults. This covers the legacy "tone" too.
    for (auto* child = xmlState->getFirstChildElement(); child != nullptr;)
    {
        auto* next = child->getNextElement();

        if (child->hasTagName ("PARAM") && ! std::isfinite (static_cast<float> (child->getDoubleAttribute ("value"))))
            xmlState->removeChildElement (child, true);

        child = next;
    }

    // v0.2.0 tolerant, lossy migration of a v0.1-only "tone" (cut-only,
    // 1-8 kHz low-pass) session value into the new bidirectional
    // "biteTilt" parameter (docs/design-brief.md's "Migration" section;
    // ParamIDs::tone's docs). Detected BEFORE apvts.replaceState() below,
    // since a v0.1 saved XML tree has no "biteTilt" PARAM node at all for
    // replaceState() to apply - APVTS itself silently ignores PARAM nodes
    // that don't match a currently-registered parameter ID (the same
    // tolerant-import behaviour the M2 preset system's JSON format uses),
    // which is what makes loading an old session safe but insufficient on
    // its own to recover the old Tone value's intent.
    float migratedBiteTiltPercent = 0.0f;
    bool shouldApplyMigratedBiteTilt = false;

    for (auto* child : xmlState->getChildIterator())
    {
        if (child->hasTagName ("PARAM") && child->getStringAttribute ("id") == juce::String (ParamIDs::tone))
        {
            // v0.1's Tone range was 1000-8000 Hz, cut-only (higher Hz =
            // more open/brighter, per docs/design-brief.md). Linear map:
            // 1000 Hz (v0.1's fully-closed/darkest Tone) -> -100%
            // (maximally negative/dark biteTilt); 8000 Hz (v0.1's
            // fully-open/brightest Tone) -> 0% (flat) - a lossy,
            // best-effort equivalence, not a mathematically exact one, per
            // the brief's own "Migration" section.
            const auto legacyToneHz = juce::jlimit (1000.0, 8000.0, child->getDoubleAttribute ("value", 8000.0));
            migratedBiteTiltPercent = static_cast<float> (-100.0 * (8000.0 - legacyToneHz) / 7000.0);
            shouldApplyMigratedBiteTilt = true;
            break;
        }
    }

    // A session saved before Clip Quality existed (v0.2.0 and earlier) has no
    // clipQuality value, and replaceState() would hand it the parameter's
    // default - Enhanced since the boost-defaults change. That session was
    // made with the Classic clipper, so keep it on Classic and the sound it
    // was saved with. A session that does carry the value keeps it.
    auto hasClipQuality = false;

    for (auto* child : xmlState->getChildIterator())
        if (child->hasTagName ("PARAM") && child->getStringAttribute ("id") == juce::String (ParamIDs::clipQuality))
            hasClipQuality = true;

    // Sessions older than schema 4 carry Bite Tilt on the old taper.
    const auto savedSchema = xmlState->getIntAttribute (stateSchemaAttribute, 0);
    const auto isLegacySchema = savedSchema < 4;
    legacyVoicingLevels.store (isLegacySchema || xmlState->getIntAttribute (legacyVoicingLevelsAttribute, 0) != 0,
                               std::memory_order_relaxed);
    auto legacyBiteTilt = 0.0f;

    if (isLegacySchema)
    {
        legacyBiteTilt = shouldApplyMigratedBiteTilt ? migratedBiteTiltPercent : 0.0f;

        if (! shouldApplyMigratedBiteTilt)
            for (auto* child : xmlState->getChildIterator())
                if (child->hasTagName ("PARAM") && child->getStringAttribute ("id") == juce::String (ParamIDs::biteTilt))
                    legacyBiteTilt = static_cast<float> (child->getDoubleAttribute ("value"));
    }

    apvts.replaceState (juce::ValueTree::fromXml (*xmlState));

    if (isLegacySchema)
        if (auto* biteTiltParam = apvts.getParameter (ParamIDs::biteTilt))
            biteTiltParam->setValueNotifyingHost (biteTiltParam->convertTo0to1 (migrateLegacyBiteTilt (legacyBiteTilt)));

    // Tone Stage did not exist before schema 4: those sessions were made without
    // the post-clip low-pass, so they load as Open.
    if (isLegacySchema)
        if (auto* toneStageParam = apvts.getParameter (ParamIDs::toneStage))
            toneStageParam->setValueNotifyingHost (toneStageParam->convertTo0to1 (1.0f));

    if (! hasClipQuality)
        if (auto* clipQualityParam = apvts.getParameter (ParamIDs::clipQuality))
            clipQualityParam->setValueNotifyingHost (clipQualityParam->convertTo0to1 (0.0f));

}

//==============================================================================
// This creates new instances of the plugin.
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new OvertureAudioProcessor();
}
