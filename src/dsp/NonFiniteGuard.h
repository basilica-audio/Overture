#pragma once

#include <juce_dsp/juce_dsp.h>

#include <cmath>

// Keeps NaN/Inf out of the recursive DSP state (issue #51). One non-finite
// sample entering an IIR filter, the oversampler or the DC blocker never
// decays out of it. Both functions are real-time safe: no allocation, no
// locks, and finite samples are left bit-identical.
namespace ovtr
{
    // Replaces every non-finite sample with 0. Use on host input.
    inline void replaceNonFiniteWithZero (const juce::dsp::AudioBlock<float>& block) noexcept
    {
        for (size_t channel = 0; channel < block.getNumChannels(); ++channel)
        {
            auto* data = block.getChannelPointer (channel);

            for (size_t sample = 0; sample < block.getNumSamples(); ++sample)
                if (! std::isfinite (data[sample]))
                    data[sample] = 0.0f;
        }
    }

    inline bool containsNonFinite (const juce::dsp::AudioBlock<float>& block) noexcept
    {
        for (size_t channel = 0; channel < block.getNumChannels(); ++channel)
        {
            const auto* data = block.getChannelPointer (channel);

            for (size_t sample = 0; sample < block.getNumSamples(); ++sample)
                if (! std::isfinite (data[sample]))
                    return true;
        }

        return false;
    }
}
