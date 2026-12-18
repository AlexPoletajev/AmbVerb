#pragma once

#include "EarlyReflections.hpp"
#include <BinaryData.h>

#include <array>
#include <cmath>
#include <iostream>
#include <locale>
#include <sstream>
#include <stdexcept>

// An independent reference for the new degrees. Sample the *continuous*
// frequency-dependent rotation instead of expanding any Bessel coefficients.
// With Q=400 the X/Y/Z spacings are 19/13/10 multiples of 40 samples, so a
// 2048-point inverse transform covers +/-40960 samples without folding.
namespace rotation_test
{
using Vector = std::array<double, MaxAmbisonicsChannels>;
using Matrix = std::array<Vector, MaxAmbisonicsChannels>;

inline Matrix read(const char* text, int bytes)
{
    Matrix matrix {};
    std::istringstream input(std::string(text, static_cast<size_t>(bytes)));
    input.imbue(std::locale::classic());
    for (auto& row : matrix)
        for (auto& value : row)
            if (!(input >> value))
                throw std::runtime_error("Cannot read reference rotation");
    return matrix;
}

inline Vector multiply(const Matrix& matrix, const Vector& input)
{
    Vector result {};
    for (size_t i = 16; i < result.size(); ++i)
        for (size_t j = 16; j < input.size(); ++j)
            result[i] += matrix[i][j] * input[j];
    return result;
}

inline Vector rotate(const Vector& input, double phase)
{
    Vector result {};
    const double angle = juce::degreesToRadians(80.0) * std::cos(phase);
    for (int degree = 4; degree <= 7; ++degree) {
        const int centre = degree * (degree + 1);
        for (int m = -degree; m <= degree; ++m) {
            const auto index = static_cast<size_t>(centre + m);
            result[index] = std::cos(m * angle) * input[index]
                          - std::sin(m * angle) * input[static_cast<size_t>(centre - m)];
        }
    }
    return result;
}

inline void check()
{
    const auto x = read(BinaryData::Rxz7_1, BinaryData::Rxz7_1Size);
    const auto inverseX = read(BinaryData::Rxz7_2, BinaryData::Rxz7_2Size);
    const auto y = read(BinaryData::Ryz7_1, BinaryData::Ryz7_1Size);
    const auto inverseY = read(BinaryData::Ryz7_2, BinaryData::Ryz7_2Size);

    constexpr int n = 2048, grid = 40, channels = 64;
    constexpr int samples = n / 2 * grid;
    ScheduledConvolution convolution(designEarlyReflections(7, 400));
    const int centre = convolution.latency() + 11;
    juce::AudioBuffer<float> impulses(channels, samples + centre);
    juce::AudioBuffer<float> measured(channels, samples + centre);
    juce::AudioBuffer<float> reference(channels, 2 * n);
    impulses.clear();
    reference.clear();
    Vector input {};
    for (int ch : { 24, 35, 48, 63 }) {
        input[static_cast<size_t>(ch)] = 1.0;
        impulses.setSample(ch, 0, 1.0f);
    }
    convolution.process(impulses.getArrayOfReadPointers(), measured.getArrayOfWritePointers(),
                        measured.getNumSamples());

    for (int k = 0; k <= n / 2; ++k) {
        const double phase = juce::MathConstants<double>::twoPi * k / n;
        auto v = multiply(x, rotate(multiply(inverseX, input), 19 * phase));
        v = multiply(y, rotate(multiply(inverseY, v), 13 * phase));
        v = rotate(v, 10 * phase);
        for (int ch = 16; ch < channels; ++ch)
            reference.setSample(ch, 2 * k, static_cast<float>(v[static_cast<size_t>(ch)] * 0.25));
    }

    juce::dsp::FFT inverse(11);
    for (int degree = 4; degree <= 7; ++degree) {
        double energy = 0.0, difference = 0.0;
        for (int ch = degree * degree; ch < (degree + 1) * (degree + 1); ++ch) {
            auto* exact = reference.getWritePointer(ch);
            inverse.performRealOnlyInverseTransform(exact);
            const auto* actual = measured.getReadPointer(ch);
            for (int i = 0; i < measured.getNumSamples(); ++i) {
                const int offset = i - centre;
                const double expected = offset >= 0 && offset % grid == 0 ? exact[offset / grid] : 0.0;
                const double delta = expected - actual[i];
                energy += expected * expected;
                difference += delta * delta;
            }
        }
        const double relative = std::sqrt(difference / energy);
        std::cout << "Degree " << degree << " relative rotation error " << relative << '\n';
        if (!(relative < 0.005))
            throw std::runtime_error("Early response differs from the continuous three-axis rotation");
    }
}
}
