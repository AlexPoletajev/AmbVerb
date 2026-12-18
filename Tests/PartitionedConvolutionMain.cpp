#include "PartitionedConvolution.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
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

// DC and Nyquist share one storage slot but must never cross-multiply.
// Exercise a single product followed by a pair, including the small FFTs.
static bool checkPackedSpectrum()
{
    using namespace ambverb::dsp;
    for (size_t n : { 1u, 2u, 4u, 64u, 512u, 1024u, 2048u }) {
        std::vector<float> x(2 * n + 2), h(x.size()), out(x.size());
        for (size_t i = 0; i <= n; ++i) {
            x[2 * i] = 2.0f;
            h[2 * i] = -3.0f;
            if (i > 0 && i < n) {
                x[2 * i + 1] = -1.0f;
                h[2 * i + 1] = 4.0f;
            }
        }
        x[2 * n] = -5.0f;
        h[2 * n] = 7.0f;
        std::vector<float> a(2 * n), b(2 * n), result(2 * n);
        split(x.data(), a.data(), n);
        split(h.data(), b.data(), n);
        const Product pair[] { { a.data(), b.data() }, { b.data(), a.data() } };
        accumulate<1>(pair, result.data(), n);
        accumulate<2>(pair, result.data(), n);
        interleave(result.data(), out.data(), n);
        for (size_t i = 0; i <= n; ++i) {
            const float real = i == 0 ? -18.f : (i == n ? -105.f : -6.f);
            const float imag = i == 0 || i == n ? 0.f : 33.f;
            if (!juce::exactlyEqual(out[2 * i], real) || !juce::exactlyEqual(out[2 * i + 1], imag))
                return false;
        }
    }
    return true;
}

#if defined(AMBVERB_PARALLEL_TEST)
// Hold the first wake-up to simulate a worker that is descheduled across
// multiple ring wraps. Only this test driver waits for the worker.
struct ParallelTest
{
    static bool run()
    {
        constexpr int channels = 4, period = 256;
        auto filters = std::make_shared<ScheduledConvolution::Filters>(channels, channels, period, 215);
        juce::dsp::FFT designer(filters->fftOrder());
        for (int ch = 0; ch < channels; ++ch) {
            for (int in = 0; in < channels; ++in) {
                auto impulse = makeImpulse(2 * in + ch, 13 + in, 0.1f * static_cast<float>(ch + 1));
                impulse.resize(5 * period);
                filters->addRoute(in, ch, impulse, designer);
            }
        }
        ScheduledConvolution reference(filters), parallel(filters, true);
        auto* worker = parallel.helper.get();
        if (!worker)
            return false;
        const auto waitForReady = [&] {
            for (int i = 0; i < 2000; ++i) {
                if (worker->completed.load(std::memory_order_acquire) == channels)
                    return true;
                juce::Thread::sleep(1);
            }
            return false;
        };
        juce::Random random(1307);
        juce::AudioBuffer<float> in(channels, 3 * period), a(channels, 3 * period), b(channels, 3 * period);
        auto check = [&](int count, bool silent = false) {
            for (int ch = 0; ch < channels; ++ch)
                for (int i = 0; i < count; ++i)
                    in.setSample(ch, i, silent ? 0.f : random.nextFloat() - 0.5f);
            reference.process(in.getArrayOfReadPointers(), a.getArrayOfWritePointers(), count);
            parallel.process(in.getArrayOfReadPointers(), b.getArrayOfWritePointers(), count);
            for (int ch = 0; ch < channels; ++ch)
                if (std::memcmp(a.getReadPointer(ch), b.getReadPointer(ch),
                                sizeof(float) * static_cast<size_t>(count)) != 0)
                    return false;
            return true;
        };

        // Force fully prefetched rows, then make the live history wrap
        // while a job still owns its original snapshot.
        for (int i = 0; i < 8; ++i)
            if (!check(period) || !parallel.submitted || !waitForReady())
                return false;
        if (!check(128) || parallel.audio.bases[parallel.audio.head] != worker->task.bases[parallel.audio.head])
            return false;
        worker->deferWake = true;
        if (!check(128) || !parallel.submitted)
            return false;
        for (int i = 0; i < 15; ++i)
            if (!check(period) || parallel.submitted)
                return false;
        reference.reset();
        parallel.reset();
        if (!check(2 * period + 37) || parallel.submitted)
            return false;
        worker->deferWake = false;
        semaphore_signal(worker->wake);
        if (!waitForReady() || !check(period - 37) || !parallel.submitted || !waitForReady())
            return false;

        // Also let a job finish when the audio thread has already processed
        // part of its first row. The committed row must include overlap once.
        worker->deferWake = true;
        if (!check(period) || !parallel.submitted || !check(64) || parallel.audio.product == 0)
            return false;
        worker->deferWake = false;
        semaphore_signal(worker->wake);
        if (!waitForReady() || !check(period - 64))
            return false;
        // The helper may skip committed rows and then resume at the
        // next row. Verify the resulting overlap on subsequent blocks.
        if (!waitForReady())
            return false;
        worker->deferWake = true;
        if (!check(period) || !parallel.submitted || !check(140))
            return false;
        const int done = worker->consumed.load();
        if (done == 0 || done >= channels || done != parallel.outputChannel)
            return false;
        worker->deferWake = false;
        semaphore_signal(worker->wake);
        if (!waitForReady() || !check(period - 140))
            return false;
        for (int i = 0; i < 1000; ++i) {
            if (i % 79 == 0) {
                reference.reset();
                parallel.reset();
            }
            if (!check(1 + random.nextInt(3 * period), i % 23 < 6))
                return false;
        }
        // A one-input correction bank has a different channel count on
        // each side. Exercise the delayed start with a full-size window,
        // including teardown both before and after the first wake.
        constexpr int large = 1024;
        auto correction = std::make_shared<ScheduledConvolution::Filters>(1, channels, large);
        juce::dsp::FFT fft(correction->fftOrder());
        for (int ch = 0; ch < channels; ++ch)
            correction->addRoute(0, ch, makeImpulse(ch, 9 + ch, 0.12f), fft);
        for (int trial = 0; trial < 12; ++trial) {
            ScheduledConvolution direct(correction), other(correction, true);
            if (!other.helper)
                return false;
            other.helper->deferWake = trial % 2 == 0;
            for (int i = 0; i < (trial < 2 ? 8 : 33); ++i) {
                for (int j = 0; j < 128; ++j)
                    in.setSample(0, j, random.nextFloat() - 0.5f);
                direct.process(in.getArrayOfReadPointers(), a.getArrayOfWritePointers(), 128);
                other.process(in.getArrayOfReadPointers(), b.getArrayOfWritePointers(), 128);
                for (int ch = 0; ch < channels; ++ch)
                    if (std::memcmp(a.getReadPointer(ch), b.getReadPointer(ch), 128 * sizeof(float)))
                        return false;
            }
        }
        std::cout << "Parallel prefetch, fallback, delayed publication and reset: bit-exact\n";
        return true;
    }
};
#endif

int main()
{
   #if defined(AMBVERB_PARALLEL_TEST)
    if (!ParallelTest::run()) {
        std::cerr << "Parallel convolution test failed\n";
        return 1;
    }
   #endif
    if (!checkPackedSpectrum()) {
        std::cerr << "Packed complex products failed\n";
        return 1;
    }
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
