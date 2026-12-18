#include "PartitionedConvolution.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <vector>

namespace
{
constexpr int numInputs = 2;
constexpr int numOutputs = 3;
constexpr int maximumBlockSize = 257;
constexpr int signalLength = 2048;
constexpr int impulseLength = 3207;
constexpr int partitionSize = 512;
constexpr int latency = 2 * partitionSize;
constexpr int renderLength = signalLength + impulseLength - 1 + latency;

struct Route
{
    int input = 0;
    int output = 0;
    std::vector<float> impulse;
};

std::vector<float> makeImpulse(int firstSample, int spacing, float amplitude)
{
    std::vector<float> impulse(impulseLength, 0.0f);

    for (int sample = firstSample; sample < impulseLength; sample += spacing) {
        impulse[static_cast<std::size_t>(sample)] = amplitude
            * std::exp(-0.004f * static_cast<float>(sample));
        amplitude = -0.91f * amplitude;
    }

    return impulse;
}

std::array<std::vector<float>, numInputs> makeInput()
{
    std::array<std::vector<float>, numInputs> input;

    for (int channel = 0; channel < numInputs; ++channel) {
        input[static_cast<std::size_t>(channel)].resize(renderLength, 0.0f);

        for (int sample = 0; sample < signalLength; ++sample) {
            input[static_cast<std::size_t>(channel)][static_cast<std::size_t>(sample)]
                = 0.08f * std::sin(0.013f * static_cast<float>(sample * (channel + 1)))
                + 0.03f * std::cos(0.031f * static_cast<float>(sample + 7 * channel));
        }
    }

    return input;
}

std::array<std::vector<float>, numOutputs> directConvolution(
    const std::array<std::vector<float>, numInputs>& input,
    const std::vector<Route>& routes)
{
    std::array<std::vector<float>, numOutputs> output;

    for (auto& channel : output)
        channel.resize(renderLength, 0.0f);

    for (const auto& route : routes) {
        for (int sample = 0; sample < renderLength - latency; ++sample) {
            double value = 0.0;
            const int firstImpulseSample = std::max(0, sample - signalLength + 1);
            const int lastImpulseSample = std::min(sample, impulseLength - 1);

            for (int impulseSample = firstImpulseSample;
                 impulseSample <= lastImpulseSample;
                 ++impulseSample) {
                value += static_cast<double>(
                    input[static_cast<std::size_t>(route.input)]
                         [static_cast<std::size_t>(sample - impulseSample)])
                    * route.impulse[static_cast<std::size_t>(impulseSample)];
            }

            output[static_cast<std::size_t>(route.output)]
                  [static_cast<std::size_t>(sample + latency)] += static_cast<float>(value);
        }
    }

    return output;
}

std::array<std::vector<float>, numOutputs> render(
    ScheduledConvolution& bank,
    const std::array<std::vector<float>, numInputs>& input,
    const std::vector<int>& blockPattern)
{
    std::array<std::vector<float>, numOutputs> output;

    for (auto& channel : output)
        channel.resize(renderLength, 0.0f);

    int position = 0;
    std::size_t patternPosition = 0;

    while (position < renderLength) {
        const int blockSize = std::min(blockPattern[patternPosition % blockPattern.size()],
                                       renderLength - position);
        std::array<const float*, numInputs> inputPointers {};
        std::array<float*, numOutputs> outputPointers {};

        for (int channel = 0; channel < numInputs; ++channel) {
            inputPointers[static_cast<std::size_t>(channel)]
                = input[static_cast<std::size_t>(channel)].data() + position;
        }

        for (int channel = 0; channel < numOutputs; ++channel) {
            outputPointers[static_cast<std::size_t>(channel)]
                = output[static_cast<std::size_t>(channel)].data() + position;
        }

        bank.process(inputPointers.data(), outputPointers.data(), blockSize);
        position += blockSize;
        ++patternPosition;
    }

    return output;
}

bool compare(const std::array<std::vector<float>, numOutputs>& actual,
             const std::array<std::vector<float>, numOutputs>& expected,
             const char* description)
{
    double maximumError = 0.0;
    double errorEnergy = 0.0;
    double referenceEnergy = 0.0;

    for (int channel = 0; channel < numOutputs; ++channel) {
        for (int sample = 0; sample < renderLength; ++sample) {
            const double reference = expected[static_cast<std::size_t>(channel)]
                                             [static_cast<std::size_t>(sample)];
            const double error = static_cast<double>(
                actual[static_cast<std::size_t>(channel)][static_cast<std::size_t>(sample)])
                - reference;
            maximumError = std::max(maximumError, std::abs(error));
            errorEnergy += error * error;
            referenceEnergy += reference * reference;
        }
    }

    const double relativeRms = std::sqrt(errorEnergy
        / std::max(referenceEnergy, std::numeric_limits<double>::min()));
    const bool passed = maximumError <= 2.0e-5 && relativeRms <= 2.0e-5;
    std::cout << description << ": max abs " << maximumError
              << ", relative RMS " << relativeRms
              << (passed ? " (passed)\n" : " (FAILED)\n");
    return passed;
}
}

