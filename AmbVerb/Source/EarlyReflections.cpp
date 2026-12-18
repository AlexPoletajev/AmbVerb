//
//  EarlyReflections.cpp
//  AmbVerb
//
//  Created by Alexander Poletajev on 30/11/23.
//  Copyright © 2023 Alexander Poletajev. All rights reserved.
//

#include "EarlyReflections.hpp"
#include <BinaryData.h>

#include <array>
#include <cmath>
#if AMBVERB_DSP_WORKERS > 0
 #include <future>
#endif
#include <limits>
#include <locale>
#include <mutex>
#include <sstream>
#include <stdexcept>

namespace
{
// At 80 degrees the |m|=7 rotation would discard 25.5% of its energy
// with the original eight sidebands. Increasing by two per extra degree
// bounds this loss below 4e-6 for every supported |m|, including order 3.
constexpr int sidebands(int degree) noexcept
{
    return Trunc + 2 * std::max(0, degree - ReferenceOrder);
}
constexpr int width = 2 * MaxAmbisonicsOrder + 1;
using Matrix = float[MaxAmbisonicsChannels][MaxAmbisonicsChannels];
using Block = float[width][width];
using Rotation = Block[sidebands(MaxAmbisonicsOrder) + 1];

// The lower-degree ACN blocks of the order-seven files contain the entire
// corresponding lower-order transform. Check the assumption before using it.
struct Basis
{
    Matrix x {}, inverseX {}, y {}, inverseY {};

    static void read(const char* data, int bytes, Matrix& matrix)
    {
        std::istringstream input { std::string(data, static_cast<size_t>(bytes)) };
        input.imbue(std::locale::classic());
        for (auto& row : matrix)
            for (float& value : row)
                if (!(input >> value) || !std::isfinite(value))
                    throw std::runtime_error("Invalid AmbVerb rotation data");

        if (!(input >> std::ws).eof())
            throw std::runtime_error("Unexpected trailing AmbVerb rotation data");
    }

    static void validate(const Matrix& forward, const Matrix& inverse)
    {
        for (int i = 0; i < MaxAmbisonicsChannels; ++i) {
            for (int j = 0; j < MaxAmbisonicsChannels; ++j) {
                const bool distinct = static_cast<int>(std::sqrt(i)) != static_cast<int>(std::sqrt(j));
                if (distinct && (forward[i][j] != 0.0f || inverse[i][j] != 0.0f))
                    throw std::runtime_error("AmbVerb rotation mixes ACN degrees");

                double value = 0.0;
                for (int k = 0; k < MaxAmbisonicsChannels; ++k)
                    value += static_cast<double>(forward[i][k]) * inverse[k][j];
                if (std::abs(value - (i == j ? 1.0 : 0.0)) > 1.0e-6)
                    throw std::runtime_error("AmbVerb rotation inverse mismatch");
            }
        }
    }

