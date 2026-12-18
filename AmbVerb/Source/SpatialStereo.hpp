#pragma once

#include "CompilationFlags.h"
#include "SpatialScene.hpp"

namespace ambverb::spatial
{
static_assert(MaxAmbisonicsChannels == 64);
using Field = std::array<float, 64>;
struct Vector
{
    float x, y, z;
    Vector operator-(Vector b) const noexcept { return { x-b.x, y-b.y, z-b.z }; }
    float dot(Vector b) const noexcept { return x*b.x + y*b.y + z*b.z; }
    float length() const noexcept { return std::sqrt(dot(*this)); }
};

inline Vector bearing(float angle) noexcept { return { std::sin(angle), std::cos(angle), 0 }; }

// Real ACN/SN3D, omnidirectional W, then left, up, forward. Apply a
// spherical Gaussian to the source with angular width atan(radius / range).
inline Field encode(Vector v, float radius) noexcept
{
    const float range = v.length();
    const float a = std::atan2(-v.x, v.y);
    const float z = range > 0.f ? v.z / range : 0.f;
    const float r = std::sqrt(std::max(0.f, 1.f-z*z));
    const float sigma = std::atan2(radius, range);
    Field result {};
    float p[8][8] {};
    p[0][0] = 1.f;
    for (int m = 0; m <= 7; ++m) {
        const float mf = static_cast<float>(m);
        if (m > 0)
            p[m][m] = (2.f*mf-1.f)*r*p[m-1][m-1];
        if (m < 7)
            p[m+1][m] = (2.f*mf+1.f)*z*p[m][m];
        for (int n = m+2; n <= 7; ++n) {
            const float nf = static_cast<float>(n);
            p[n][m] = ((2.f*nf-1.f)*z*p[n-1][m] - (nf+mf-1.f)*p[n-2][m]) / (nf-mf);
        }
    }
    for (int n = 0; n <= 7; ++n) {
        const float nf = static_cast<float>(n);
        const float spread = n == 0 ? 1.f : std::min(1.f, range * 10.f)
            * std::exp(-.5f*nf*(nf+1.f)*sigma*sigma);
        const size_t centre = static_cast<size_t>(n*(n+1));
        result[centre] = spread*p[n][0];
        float ratio = 2.f;
        for (int m = 1; m <= n; ++m) {
            ratio /= static_cast<float>((n-m+1)*(n+m));
            const float scale = spread * std::sqrt(ratio) * p[n][m];
            result[centre-static_cast<size_t>(m)] = scale * std::sin(a*static_cast<float>(m));
            result[centre+static_cast<size_t>(m)] = scale * std::cos(a*static_cast<float>(m));
        }
    }
    return result;
}

// Integrate the microphone pattern over the same source distribution.
// Legendre coefficients of ((1+x)/2)^k are (2n+1) k!^2/((k-n)!(k+n+1)!).
inline float directPickup(Vector delta, Vector aim, float radius, float focus) noexcept
{
    const float distance = delta.length();
    const float x = distance > 0.f ? delta.dot(aim) / distance : 0.f;
    const float width = std::atan2(radius, distance);
    const auto integral = [=](int k) {
        const float kf = static_cast<float>(k);
        float a = 1.f / (kf+1.f), sum = a, p = 1.f, last = 0.f;
        for (int n = 1; n <= k; ++n) {
            const float nf = static_cast<float>(n);
            a *= (kf-nf+1.f) / (kf+nf+1.f);
            const float next = ((2.f*nf-1.f)*x*p - (nf-1.f)*last) / nf;
            last = p;
            p = next;
            sum += a * (2.f*nf+1.f) * p * std::min(1.f, distance*10.f)
                   * std::exp(-.5f*nf*(nf+1.f)*width*width);
        }
        return sum;
    };
    const int k = static_cast<int>(focus);
    const float gain = integral(k);
    return k == 7 ? gain : gain + (focus-static_cast<float>(k))*(integral(k+1)-gain);
}

class SpatialStereo
{
    using Smooth = juce::SmoothedValue<float>;
    struct Path { Smooth gain, delay; };
    static constexpr int directions = 128;
    static constexpr int wetSize = 4096, drySize = 8192;
    // At 96 kHz, max diagonal < 7 m and max half-spacing < 3.5 m.
    static_assert(drySize > 4900 + 7*280 + MaxChunkSize);
    static_assert(wetSize > 3*3.5*280 + MaxChunkSize);
    struct Wave
    {
        Vector direction;
        Field decode;
        std::array<Path, 2> toMic;
    };

public:
    SpatialStereo(juce::AudioProcessorValueTreeState& params, double rate)
        : samplesPerMetre(static_cast<float>(rate / 343.0)),
          smoothing(static_cast<int>(rate * .025))
    {
        for (size_t i = 0; i < controls.size(); ++i)
            sources[i] = params.getRawParameterValue(controls[i].id);
        designDecoder();
        reset();
    }

