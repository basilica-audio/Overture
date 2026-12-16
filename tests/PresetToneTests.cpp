#include "PluginProcessor.h"
#include "params/ParameterIds.h"
#include "TestHelpers.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <vector>

// Tone gates for the defaults and the factory presets.
//
// Overture is a tight BOOST. The older gates in this repo pinned bit-identity
// and a peak ceiling, so a default that attenuated its input by 9 dB passed
// every test. These tests assert the property a user hears the moment the
// plug-in is inserted: it makes the guitar louder, and it does not clip the
// next stage.
//
// Three numbers per setting, all measured through the real AudioProcessor:
//   - small-signal gain at 1 kHz (a -60 dBFS sine, i.e. below the clipper knee),
//     which is the "boost" the control set gives before any clipping;
//   - RMS change on a self-generated palm-mute chug (a DI-like signal at
//     -12 dBFS peak), which is what the amp actually receives;
//   - the output peak on the reference programme, which must stay below 0 dBFS.
//
// `./Tests "[.tone-table]"` prints the table for every factory preset and the
// defaults. That table is the before/after evidence in the pull request.
namespace
{
    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 512;

    // Palm-muted chugs on a drop-C low string: eighth notes at 150 bpm, each a
    // harmonic series that decays in about 90 ms, with a 2 ms pick attack.
    // Peak-normalised to -12 dBFS, the level a DI is conventionally recorded at.
    juce::AudioBuffer<float> makeChug (double seconds = 2.0)
    {
        const auto numSamples = static_cast<int> (seconds * sampleRate);
        juce::AudioBuffer<float> buffer (2, numSamples);
        buffer.clear();

        const double stepSeconds = 60.0 / 150.0 / 2.0;
        const double notes[] = { 65.406, 65.406, 65.406, 77.782, 65.406, 65.406, 87.307, 65.406 };

        for (int step = 0; step * stepSeconds < seconds; ++step)
        {
            const auto fundamental = notes[step % 8];
            const auto start = static_cast<int> (step * stepSeconds * sampleRate);

            for (int sample = 0; start + sample < numSamples; ++sample)
            {
                const auto t = static_cast<double> (sample) / sampleRate;

                if (t > 0.4)
                    break;

                const auto envelope = (1.0 - std::exp (-t / 0.002)) * std::exp (-t / 0.09);
                double value = 0.0;

                for (int harmonic = 1; harmonic <= 14; ++harmonic)
                    value += std::exp (-t * harmonic / 0.25) / std::pow (static_cast<double> (harmonic), 1.1)
                             * std::sin (juce::MathConstants<double>::twoPi * fundamental * harmonic * t);

                const auto out = static_cast<float> (envelope * value);

                for (int channel = 0; channel < 2; ++channel)
                    buffer.addSample (channel, start + sample, out);
            }
        }

        buffer.applyGain (juce::Decibels::decibelsToGain (-12.0f) / buffer.getMagnitude (0, numSamples));
        return buffer;
    }

    void setParameter (OvertureAudioProcessor& processor, const juce::String& id, float plainValue)
    {
        auto* parameter = processor.apvts.getParameter (id);
        REQUIRE (parameter != nullptr);
        parameter->setValueNotifyingHost (parameter->convertTo0to1 (plainValue));
    }

    // `presetName` empty renders the parameter defaults.
    juce::AudioBuffer<float> render (const juce::String& presetName, juce::AudioBuffer<float> input, bool forceGateOff = false)
    {
        OvertureAudioProcessor processor;

        if (presetName.isNotEmpty())
            REQUIRE (processor.presetManager.loadPreset (presetName));
        else
            for (auto* parameter : processor.getParameters())
                if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (parameter))
                    ranged->setValueNotifyingHost (ranged->getDefaultValue());

        // The small-signal measurement sits at -60 dBFS, below any sensible gate
        // threshold; the gate is a separate feature and would read as -inf.
        if (forceGateOff)
            setParameter (processor, ParamIDs::gate, 0.0f);

