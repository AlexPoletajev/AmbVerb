#pragma once

#include <juce_dsp/juce_dsp.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

#include "CompilationFlags.h"
#include "PortableDsp.hpp"

// Collect a frame, spread its transforms and products across the next
// frame, then play the result. Both the early reflections and the delayed
// part of the FDN correction can afford this latency within their delays.
class ScheduledConvolution
{
public:
    struct Filters
    {
        Filters(int channels, int partition) : Filters(channels, channels, partition) {}

        Filters(int numInputs, int numOutputs, int partition, int workWindow = 0)
            : inputs(numInputs), window(workWindow == 0 ? partition : workWindow),
              period(static_cast<size_t>(partition)), rows(static_cast<size_t>(numOutputs))
        {
            jassert(numInputs > 0 && numOutputs > 0 && juce::isPowerOfTwo(partition));
            jassert(window > 0 && window <= partition);
        }

        [[nodiscard]] int fftOrder() const noexcept
        {
            return juce::findHighestSetBit(static_cast<juce::uint32>(2 * period));
        }

        // Called only during filter design, in ascending input order per row.
        void addRoute(int input, int output, const std::vector<float>& impulse,
                      juce::dsp::FFT& designFft)
        {
            jassert(juce::isPositiveAndBelow(input, inputs));
            jassert(juce::isPositiveAndBelow(output, static_cast<int>(rows.size())));
            ambverb::dsp::partitionImpulse(impulse.data(), impulse.size(), 1.0f, period, designFft,
                [&](size_t offset, std::vector<float> bins) {
                    const int lag = static_cast<int>(offset);
                    rows[static_cast<size_t>(output)].push_back({ input, lag, std::move(bins) });
                    historyLength = std::max(historyLength, lag + 1);
                    ++products;
                });
        }

        struct Partition
        {
            int input;
            int lag;
            std::vector<float> bins;
        };
        const int inputs, window;
        const size_t period;
        std::vector<std::vector<Partition>> rows;
        int historyLength = 1;
        int products = 0;
    };

    explicit ScheduledConvolution(std::shared_ptr<const Filters> impulse)
        : filters(std::move(impulse)),
          inputs(filters->inputs), outputs(static_cast<int>(filters->rows.size())),
          frameSize(static_cast<int>(filters->period)),
          totalWork(filters->products + (inputs + outputs) * transformCost),
          fft(filters->fftOrder()),
          history(inputs * filters->historyLength, 2 * (frameSize + 1)),
          hasSignal(static_cast<size_t>(history.getNumChannels())),
          collecting(inputs, frameSize), previous(inputs, frameSize),
          playing(outputs, frameSize), next(outputs, frameSize), overlap(outputs, frameSize),
          scratch(4 * filters->period), accumulator(2 * (filters->period + 1))
    {
        reset();
    }

    [[nodiscard]] int latency() const noexcept { return frameSize + filters->window; }

    void reset() noexcept
    {
        for (auto* buffer : { &history, &collecting, &previous, &playing, &next, &overlap })
            buffer->clear();
        std::fill(hasSignal.begin(), hasSignal.end(), 0);
        position = historyHead = 0;
        startFrame();
    }

    void process(const float* const* input, float* const* output, int samples) noexcept
    {
        for (int offset = 0; offset < samples;) {
            // The output frame can start part-way through the collection
            // frame. Stop at that boundary before swapping playback buffers.
            const int window = filters->window;
            const bool computing = position < window;
            const int read = position - window + (computing ? frameSize : 0);
            const int count = std::min(samples - offset, (computing ? window : frameSize) - position);
            for (int ch = 0; ch < inputs; ++ch)
                std::copy_n(input[ch] + offset, count, collecting.getWritePointer(ch, position));
            for (int ch = 0; ch < outputs; ++ch)
                std::copy_n(playing.getReadPointer(ch, read), count, output[ch] + offset);

            offset += count;
            position += count;
            if (computing)
                advance(position * totalWork / window);
            if (position == window) {
                jassert(outputChannel == outputs);
                std::swap(playing, next);
            }
            if (position == frameSize) {
                std::swap(collecting, previous);
                position = 0;
                historyHead = historyHead == 0 ? filters->historyLength - 1 : historyHead - 1;
                startFrame();
            }
        }
    }

private:
    // Relative costs only control scheduling, never the numerical result.
    static constexpr int transformCost = 8;

    void startFrame() noexcept
    {
        inputChannel = outputChannel = work = 0;
        activeRow = false;
        product = 0;
        std::fill(accumulator.begin(), accumulator.end(), 0.0f);
    }

    void advance(int target) noexcept
    {
        while (work < target) {
            if (inputChannel < inputs) {
                const int slot = historyHead * inputs + inputChannel;
                const auto* samples = previous.getReadPointer(inputChannel);
                const bool present = std::any_of(samples, samples + frameSize,
                                                  [](float v) { return v != 0.0f; });
                hasSignal[static_cast<size_t>(slot)] = static_cast<std::uint8_t>(present);
                if (present) {
                    std::copy_n(samples, frameSize, scratch.data());
                    std::fill_n(scratch.data() + frameSize, frameSize, 0.0f);
                    fft.performRealOnlyForwardTransform(scratch.data(), true);
                    ambverb::dsp::split(scratch.data(), history.getWritePointer(slot), filters->period + 1);
                }
                ++inputChannel;
                work += transformCost;
                continue;
            }

            const auto& row = filters->rows[static_cast<size_t>(outputChannel)];
            if (product < row.size()) {
                const auto& part = row[product++];
                const int index = (historyHead + part.lag) % filters->historyLength;
                const int slot = index * inputs + part.input;
                if (hasSignal[static_cast<size_t>(slot)] != 0) {
                    ambverb::dsp::accumulate(history.getReadPointer(slot), part.bins.data(),
                                              accumulator.data(), filters->period + 1);
                    activeRow = true;
                }
                ++work;
                continue;
            }

            auto* nextFrame = next.getWritePointer(outputChannel);
            auto* remainder = overlap.getWritePointer(outputChannel);
            if (activeRow) {
                ambverb::dsp::interleave(accumulator.data(), scratch.data(), filters->period + 1);
                fft.performRealOnlyInverseTransform(scratch.data());
                juce::FloatVectorOperations::add(nextFrame, scratch.data(), remainder, frameSize);
                std::copy_n(scratch.data() + frameSize, frameSize, remainder);
                std::fill(accumulator.begin(), accumulator.end(), 0.0f);
            } else {
                // A silent frame may still overlap the previous frame's tail.
                std::copy_n(remainder, frameSize, nextFrame);
                std::fill_n(remainder, frameSize, 0.0f);
            }
            activeRow = false;
            ++outputChannel;
            product = 0;
            work += transformCost;
        }
    }

    std::shared_ptr<const Filters> filters;
    const int inputs, outputs, frameSize, totalWork;
    juce::dsp::FFT fft;
    juce::AudioBuffer<float> history;
    std::vector<std::uint8_t> hasSignal;
    juce::AudioBuffer<float> collecting, previous, playing, next, overlap;
    bool activeRow = false;
    std::vector<float> scratch, accumulator;
    int position = 0, historyHead = 0, inputChannel = 0, outputChannel = 0, work = 0;
    size_t product = 0;
};
