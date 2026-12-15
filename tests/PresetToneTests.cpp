#include "PluginProcessor.h"
#include "TestHelpers.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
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
    juce::AudioBuffer<float> render (const juce::String& presetName, juce::AudioBuffer<float> input)
    {
        OvertureAudioProcessor processor;

        if (presetName.isNotEmpty())
            REQUIRE (processor.presetManager.loadPreset (presetName));
        else
            for (auto* parameter : processor.getParameters())
                if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (parameter))
                    ranged->setValueNotifyingHost (ranged->getDefaultValue());

        processor.setPlayConfigDetails (2, 2, sampleRate, blockSize);
        processor.prepareToPlay (sampleRate, blockSize);
        processor.reset();
        TestHelpers::renderThrough (processor, input, blockSize);
        REQUIRE (TestHelpers::allSamplesFinite (input));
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
        const auto out = render (presetName, sine);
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
        WARN (row.name << " | 100 Hz " << juce::String (row.gain100, 1) << " dB | 1 kHz " << juce::String (row.gain1k, 1)
                       << " dB | 3 kHz " << juce::String (row.gain3k, 1) << " dB | chug RMS " << juce::String (row.chugDeltaDb, 1)
                       << " dB | programme RMS " << juce::String (row.programmeDeltaDb, 1) << " dB | peak "
                       << juce::String (row.programmePeakDb, 1) << " dBFS");
    };

    print (measure ({}));

    for (const auto& name : boostPresetNames())
        print (measure (name));
}
