//
//  FeedbackDelayNetwork.cpp
//  AmbVerb
//
//  Created by Alexander Poletajev on 30/11/23.
//  Copyright © 2023 Alexander Poletajev. All rights reserved.
//

#include "FeedbackDelayNetwork.hpp"

#include <algorithm>
#include <cmath>

namespace
{
const std::vector<int>& delayPrimes()
{
    static const auto primes = [] {
        std::vector<int> result;
        constexpr int upper = static_cast<int>(MaxRoomsize * WindowStartsAt_xRoomsize);
        for (int candidate = MinRoomsize; result.empty() || result.back() < upper; ++candidate) {
            int divisor = 2;
            while (divisor * divisor <= candidate && candidate % divisor != 0)
                ++divisor;
            if (divisor * divisor > candidate)
                result.push_back(candidate);
        }
        return result;
    }();
    return primes;
}

template <size_t count>
void hadamardTransform(std::array<float, count>& values) noexcept
{
    static_assert((count & (count - 1)) == 0);
    for (size_t half = 1; half < count; half *= 2) {
        for (size_t base = 0; base < count; base += 2 * half) {
            for (size_t offset = 0; offset < half; ++offset) {
                const float left = values[base + offset];
                const float right = values[base + offset + half];
                values[base + offset] = left + right;
                values[base + offset + half] = left - right;
            }
        }
    }
}
}

FDN::Design FDN::design(int numLines, double sampleRate, float roomSize, float t60, float ratio)
{
    Design result {};
    const auto& primes = delayPrimes();
    const auto first = std::lower_bound(primes.begin(), primes.end(), static_cast<int>(roomSize));
    const auto last = std::lower_bound(first, primes.end(), wetOnset(roomSize));
    // At very short, dark settings the ideal pole can round to exactly
    // one. Bound the filter's own decay by the requested T60 so a ringing
    // line inherited during an edit cannot get stuck at a DC offset.
    const double limit = std::pow(10.0, -3.0 / (t60 * sampleRate));
    int previousDelay = 0;
    for (int i = 0; i < numLines; ++i) {
        const auto prime = first[(last - first) * i / (numLines - 1)];
        // Keep delays distinct even after rounding at low sample rates.
        const int delay = std::max(previousDelay + 1,
                                   static_cast<int>(std::lround(prime * (sampleRate / 44100.0))));
        previousDelay = delay;
        auto& line = result[static_cast<size_t>(i)];
        line.delay = delay;
        const double low = std::pow(10.0, -3.0 * delay / (t60 * sampleRate));
        const double high = std::pow(10.0, -3.0 * delay / (t60 * ratio * sampleRate));
        line.pole = std::min(limit, (low - high) / (low + high));
        line.gain = low * (1.0 - line.pole);
    }
    return result;
}

FDN::FDN(int channels, double sampleRate, float roomSize, float t60, float ratio)
    : numChannels(channels), numLines(delayLineCount(channels)),
      history(static_cast<size_t>(2 * correctionPartitionSize(sampleRate, roomSize))),
      correctionOutput(channels, MaxChunkSize)
{
    juce::ScopedNoDenormals noDenormals;
    const auto settings = design(numLines, sampleRate, roomSize, t60, ratio);
    for (int i = 0; i < numLines; ++i) {
        const auto& params = settings[static_cast<size_t>(i)];
        auto& line = lines[static_cast<size_t>(i)];
        line.delay.resize(static_cast<size_t>(params.delay));
        line.pole = params.pole;
        line.gain = params.gain;
        line.endGain = line.gain * std::pow(line.pole, static_cast<double>(history.size()));
    }
    designCorrection(roomSize);
}

float FDN::dampingGain() const noexcept
{
    return static_cast<float>(lines[static_cast<size_t>(numLines - 1)].gain);
}

float FDN::dampingPole() const noexcept
{
    return static_cast<float>(lines[static_cast<size_t>(numLines - 1)].pole);
}

void FDN::reset() noexcept
{
    for (auto& line : lines) {
        std::fill(line.delay.begin(), line.delay.end(), 0.0f);
        line.cursor = 0;
        line.previous = 0.0f;
        line.head = 0.0;
    }
    historyPos = 0;
    std::fill(history.begin(), history.end(), 0.0f);
    correction->reset();
}