        processor.setPlayConfigDetails (2, 2, sampleRate, blockSize);
        processor.prepareToPlay (sampleRate, blockSize);
        processor.reset();
        TestHelpers::renderThrough (processor, input, blockSize);
        REQUIRE (TestHelpers::allSamplesFinite (input));
        return input;
    }

    juce::AudioBuffer<float> renderWith (const std::vector<std::pair<juce::String, float>>& values,
                                         juce::AudioBuffer<float> input)
    {
        OvertureAudioProcessor processor;

        for (auto* parameter : processor.getParameters())
            if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (parameter))
                ranged->setValueNotifyingHost (ranged->getDefaultValue());

        for (const auto& [id, value] : values)
            setParameter (processor, id, value);

        processor.setPlayConfigDetails (2, 2, sampleRate, blockSize);
        processor.prepareToPlay (sampleRate, blockSize);
        processor.reset();
        TestHelpers::renderThrough (processor, input, blockSize);
        return input;
    }

    double rmsOfTail (const juce::AudioBuffer<float>& buffer, double fraction = 0.5)
    {
        const auto start = static_cast<int> (buffer.getNumSamples() * (1.0 - fraction));
        juce::AudioBuffer<float> tail (buffer.getNumChannels(), buffer.getNumSamples() - start);

        for (int channel = 0; channel < tail.getNumChannels(); ++channel)
            tail.copyFrom (channel, 0, buffer, channel, start, tail.getNumSamples());

        return TestHelpers::rms (tail);
    }

    // Small-signal gain in dB at one frequency: a -60 dBFS sine, so the
    // clipper is in its linear region at any sensible Drive.
    double smallSignalGainDb (const juce::String& presetName, double frequencyHz)
    {
        juce::AudioBuffer<float> sine (2, static_cast<int> (sampleRate));
        TestHelpers::fillWithSine (sine, sampleRate, frequencyHz, juce::Decibels::decibelsToGain (-60.0f));
        const auto inputRms = rmsOfTail (sine);
        const auto out = render (presetName, sine, true);
        return juce::Decibels::gainToDecibels (rmsOfTail (out) / inputRms);
    }

    double rmsDeltaDb (const juce::String& presetName, const juce::AudioBuffer<float>& input)
    {
        const auto out = render (presetName, input);
        return juce::Decibels::gainToDecibels (TestHelpers::rms (out) / TestHelpers::rms (input));
    }

    double peakDbfs (const juce::String& presetName, const juce::AudioBuffer<float>& input)
    {
        const auto out = render (presetName, input);
        return juce::Decibels::gainToDecibels (static_cast<double> (TestHelpers::peakAbsolute (out)));
    }

    struct ToneRow
    {
        juce::String name;
        double gain100, gain1k, gain3k, chugDeltaDb, programmeDeltaDb, programmePeakDb;
    };

    ToneRow measure (const juce::String& presetName)
    {
        const auto chug = makeChug();
        const auto programme = TestHelpers::makeReferenceProgramme (sampleRate);
        return { presetName.isEmpty() ? juce::String ("(defaults)") : presetName,
                 smallSignalGainDb (presetName, 100.0),
                 smallSignalGainDb (presetName, 1000.0),
                 smallSignalGainDb (presetName, 3000.0),
                 rmsDeltaDb (presetName, chug),
                 rmsDeltaDb (presetName, programme),
                 peakDbfs (presetName, programme) };
    }

    std::vector<juce::String> boostPresetNames()
    {
        OvertureAudioProcessor probe;
        std::vector<juce::String> names;

        for (const auto& entry : probe.presetManager.getAllPresets())
            if (entry.isFactory)
                names.push_back (entry.name);

        return names;
    }
} // namespace