    Basis()
    {
        read(BinaryData::Rxz7_1, BinaryData::Rxz7_1Size, x);
        read(BinaryData::Rxz7_2, BinaryData::Rxz7_2Size, inverseX);
        read(BinaryData::Ryz7_1, BinaryData::Ryz7_1Size, y);
        read(BinaryData::Ryz7_2, BinaryData::Ryz7_2Size, inverseY);
        validate(x, inverseX);
        validate(y, inverseY);
    }
};

// Integer-order series for the small arguments used here (up to 7 * 80 degrees).
double integerBesselJ(int order, double argument) noexcept
{
    const double halfArgument = 0.5 * argument;
    double term = 1.0;
    for (int i = 1; i <= order; ++i)
        term *= halfArgument / i;

    double result = term;
    for (int k = 1; k <= 64; ++k) {
        term *= -(halfArgument * halfArgument) / (k * (order + k));
        result += term;
        if (std::abs(term) <= std::numeric_limits<double>::epsilon() * std::max(1.0, std::abs(result)))
            break;
    }
    return result;
}

void rotateBasis(const Block& z, const Matrix& forward, const Matrix& inverse,
                 int base, int size, Block& result)
{
    Block intermediate {};
    for (int i = 0; i < size; ++i)
        for (int k = 0; k < size; ++k)
            for (int j = 0; j < size; ++j)
                intermediate[i][j] += forward[base + i][base + k] * z[k][j];

    for (int i = 0; i < size; ++i)
        for (int k = 0; k < size; ++k)
            for (int j = 0; j < size; ++j)
                result[i][j] += intermediate[i][k] * inverse[base + k][base + j];
}

const Basis& rotationBasis()
{
    static const Basis basis;
    return basis;
}

template <class Emit>
void addDegree(int degree, int q, Emit&& emit)
{
    const auto& basis = rotationBasis();
    const int base = degree * degree;
    const int size = 2 * degree + 1;
    const auto phi = juce::degreesToRadians(80.0f);
    const int dx = static_cast<int>(static_cast<float>(q) * Qx);
    const int dy = static_cast<int>(static_cast<float>(q) * Qy);

    // The coefficients at positive and negative offsets are equal. Compute
    // each absolute offset once, then reuse it for both sides of the impulse.
    const int radius = sidebands(degree);
    const int axis = radius + 1;
    Rotation x {}, y {}, z {};
    for (int k = 0; k <= radius; ++k) {
        const float sign = (k / 2) % 2 == 0 ? 1.0f : -1.0f;
        for (int m = -degree; m <= degree; ++m) {
            const float coefficient = sign * static_cast<float>(
                integerBesselJ(k, static_cast<float>(std::abs(m)) * phi));
            if (k % 2 == 0)
                z[k][degree + m][degree + m] = coefficient;
            else if (m != 0)
                z[k][degree + m][degree - m] = m < 0 ? coefficient : -coefficient;
        }
        rotateBasis(z[k], basis.x, basis.inverseX, base, size, x[k]);
        rotateBasis(z[k], basis.y, basis.inverseY, base, size, y[k]);
    }

    // Z has at most one nonzero entry per row and tap. Cache Y * X for
    // each pair of offsets so applying Z needs only a lookup and a scale.
    std::vector<float> yx(static_cast<size_t>(axis * axis * size * size));
    for (int iy = 0; iy < axis; ++iy) {
        for (int ix = 0; ix < axis; ++ix) {
            auto* product = yx.data() + (iy * axis + ix) * size * size;
            for (int row = 0; row < size; ++row)
                for (int k = 0; k < size; ++k)
                    for (int col = 0; col < size; ++col)
                        product[row * size + col] += y[iy][row][k] * x[ix][k][col];
        }
    }

    // Rounding X and Y independently can put the nominal crop one sample
    // past the rotation centre (e.g. Q=202), dropping the entire W route.
    // Keep the odd phase and move the crop back two samples in those cases.
    const int origin = Trunc * (dx + dy + q);
    const int crop = std::min((reflectionLength(q) - 11) | 1, origin - 1);
    const int centre = origin - crop;
    const int length = centre + radius * (dx + dy + q) + 1;
    const int limit = degree <= ReferenceOrder ? std::min(length, 16384 - crop) : length;
    std::vector<float> impulse;
    for (int row = 0; row < size; ++row) {
        for (int col = 0; col < size; ++col) {
            impulse.assign(static_cast<size_t>(limit), 0.0f);
            for (int iz = -radius; iz <= radius; ++iz) {
                const int index = iz % 2 == 0 ? row : size - 1 - row;
                const float amplitude = 0.25f * z[std::abs(iz)][row][index];
                if (amplitude == 0.0f)
                    continue;
                for (int iy = -radius; iy <= radius; ++iy) {
                    const int start = centre + iz * q + iy * dy;
                    const auto* data = yx.data() + std::abs(iy) * axis * size * size + index * size + col;
                    for (int ix = -radius; ix <= radius; ++ix) {
                        const int position = start + ix * dx;
                        if (position >= 0 && position < limit)
                            impulse[static_cast<size_t>(position)] += amplitude * data[std::abs(ix) * size * size];
                    }
                }
            }

            // Avoid storing partitions made up entirely of tiny products
            // of high-order coefficients. Limit discarded tail energy to
            // -100 dB relative to this particular route.
            if (degree > ReferenceOrder) {
                double energy = 0.0;
                for (float v : impulse)
                    energy += static_cast<double>(v) * v;
                double available = energy * 1.0e-10;
                while (!impulse.empty()) {
                    const double v = impulse.back();
                    available -= v * v;
                    if (available < 0.0)
                        break;
                    impulse.pop_back();
                }
            }
            emit(base + col, base + row, impulse);
        }
    }
}
}