// Decay and damping changes do not change the delay lengths. Seed the
// preallocated replacement with the ringing field, keeping its new gains
// and poles. The onset correction refills independently before the fade.
void FDN::copyTailFrom(const FDN& source) noexcept
{
    jassert(numLines == source.numLines);
    for (size_t i = 0; i < static_cast<size_t>(numLines); ++i) {
        const auto& from = source.lines[i];
        auto& to = lines[i];
        jassert(to.delay.size() == from.delay.size());
        std::copy(from.delay.begin(), from.delay.end(), to.delay.begin());
        to.cursor = from.cursor;
        to.previous = from.previous;
    }
}

template <int count>
void FDN::renderNetwork(const float* w, float* const* output, int samples) noexcept
{
    const float feedbackGain = 0.999999f / std::sqrt(static_cast<float>(count));
    std::array<float, count> values {};
    for (int sample = 0; sample < samples; ++sample) {
        for (size_t i = 0; i < values.size(); ++i)
            values[i] = lines[i].delay[lines[i].cursor];

        hadamardTransform(values);
        for (size_t i = 0; i < values.size(); ++i) {
            auto& line = lines[i];
            const float input = values[i] * feedbackGain + w[sample];
            line.previous = static_cast<float>(input * line.gain + line.previous * line.pole);
            line.delay[line.cursor] = line.previous;
            if (++line.cursor == line.delay.size())
                line.cursor = 0;
        }
        for (int ch = 0; ch < numChannels; ++ch)
            output[ch][sample] = lines[static_cast<size_t>(ch)].previous;
    }
}

void FDN::render(const float* w, float* const* output, int samples) noexcept
{
    switch (numLines) {
        case 16: renderNetwork<16>(w, output, samples); break;
        case 32: renderNetwork<32>(w, output, samples); break;
        case 64: renderNetwork<64>(w, output, samples); break;
        default: jassertfalse; break;
    }
}

void FDN::designCorrection(float roomSize)
{
    const auto [start, end, length] = returnWindow(roomSize, numLines);

    std::vector<float> impulse(static_cast<size_t>(length));
    impulse.front() = 1.0f;
    juce::AudioBuffer<float> response(numChannels, length);
    render(impulse.data(), response.getArrayOfWritePointers(), length);
    for (int sample = start; sample < length; ++sample) {
        const float fraction = static_cast<float>(sample - start) / static_cast<float>(end - start - 1);
        const float window = 1.0f - (std::sin(-juce::MathConstants<float>::halfPi
            + juce::MathConstants<float>::pi * fraction) + 1.0f) * 0.5f;
        for (int ch = 0; ch < numChannels; ++ch)
            response.getWritePointer(ch)[sample] *= window;
    }
    // Until the first delay returns, the network impulse response is
    // exactly the damping filter g*p^n in each line. Evaluate that prefix
    // directly. Its length pays for the scheduled convolution of the rest.
    const int prefix = static_cast<int>(history.size());
    jassert(history.size() <= lines.front().delay.size() && prefix <= start);
    auto filters = std::make_shared<ScheduledConvolution::Filters>(1, numChannels, prefix / 2);
    juce::dsp::FFT fft(filters->fftOrder());
    for (int ch = 0; ch < numChannels; ++ch) {
        const auto* data = response.getReadPointer(ch);
        impulse.assign(data + prefix, data + length);
        filters->addRoute(0, ch, impulse, fft);
    }
    correction = std::make_unique<ScheduledConvolution>(filters);
    reset();
}

void FDN::process(const float* w, float* const* output, int samples) noexcept
{
    jassert(samples <= MaxChunkSize);
    render(w, output, samples);
    const float* input[] { w };
    correction->process(input, correctionOutput.getArrayOfWritePointers(), samples);
    for (int i = 0; i < samples; ++i) {
        delayed[static_cast<size_t>(i)] = history[historyPos];
        history[historyPos] = w[i];
        if (++historyPos == history.size())
            historyPos = 0;
    }

    // Subtracting g*p^prefix times the delayed input makes the one-pole
    // response finite, with no double counting at the partition boundary.
    for (int ch = 0; ch < numChannels; ++ch) {
        auto& line = lines[static_cast<size_t>(ch)];
        const auto* remainder = correctionOutput.getReadPointer(ch);
        auto* out = output[ch];
        double head = line.head;
        for (int i = 0; i < samples; ++i) {
            head = w[i] * line.gain + head * line.pole - delayed[static_cast<size_t>(i)] * line.endGain;
            out[i] -= static_cast<float>(head) + remainder[i];
        }
        line.head = head;
    }
}