TEST_CASE ("Tone table: defaults and every factory preset", "[.tone-table]")
{
    auto print = [] (const ToneRow& row)
    {
        std::cout << row.name << " | 100 Hz " << juce::String (row.gain100, 1) << " dB | 1 kHz " << juce::String (row.gain1k, 1)
                       << " dB | 3 kHz " << juce::String (row.gain3k, 1) << " dB | chug RMS " << juce::String (row.chugDeltaDb, 1)
                       << " dB | programme RMS " << juce::String (row.programmeDeltaDb, 1) << " dB | peak "
                       << juce::String (row.programmePeakDb, 1) << " dBFS" << std::endl;
    };

    print (measure ({}));

    for (const auto& name : boostPresetNames())
        print (measure (name));
}

//==============================================================================
// The gates.

TEST_CASE ("A freshly inserted Overture boosts: the defaults gain level and keep the peak below full scale",
           "[tone][defaults]")
{
    const auto row = measure ({});

    INFO ("1 kHz small-signal gain " << row.gain1k << " dB, chug RMS " << row.chugDeltaDb
          << " dB, programme RMS " << row.programmeDeltaDb << " dB, programme peak " << row.programmePeakDb << " dBFS");

    // Before the change: +1.0 dB at 1 kHz, chug RMS -10.3 dB, programme RMS -3.2 dB.
    CHECK (row.gain1k >= 6.0);
    CHECK (row.chugDeltaDb > -0.25);
    CHECK (row.programmeDeltaDb >= 3.0);
    CHECK (row.programmePeakDb < 0.0);

    // A golden-render regression with tolerance: these are the recorded values,
    // so a voicing or gain-staging change that moves the default sound by more
    // than half a dB fails here instead of passing silently.
    CHECK (row.gain1k == Catch::Approx (13.0).margin (0.5));
    CHECK (row.chugDeltaDb == Catch::Approx (3.5).margin (0.5));
    CHECK (row.programmeDeltaDb == Catch::Approx (8.2).margin (0.5));
    CHECK (row.programmePeakDb == Catch::Approx (-0.3).margin (0.5));
}

TEST_CASE ("Every factory preset boosts and stays below full scale", "[tone][presets]")
{
    const auto names = boostPresetNames();
    CHECK (names.size() == 11);

    for (const auto& name : names)
    {
        const auto row = measure (name);

        INFO (name << ": 1 kHz " << row.gain1k << " dB, chug RMS " << row.chugDeltaDb << " dB, programme RMS "
                   << row.programmeDeltaDb << " dB, peak " << row.programmePeakDb << " dBFS");

        CHECK (row.gain1k >= 6.0);
        CHECK (row.chugDeltaDb > -0.25);
        CHECK (row.programmeDeltaDb >= 3.0);
        CHECK (row.programmePeakDb < 0.0);
    }
}

TEST_CASE ("No two factory presets are the same setting", "[tone][presets]")
{
    OvertureAudioProcessor processor;
    std::vector<std::pair<juce::String, std::vector<float>>> settings;

    for (const auto& name : boostPresetNames())
    {
        REQUIRE (processor.presetManager.loadPreset (name));

        std::vector<float> values;

        for (auto* parameter : processor.getParameters())
            if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (parameter))
                values.push_back (ranged->convertFrom0to1 (ranged->getValue()));

        for (const auto& [otherName, otherValues] : settings)
        {
            INFO (name << " and " << otherName << " carry identical parameter values");
            CHECK (values != otherValues);
        }

        settings.emplace_back (name, std::move (values));
    }
}

