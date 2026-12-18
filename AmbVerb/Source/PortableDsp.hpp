#pragma once

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <cstddef>
#include <vector>

// JUCE FFTs are interleaved. Store the non-negative bins split into two
// contiguous arrays so the hot complex multiply can vectorise across bins.
// DC and Nyquist each have their own real value on every backend.
namespace ambverb::dsp
{
inline void split(const float* fft, float* spectrum, size_t bins) noexcept
{
    for (size_t i = 0; i < bins; ++i) {
        spectrum[i] = fft[2 * i];
        spectrum[i + bins] = fft[2 * i + 1];
    }
}

inline void interleave(const float* spectrum, float* fft, size_t bins) noexcept
{
    for (size_t i = 0; i < bins; ++i) {
        fft[2 * i] = spectrum[i];
        fft[2 * i + 1] = spectrum[i + bins];
    }
}

// Input, filter and accumulation storage are always distinct.
inline void accumulate(const float* input, const float* filter,
                       float* __restrict result, size_t bins) noexcept
{
    for (size_t i = 0; i < bins; ++i) {
        result[i]        += input[i] * filter[i] - input[i + bins] * filter[i + bins];
        result[i + bins] += input[i] * filter[i + bins] + input[i + bins] * filter[i];
    }
}

// Called outside the audio thread. Skip exactly empty partitions, keeping
// their delay in the lag of subsequent partitions.
template <typename Add>
void partitionImpulse(const float* impulse, size_t length, float gain, size_t period,
                      juce::dsp::FFT& fft, Add add)
{
    std::vector<float> workspace(4 * period);
    for (size_t offset = 0; offset < length; offset += period) {
        const auto count = std::min(period, length - offset);
        const auto* start = impulse + offset;
        if (std::all_of(start, start + count, [](float v) { return v == 0.0f; }))
            continue;

        juce::FloatVectorOperations::copyWithMultiply(workspace.data(), start, gain, count);
        std::fill(workspace.data() + count, workspace.data() + 2 * period, 0.0f);
        fft.performRealOnlyForwardTransform(workspace.data(), true);
        std::vector<float> bins(2 * (period + 1));
        split(workspace.data(), bins.data(), period + 1);
        add(offset / period, std::move(bins));
    }
}
}