int main()
{
    const auto input = makeInput();
    const std::vector<Route> routes {
        { 0, 0, makeImpulse(0, 23, 0.31f) },
        { 1, 0, makeImpulse(11, 37, -0.19f) },
        { 0, 1, makeImpulse(3, 41, 0.23f) },
        { 1, 2, makeImpulse(29, 19, -0.17f) },
        { 0, 2, makeImpulse(1234, 113, 0.4f) }
    };
    const auto expected = directConvolution(input, routes);
    auto matrix = std::make_shared<ScheduledConvolution::Filters>(numInputs, numOutputs, partitionSize);
    juce::dsp::FFT designer(matrix->fftOrder());
    for (const auto& route : routes)
        matrix->addRoute(route.input, route.output, route.impulse, designer);
    ScheduledConvolution bank(matrix);
    if (bank.latency() != latency)
        return 1;
    const auto variable = render(bank,
                                 input,
                                 { 1, 17, 64, 3, 256, 31, 127, 257, 5, 89 });
    const bool variablePassed = compare(variable, expected, "variable callbacks");

    bank.reset();
    const auto fixed = render(bank, input, { maximumBlockSize });
    const bool fixedPassed = compare(fixed, expected, "fixed callbacks");
    // Cover scheduled overlap-add across multiple partitions, including a
    // completely empty partition, a boundary tap and a trailing empty row.
    constexpr int channels = 4;
    constexpr int period = earlyPartitionSize(Qmin);
    constexpr int window = 773; // Exercise a playback boundary inside a collection frame.
    constexpr int length = 11 * period;
    const std::array<int, 6> taps { 0, period - 1, period, 3 * period, 3 * period + 1, 4 * period };
    std::vector<float> impulse(4 * period + 1);
    auto filters = std::make_shared<ScheduledConvolution::Filters>(channels, channels, period, window);
    juce::dsp::FFT fft(filters->fftOrder());
    juce::AudioBuffer<float> signal(channels, length), reference(channels, length);
    signal.clear();
    reference.clear();
    for (int ch = 0; ch < channels; ++ch)
        for (int i = 0; i < length; ++i)
            signal.setSample(ch, i, 0.1f * std::sin(static_cast<float>((ch + 1) * (i + 1)) * 0.017f));

    // The overlap of the final active frame must survive the silent gap.
    signal.clear(2 * period, 3 * period);
    for (const auto& route : routes) {
        for (const auto tap : taps) {
            const float coefficient = static_cast<float>(route.input + route.output + 1)
                * (tap % 2 == 0 ? 0.25f : -0.12f);
            impulse[static_cast<size_t>(tap)] = coefficient;
            const int shift = period + window + tap;
            reference.addFrom(route.output, shift, signal, route.input, 0, length - shift, coefficient);
        }
        filters->addRoute(route.input, route.output, impulse, fft);
    }
    ScheduledConvolution scheduled(filters);
    float maxError = 0.0f;
    for (const int blockSize : { 1, 67, 512, 2171 }) {
        scheduled.reset();
        for (int offset = 0; offset < length; offset += blockSize) {
            const int count = std::min(blockSize, length - offset);
            std::array<const float*, channels> in {};
            std::array<float*, channels> out {};
            juce::AudioBuffer<float> result(channels, count);
            for (int ch = 0; ch < channels; ++ch) {
                in[static_cast<size_t>(ch)] = signal.getReadPointer(ch, offset);
                out[static_cast<size_t>(ch)] = result.getWritePointer(ch);
            }
            scheduled.process(in.data(), out.data(), count);
            for (int ch = 0; ch < channels; ++ch) {
                for (int i = 0; i < count; ++i) {
                    const float error = result.getSample(ch, i) - reference.getSample(ch, offset + i);
                    if (!std::isfinite(error))
                        return 1;
                    maxError = std::max(maxError, std::abs(error));
                }
            }
        }
    }
    std::cout << "scheduled callbacks: max abs " << maxError << '\n';
    return variablePassed && fixedPassed && maxError < 2.0e-5f ? 0 : 1;
}
