#pragma once

#include <juce_dsp/juce_dsp.h>

#if defined(__aarch64__) && JUCE_MAC
#include <arm_neon.h>
#endif
#include <algorithm>
#include <cstddef>
#include <type_traits>
#include <vector>

// A real FFT of length 2N needs exactly 2N floats. Store the real
// Nyquist coefficient in DC's unused imaginary lane. The hot loop
// processes aligned groups of four complex bins on Apple Silicon.
// Other targets retain the separate real and imaginary arrays.
namespace ambverb::dsp
{
// Consecutive samples of a one-pole filter depend on each other. Process
// independent channels side by side to expose parallel arithmetic without
// changing the order or precision of the recurrence within any channel.
template <class Process>
inline void forChannelGroups(int channels, Process process) noexcept
{
    constexpr size_t width = 8;
    const auto count = static_cast<size_t>(channels);
    size_t base = 0;
    for (; base + width <= count; base += width)
        process(base, std::integral_constant<size_t, width> {});
    for (; base < count; ++base)
        process(base, std::integral_constant<size_t, 1> {});
}

inline void split(const float* fft, float* spectrum, size_t period) noexcept
{
    size_t i = 0;
   #if defined(__aarch64__) && JUCE_MAC
    if (period < 4) {
        std::copy_n(fft, 2 * period, spectrum);
        spectrum[1] = fft[2 * period];
        return;
    }
    for (; i + 4 <= period; i += 4) {
        auto z = vld2q_f32(fft + 2 * i);
        vst1q_f32(spectrum + 2 * i, z.val[0]);
        vst1q_f32(spectrum + 2 * i + 4, z.val[1]);
    }
    spectrum[4] = fft[2 * period];
   #else
    for (; i < period; ++i) {
        spectrum[i] = fft[2 * i];
        spectrum[i + period] = fft[2 * i + 1];
    }
    spectrum[period] = fft[2 * period];
   #endif
}

inline void interleave(const float* spectrum, float* fft, size_t period) noexcept
{
    size_t i = 0;
   #if defined(__aarch64__) && JUCE_MAC
    for (; i + 4 <= period; i += 4) {
        float32x4x2_t z { { vld1q_f32(spectrum + 2 * i), vld1q_f32(spectrum + 2 * i + 4) } };
        vst2q_f32(fft + 2 * i, z);
    }
    if (period < 4)
        std::copy_n(spectrum, 2 * period, fft);
   #else
    for (; i < period; ++i) {
        fft[2 * i] = spectrum[i];
        fft[2 * i + 1] = spectrum[i + period];
    }
   #endif
    fft[2 * period] = fft[1];
    fft[1] = fft[2 * period + 1] = 0.0f;
}

// Accumulate several products while each output bin is in registers.
// Keep the original addition order also for incomplete groups and tails.
struct Product
{
    const float* input;
    const float* filter;
};

template <int count>
inline void accumulate(const Product* products, float* __restrict result, size_t period) noexcept
{
   #if defined(__aarch64__) && JUCE_MAC
    const size_t ny = period < 4 ? 1 : 4;
   #else
    const size_t ny = period;
   #endif
    // These are independent real products. Restore both after the SIMD loop.
    float dc = result[0], nyquist = result[ny];
    for (int j = 0; j < count; ++j) {
        const float a = products[j].input[0] * products[j].filter[0];
        const float b = products[j].input[ny] * products[j].filter[ny];
        dc += a;
        nyquist += b;
    }
    size_t i = 0;
   #if defined(__aarch64__) && JUCE_MAC
    for (; i + 4 <= period; i += 4) {
        auto real = vld1q_f32(result + 2 * i);
        auto imag = vld1q_f32(result + 2 * i + 4);
        for (int j = 0; j < count; ++j) {
            const auto* input = products[j].input + 2 * i;
            const auto* filter = products[j].filter + 2 * i;
            auto a = vld1q_f32(input), b = vld1q_f32(input + 4);
            auto c = vld1q_f32(filter), d = vld1q_f32(filter + 4);
            real = vaddq_f32(real, vfmaq_f32(vnegq_f32(vmulq_f32(b, d)), a, c));
            imag = vaddq_f32(imag, vfmaq_f32(vmulq_f32(b, c), a, d));
        }
        vst1q_f32(result + 2 * i, real);
        vst1q_f32(result + 2 * i + 4, imag);
    }
    if (period == 2) {
        for (int j = 0; j < count; ++j) {
            const auto* x = products[j].input;
            const auto* y = products[j].filter;
            result[2] += x[2] * y[2] - x[3] * y[3];
            result[3] += x[2] * y[3] + x[3] * y[2];
        }
    }
   #else
    for (; i < period; ++i) {
        float real = result[i], imag = result[i + period];
        for (int j = 0; j < count; ++j) {
            const auto* input = products[j].input;
            const auto* filter = products[j].filter;
            real += input[i] * filter[i] - input[i + period] * filter[i + period];
            imag += input[i] * filter[i + period] + input[i + period] * filter[i];
        }
        result[i] = real;
        result[i + period] = imag;
    }
   #endif
    result[0] = dc;
    result[ny] = nyquist;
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
        std::vector<float> bins(2 * period);
        split(workspace.data(), bins.data(), period);
        add(offset / period, std::move(bins));
    }
}
}