    void reset() noexcept
    {
        raw.clear();
        plane.clear();
        position = 0;
        update(true);
    }

    void input(const juce::AudioBuffer<float>& stereo, int offset, int count,
               juce::AudioBuffer<float>& field) noexcept
    {
        update(false);
        for (size_t s = 0; s < 2; ++s) {
            const auto* in = stereo.getReadPointer(static_cast<int>(s), offset);
            auto* history = raw.getWritePointer(static_cast<int>(s));
            auto* excitation = delayed.getWritePointer(static_cast<int>(s));
            for (int i = 0; i < count; ++i) {
                history[(position+i) & (drySize-1)] = in[i];
                excitation[i] = tap<drySize>(history, position+i, propagation[s].getNextValue());
            }
            for (size_t c = 0; c < 64; ++c) {
                auto& coeff = encoder[s][c];
                auto* out = field.getWritePointer(static_cast<int>(c));
                if (coeff.isSmoothing()) {
                    for (int i = 0; i < count; ++i)
                        out[i] = (s == 0 ? 0.f : out[i]) + excitation[i]*coeff.getNextValue();
                } else if (s == 0)
                    juce::FloatVectorOperations::copyWithMultiply(out, excitation, coeff.getCurrentValue(), count);
                else
                    juce::FloatVectorOperations::addWithMultiply(out, excitation, coeff.getCurrentValue(), count);
            }
        }
    }

    float output(juce::AudioBuffer<float>& stereo, int offset, int count,
                 const juce::AudioBuffer<float>& wet, const float* dryGain,
                 int oldDelay, int newDelay, const float* fade) noexcept
    {
        float peak = 0.f;
        for (size_t m = 0; m < 2; ++m) {
            auto* out = stereo.getWritePointer(static_cast<int>(m), offset);
            for (int i = 0; i < count; ++i) {
                float sum = 0.f;
                for (size_t s = 0; s < 2; ++s) {
                    const auto* history = raw.getReadPointer(static_cast<int>(s));
                    auto& path = direct[m][s];
                    const float delay = path.delay.getNextValue();
                    float v = tap<drySize>(history, position+i-oldDelay, delay);
                    if (fade != nullptr)
                        v += fade[i]*(tap<drySize>(history, position+i-newDelay, delay)-v);
                    sum += path.gain.getNextValue()*v;
                }
                out[i] = sum*dryGain[i];
                peak = std::max(peak, std::abs(out[i]));
            }
        }
        // Translate an order-limited plane-wave approximation of the wet
        // field to each capsule. Each direction has its own arrival time.
        for (size_t d = 0; d < directions; ++d) {
            auto& wave = waves[d];
            auto* history = plane.getWritePointer(static_cast<int>(d));
            const int start = position & (wetSize-1);
            const int first = std::min(count, wetSize-start);
            mix(wave.decode, wet, history+start, 0, first);
            if (first < count)
                mix(wave.decode, wet, history, first, count-first);
            for (size_t m = 0; m < 2; ++m) {
                auto& path = wave.toMic[m];
                auto* out = stereo.getWritePointer(static_cast<int>(m), offset);
                for (int i = 0; i < count; ++i)
                    out[i] += path.gain.getNextValue() * tap<wetSize>(history, position+i, path.delay.getNextValue());
            }
        }
        position = (position+count) & (drySize-1);
        return peak;
    }

private:
    template<int length>
    static float tap(const float* history, int pos, float delay) noexcept
    {
        const int n = static_cast<int>(delay);
        const float a = history[(pos-n) & (length-1)];
        return a + (delay-static_cast<float>(n))*(history[(pos-n-1) & (length-1)]-a);
    }