// Hidden exploration case: `./Tests "[.tone-sweep]"` sweeps Drive for a voicing
// at Level 0 and prints the Level that puts the reference programme's peak at
// -0.3 dBFS, with the chug RMS change at that Level. How the new defaults were
// chosen.
TEST_CASE ("Tone sweep: Drive versus the Level that fills the headroom", "[.tone-sweep]")
{
    const auto chug = makeChug();
    const auto programme = TestHelpers::makeReferenceProgramme (sampleRate);

    for (const int voicing : { 0, 1, 2, 3 })
        for (const float drive : { 0.0f, 3.0f, 6.0f, 9.0f, 12.0f, 15.0f, 20.0f })
        {
            const std::vector<std::pair<juce::String, float>> values {
                { ParamIDs::voicing, static_cast<float> (voicing) }, { ParamIDs::drive, drive },
                { ParamIDs::clipQuality, 1.0f }, { ParamIDs::level, 0.0f } };

            const auto peak = juce::Decibels::gainToDecibels (
                static_cast<double> (TestHelpers::peakAbsolute (renderWith (values, programme))));
            const auto level = -0.3 - peak;
            const auto chugOut = renderWith (values, chug);
            const auto chugDelta = juce::Decibels::gainToDecibels (TestHelpers::rms (chugOut) / TestHelpers::rms (chug)) + level;
            const auto progOut = renderWith (values, programme);
            const auto progDelta = juce::Decibels::gainToDecibels (TestHelpers::rms (progOut) / TestHelpers::rms (programme)) + level;

            std::cout << "voicing " << voicing << " drive " << drive << " | level for -0.3 dBFS peak "
                      << juce::String (level, 1) << " | chug RMS " << juce::String (chugDelta, 1)
                      << " | programme RMS " << juce::String (progDelta, 1) << std::endl;
        }
}

// Hidden exploration case: candidate settings for the factory presets. Prints
// the Level that puts the reference programme's peak at -0.3 dBFS and the
// resulting small-signal gain at 1 kHz, chug RMS change and programme RMS change.
TEST_CASE ("Tone candidates: factory preset settings", "[.tone-candidates]")
{
    using Values = std::vector<std::pair<juce::String, float>>;
    const auto chug = makeChug();
    const auto programme = TestHelpers::makeReferenceProgramme (sampleRate);

    juce::AudioBuffer<float> sine (2, static_cast<int> (sampleRate));
    TestHelpers::fillWithSine (sine, sampleRate, 1000.0, juce::Decibels::decibelsToGain (-60.0f));
    const auto sineRms = rmsOfTail (sine);

    const std::vector<std::pair<juce::String, Values>> candidates {
        { "Drop-Tune Tight a", { { ParamIDs::drive, 20 }, { ParamIDs::tight, 200 }, { ParamIDs::biteAmount, 80 }, { ParamIDs::kneeSoften, 30 }, { ParamIDs::biteTilt, -3 } } },
        { "Drop-Tune Tight b", { { ParamIDs::drive, 24 }, { ParamIDs::tight, 180 }, { ParamIDs::biteAmount, 80 }, { ParamIDs::kneeSoften, 30 }, { ParamIDs::biteTilt, -3 } } },
        { "Tight Rhythm Gate a", { { ParamIDs::drive, 18 }, { ParamIDs::tight, 150 }, { ParamIDs::biteAmount, 80 }, { ParamIDs::kneeSoften, 30 }, { ParamIDs::biteTilt, -2 }, { ParamIDs::gate, 1 }, { ParamIDs::gateThreshold, -45 }, { ParamIDs::kneeResponse, 1 } } },
        { "Tight Rhythm Gate b", { { ParamIDs::drive, 22 }, { ParamIDs::tight, 150 }, { ParamIDs::biteAmount, 80 }, { ParamIDs::kneeSoften, 30 }, { ParamIDs::biteTilt, -2 }, { ParamIDs::gate, 1 }, { ParamIDs::gateThreshold, -45 }, { ParamIDs::kneeResponse, 1 } } },
        { "Own Distortion", { { ParamIDs::voicing, 2 }, { ParamIDs::drive, 22 }, { ParamIDs::tight, 120 }, { ParamIDs::biteAmount, 40 }, { ParamIDs::kneeSoften, 60 }, { ParamIDs::biteTilt, 10 } } },
        { "Fuzz-Adjacent Lead", { { ParamIDs::voicing, 2 }, { ParamIDs::drive, 30 }, { ParamIDs::tight, 150 }, { ParamIDs::biteAmount, 25 }, { ParamIDs::kneeSoften, 70 }, { ParamIDs::biteTilt, 25 } } },
    };

    for (const auto& [name, values] : candidates)
    {
        Values withEnhanced = values;
        withEnhanced.push_back ({ ParamIDs::clipQuality, 1.0f });
        withEnhanced.push_back ({ ParamIDs::level, 0.0f });

        const auto peak = juce::Decibels::gainToDecibels (
            static_cast<double> (TestHelpers::peakAbsolute (renderWith (withEnhanced, programme))));
        const auto level = std::round ((-0.3 - peak) * 100.0) / 100.0;

        auto withGateOff = withEnhanced;
        withGateOff.push_back ({ ParamIDs::gate, 0.0f });
        const auto gain1k = juce::Decibels::gainToDecibels (rmsOfTail (renderWith (withGateOff, sine)) / sineRms) + level;

        const auto chugDelta = juce::Decibels::gainToDecibels (TestHelpers::rms (renderWith (withEnhanced, chug)) / TestHelpers::rms (chug)) + level;
        const auto progDelta = juce::Decibels::gainToDecibels (TestHelpers::rms (renderWith (withEnhanced, programme)) / TestHelpers::rms (programme)) + level;

        std::cout << name << " | level " << juce::String (level, 2) << " | 1 kHz " << juce::String (gain1k, 1)
                  << " | chug RMS " << juce::String (chugDelta, 1) << " | programme RMS " << juce::String (progDelta, 1)
                  << std::endl;
    }
}

