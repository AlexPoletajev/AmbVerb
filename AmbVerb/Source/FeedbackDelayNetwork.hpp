#pragma once

#include <array>
#include <vector>

#include "CompilationFlags.h"
#include "PartitionedConvolution.hpp"

// One W input, one distinct delay tap per ACN output. Each configuration
// owns its history and correction filter, including during room transitions.
class FDN
{
public:
    struct LineDesign
    {
        int delay = 0;
        double gain = 0.0, pole = 0.0;
    };

    using Design = std::array<LineDesign, MaxAmbisonicsChannels>;
    // Pure coefficients, also used to draw the frequency-dependent decay.
    static Design design(int numLines, double sampleRate, float roomSize, float t60, float ratio);

    FDN(int channels, double sampleRate, float roomSize, float t60, float ratio, bool parallel = false);
    void reset() noexcept;
    void copyTailFrom(const FDN& source) noexcept;
    void process(const float* w, float* const* output, int samples) noexcept;
    [[nodiscard]] float dampingGain() const noexcept;
    [[nodiscard]] float dampingPole() const noexcept;

private:
    struct Line
    {
        std::vector<float> delay;
        size_t cursor = 0;
        float previous = 0.0f;
        double gain = 0.0, pole = 0.0;
        double head = 0.0, endGain = 0.0;
    };

    template <int count>
    void renderNetwork(const float* w, float* const* output, int samples) noexcept;
    void renderBlock(const float* w, float* const* output, int offset) noexcept;
    void render(const float* w, float* const* output, int samples) noexcept;
    void designCorrection(float roomSize, bool parallel);

    const int numChannels, numLines;
    std::array<Line, MaxAmbisonicsChannels> lines;
    std::unique_ptr<ScheduledConvolution> correction;
    std::vector<float> history;
    std::array<float, MaxChunkSize> delayed {};
    size_t historyPos = 0;
    juce::AudioBuffer<float> correctionOutput;
    static constexpr int blockLines = 64, blockLength = 64;
    // Keep this workspace off the audio stack.
    alignas(64) float taps[blockLines][blockLength] {};
};