    static void mix(const Field& weights, const juce::AudioBuffer<float>& wet,
                    float* out, int start, int count) noexcept
    {
        juce::FloatVectorOperations::copyWithMultiply(out, wet.getReadPointer(0, start), weights[0], count);
        for (size_t c = 1; c < 64; ++c)
            juce::FloatVectorOperations::addWithMultiply(out, wet.getReadPointer(static_cast<int>(c), start),
                                                         weights[c], count);
    }

    void designDecoder() noexcept
    {
        // Gauss-Legendre on z x uniform azimuth integrates products of
        // order-7 harmonics exactly at the microphone pair's centre.
        constexpr float z[] { .183434642f, .525532410f, .796666477f, .960289856f };
        constexpr float w[] { .362683783f, .313706646f, .222381034f, .101228536f };
        for (size_t d = 0; d < directions; ++d) {
            auto& wave = waves[d];
            const size_t row = d/32;
            const auto v = bearing(static_cast<float>(d%16)*juce::MathConstants<float>::pi/8.f);
            const float r = std::sqrt(1.f-z[row]*z[row]);
            wave.direction = { v.x*r, v.y*r, d%32 < 16 ? z[row] : -z[row] };
            wave.decode = encode(wave.direction, 0.f);
            for (size_t n = 0; n <= 7; ++n)
                for (size_t c = n*n; c < (n+1)*(n+1); ++c)
                    wave.decode[c] *= static_cast<float>(2*n+1)*w[row]/32.f;
        }
    }

    void update(bool snap) noexcept
    {
        Scene next;
        for (size_t i = 0; i < next.size(); ++i)
            next[i] = sources[i]->load(std::memory_order_relaxed);
        if (!snap && next == lastRead)
            return;
        lastRead = next;
        // The default and a value round-tripped through normalised host
        // automation can differ by one float ULP. Use identical coordinates
        // on the parameter grid before computing fractional delays.
        Scene scene;
        for (size_t i = 0; i < next.size(); ++i)
            scene[i] = std::round(next[i]*100.f)/100.f;
        const auto set = [&](Smooth& value, float target) {
            if (snap) {
                value.reset(smoothing);
                value.setCurrentAndTargetValue(target);
            } else {
                value.setTargetValue(target);
            }
        };
        const Vector centre { .5f*(scene[8]+scene[12]), .5f*(scene[9]+scene[13]), 0 };
        for (size_t s = 0; s < 2; ++s) {
            const size_t j = 4*s;
            const Vector delta = Vector { scene[j], scene[j+1], scene[j+3] } - centre;
            const Field coeff = encode(delta, scene[j+2]);
            set(propagation[s], samplesPerMetre*delta.length());
            for (size_t c = 0; c < 64; ++c)
                set(encoder[s][c], coeff[c] * .60f / (1.f + .08f*delta.length()));
        }
        for (size_t m = 0; m < 2; ++m) {
            const size_t k = 8+4*m;
            const Vector mic { scene[k], scene[k+1], 0 };
            const Vector aim = bearing(juce::degreesToRadians(scene[k+2]));
            for (size_t s = 0; s < 2; ++s) {
                const size_t j = 4*s;
                const Vector delta = Vector { scene[j], scene[j+1], scene[j+3] } - mic;
                set(direct[m][s].delay, samplesPerMetre*delta.length());
                set(direct[m][s].gain, directPickup(delta, aim, scene[j+2], scene[k+3])
                                       / (1.f + .32f*delta.length()));
            }
            const auto shift = mic-centre;
            for (auto& wave : waves) {
                auto& path = wave.toMic[m];
                set(path.gain, pickup(aim.dot(wave.direction), scene[k+3]));
                // A common spacing offset keeps wet arrivals behind the
                // longest direct path, even with widely spaced microphones.
                set(path.delay, samplesPerMetre*(2.f*shift.length()-shift.dot(wave.direction)));
            }
        }
    }

    const float samplesPerMetre;
    const int smoothing;
    int position = 0;
    std::array<std::atomic<float>*, controls.size()> sources {};
    Scene lastRead {};
    juce::AudioBuffer<float> raw { 2, drySize }, delayed { 2, MaxChunkSize }, plane { directions, wetSize };
    std::array<Smooth, 2> propagation;
    std::array<std::array<Smooth, 64>, 2> encoder;
    std::array<std::array<Path, 2>, 2> direct;
    std::array<Wave, directions> waves;
};
}