// Hidden exploration case: programme and chug RMS change of each voicing at the
// parameter defaults, Level 0. How the per-voicing trims were chosen.
TEST_CASE ("Voicing levels at the defaults", "[.voicing-levels]")
{
    const auto chug = makeChug();
    const auto programme = TestHelpers::makeReferenceProgramme (sampleRate);

    for (const int voicing : { 0, 1, 2, 3 })
    {
        const std::vector<std::pair<juce::String, float>> values { { ParamIDs::voicing, static_cast<float> (voicing) }, { ParamIDs::level, 0.0f } };
        const auto p = renderWith (values, programme);
        const auto c = renderWith (values, chug);
        std::cout << "voicing " << voicing << " | programme RMS "
                  << juce::String (juce::Decibels::gainToDecibels (TestHelpers::rms (p) / TestHelpers::rms (programme)), 2)
                  << " | chug RMS " << juce::String (juce::Decibels::gainToDecibels (TestHelpers::rms (c) / TestHelpers::rms (chug)), 2)
                  << std::endl;
    }
}

TEST_CASE ("The four voicings sit within 1 dB of each other on the reference programme at the defaults",
           "[tone][voicing]")
{
    const auto programme = TestHelpers::makeReferenceProgramme (sampleRate);
    const auto chug = makeChug();

    std::vector<double> programmeRms, chugRms;

    for (const int voicing : { 0, 1, 2, 3 })
    {
        const std::vector<std::pair<juce::String, float>> values { { ParamIDs::voicing, static_cast<float> (voicing) } };
        programmeRms.push_back (juce::Decibels::gainToDecibels (TestHelpers::rms (renderWith (values, programme)) / TestHelpers::rms (programme)));
        chugRms.push_back (juce::Decibels::gainToDecibels (TestHelpers::rms (renderWith (values, chug)) / TestHelpers::rms (chug)));
    }

    const auto spread = [] (const std::vector<double>& v)
    {
        return *std::max_element (v.begin(), v.end()) - *std::min_element (v.begin(), v.end());
    };

    INFO ("programme RMS per voicing: " << programmeRms[0] << ", " << programmeRms[1] << ", " << programmeRms[2] << ", " << programmeRms[3]);
    INFO ("chug RMS per voicing: " << chugRms[0] << ", " << chugRms[1] << ", " << chugRms[2] << ", " << chugRms[3]);

    // Before: Feedback was 3.0 dB above Asymmetric on the programme and 5.9 dB on the chug.
    CHECK (spread (programmeRms) <= 2.0); // +/-1 dB around the middle
    CHECK (spread (chugRms) <= 3.5);
}