std::shared_ptr<const ScheduledConvolution::Filters> designEarlyReflections(int order, int q, bool parallel)
{
    if (order < MinAmbisonicsOrder || order > MaxAmbisonicsOrder || q < Qmin || q > Qmax)
        throw std::invalid_argument("Unsupported AmbVerb order or reflection spacing");

    // The spectra are immutable, whereas every processor needs its own
    // input history and overlap. Only preparation and the worker touch this
    // cache. Weak references release the large bins with the last user.
    using Bank = const ScheduledConvolution::Filters;
    static std::array<std::weak_ptr<Bank>, (MaxAmbisonicsOrder + 1) * (Qmax - Qmin + 1)> cache;
    static std::mutex cacheLock;
    auto& entry = cache[static_cast<size_t>(order * (Qmax - Qmin + 1) + q - Qmin)];
    {
        const std::lock_guard<std::mutex> guard(cacheLock);
        if (auto existing = entry.lock())
            return existing;
    }

    const int channels = channelCountForOrder(order);
    using Filters = ScheduledConvolution::Filters;
    const auto design = [channels, q](int first, int last) {
        auto result = std::make_shared<Filters>(
            channels, channels, earlyPartitionSize(q), earlyWorkWindow(q));
        juce::dsp::FFT fft(result->fftOrder());
        for (int degree = first; degree <= last; ++degree)
            addDegree(degree, q, [&](int input, int output, const std::vector<float>& impulse) {
                result->addRoute(input, output, impulse, fft);
            });
        return result;
    };

   #if AMBVERB_DSP_WORKERS > 0
    // Degree seven alone costs about as much as the lower degrees together.
    // Its rows are disjoint. Only the room builder joins this work, before
    // publication. std::async may defer when a thread is unavailable.
    std::future<std::shared_ptr<Filters>> upper;
    if (parallel && order == MaxAmbisonicsOrder)
        upper = std::async(design, order, order);
    auto filters = design(0, upper.valid() ? order - 1 : order);
    if (upper.valid()) {
        auto last = upper.get();
        for (size_t i = static_cast<size_t>(order * order); i < filters->rows.size(); ++i)
            filters->rows[i].swap(last->rows[i]);
        filters->historyLength = std::max(filters->historyLength, last->historyLength);
        filters->products += last->products;
    }
   #else
    juce::ignoreUnused(parallel);
    auto filters = design(0, order);
   #endif

    const std::lock_guard<std::mutex> guard(cacheLock);
    if (auto existing = entry.lock())
        return existing;
    entry = filters;
    return filters;
}

EarlyProbe designEarlyProbe(int q)
{
    if (q < Qmin || q > Qmax)
        throw std::invalid_argument("Unsupported AmbVerb probe spacing");

    EarlyProbe probe;
    for (int degree = 0; degree <= 1; ++degree)
        addDegree(degree, q, [&](int input, int output, const std::vector<float>& impulse) {
            if (input < 2)
                probe[static_cast<size_t>(output)] = impulse;
        });
    return probe;
}
