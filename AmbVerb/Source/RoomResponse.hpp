#pragma once

#include "PluginProcessor.h"
#include "ReverbEngine.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <optional>

namespace ambverb::ui
{
// A linear 200 ms close-up, then a logarithmic tail. Neither the ticks
// nor the peak bins depend on the preset, the host rate or the T60.
struct TimeAxis
{
    static constexpr double split = 0.4, closeUp = 0.2, end = 12.0;
    // Chosen so slope * log(1 + (end - closeUp) / slope) equals
    // (1 - split) * closeUp / split. The time derivative is continuous.
    static constexpr double slope = 0.05602447189664908;
    static constexpr int bins = 1120;

    static double position(double time) noexcept
    {
        if (time <= closeUp)
            return split * time / closeUp;
        return split + (1.0 - split) * std::log1p((time - closeUp) / slope) / std::log1p((end - closeUp) / slope);
    }

    static double seconds(double x) noexcept
    {
        if (x <= split)
            return closeUp * x / split;
        return closeUp + slope * std::expm1((x - split) / (1.0 - split) * std::log1p((end - closeUp) / slope));
    }

    static int bin(double time) noexcept
    {
        return juce::jlimit(0, bins - 1, static_cast<int>(position(time) * bins));
    }
};

struct ProbeRoom
{
    RoomSettings room;
    double rate;
    int order;

    bool operator==(const ProbeRoom& other) const noexcept
    {
        return room == other.room && juce::approximatelyEqual(rate, other.rate) && order == other.order;
    }

    int channels() const noexcept { return channelCountForOrder(order); }
    int lines() const noexcept { return delayLineCount(channels()); }
};

// Left-only unit impulse in Stereo. In HOA excite exactly the same W/Y
// pair and monitor all ACN outputs. Keep the peaks of each path separate
// so a mix gesture never has to request a new impulse.
using PathPeaks = std::array<float, TimeAxis::bins>;
constexpr float probeAmplitude = 0.7071067811865475f;

inline float stereoPeak(float w, float y) noexcept
{
    return std::max(std::abs(w + y), std::abs(w - y)) * probeAmplitude;
}

struct RoomResponse
{
    ProbeRoom settings { { 1000.0f, 2.0f, 0.25f }, 48000.0, ReferenceOrder };
    std::array<float, 3> gains {};
    ReturnWindow window {};
    PathPeaks early {};
    struct Echo { double time = 0.0; float peak = 0.0f; };
    std::array<Echo, 6> echoes {};
    float earlyPeak = 0.0f;
    // Intermediate bands describe the mean loss per circuit of the FDN.
    // The endpoints are the two explicit T60 targets.
    std::array<float, 18> times {};

    double direct() const noexcept { return (window.start - DirectLead) / settings.rate; }
    double wet() const noexcept { return window.start / settings.rate; }
    double full() const noexcept { return window.fullLevel() / settings.rate; }
    double low() const noexcept { return settings.room.decay; }
    double high() const noexcept { return settings.room.decay * settings.room.ratio; }

    bool set(const ProbeRoom& next, std::array<float, 3> levels)
    {
        gains = levels;
        if (spacing != 0 && next == settings)
            return false;

        settings = next;
        const auto room = next.room;
        const int lines = next.lines();
        window = returnWindow(room.size, lines);
        const auto design = FDN::design(lines, next.rate, room.size, room.decay, room.ratio);
        const int q = reflectionSpacing(room.size);
        if (q != spacing) {
            taps = designEarlyProbe(q);
            spacing = q;
        }
        measureEarly(design[static_cast<size_t>(lines - 1)]);
        times.front() = room.decay;
        times.back() = room.decay * room.ratio;
        for (size_t i = 1; i < times.size() - 1; ++i) {
            const double fraction = static_cast<double>(i) / static_cast<double>(times.size() - 1);
            const double sine = std::sin(juce::MathConstants<double>::halfPi * fraction * fraction);
            double loss = 0.0, duration = 0.0;
            for (int line = 0; line < lines; ++line) {
                const auto& d = design[static_cast<size_t>(line)];
                const double dc = 1.0 - d.pole;
                // |H(w)|^2 = g^2 / ((1-p)^2 + 4p sin^2(w/2)).
                loss += 10.0 * std::log10((dc * dc + 4.0 * d.pole * sine * sine) / (d.gain * d.gain));
                duration += d.delay / next.rate;
            }
            times[i] = juce::jlimit(times.back(), times.front(), static_cast<float>(60.0 * duration / loss));
        }
        return true;
    }

    // The animation slows down the dry arrival and both -60 dB crossings.
    // Time on the ruler always remains the actual model time, in seconds.
    double traceTime(double elapsed) const
    {
        if (gains[0] + gains[1] + gains[2] <= 0.0f)
            return -1.0;
        if (elapsed < 0.75)
            return direct() * elapsed / 0.75;
        elapsed -= 0.75;
        if (gains[0] > 0.0f) {
            if (elapsed < 0.55)
                return direct();
            elapsed -= 0.55;
        }
        if (gains[1] + gains[2] <= 0.0f)
            return -1.0;

        const auto start = gains[0] > 0.0f ? direct() : wet();
        if (elapsed < 1.65)
            return start + (full() - start) * elapsed / 1.65;
        elapsed -= 1.65;
        if (gains[2] <= 0.0f)
            return elapsed < 0.7 ? full() + elapsed * (full() - wet()) : -1.0;

        const auto a = TimeAxis::position(full()), b = TimeAxis::position(full() + low());
        const double stop = 2.8 * (TimeAxis::position(full() + high()) - a) / (b - a);
        if (high() < low() * 0.99 && elapsed >= stop) {
            if (elapsed < stop + 0.50)
                return full() + high();
            elapsed -= 0.50;
        }
        if (elapsed < 2.8)
            return TimeAxis::seconds(a + (b - a) * elapsed / 2.8);
        return elapsed < 3.40 ? full() + low() : -1.0;
    }

    double fade(double seconds) const noexcept
    {
        if (seconds >= full())
            return 1.0;
        if (seconds <= wet())
            return 0.0;
        const double phase = (seconds * settings.rate - window.start) / (window.end - window.start - 1);
        return (1.0 - std::cos(juce::MathConstants<double>::pi * phase)) * 0.5;
    }

    // Shape view normalises each branch before applying the mix. Reference
    // the two decay targets to the point where the return is fully open.
    float tailDb(double seconds, double t60) const noexcept
    {
        const double level = gains[2] * fade(seconds);
        if (level <= 0.0)
            return -160.0f;
        return static_cast<float>(20.0 * std::log10(level)
            - 60.0 * std::max(0.0, seconds - full()) / t60);
    }

private:
    void measureEarly(const FDN::LineDesign& last)
    {
        juce::ScopedNoDenormals noDenormals;
        early.fill(0.0f);
        const double gain = static_cast<float>(last.gain), pole = static_cast<float>(last.pole);
        std::array<float, 4> state {};
        float peak = 0.0f;
        int bin = TimeAxis::bin(wet());
        auto boundary = [this](int i) {
            return static_cast<int>(std::ceil(settings.rate * TimeAxis::seconds(
                static_cast<double>(i) / TimeAxis::bins) - 1.0e-8));
        };
        int until = boundary(bin + 1);
        for (size_t i = 0; i < taps.front().size(); ++i) {
            const int sample = window.start + static_cast<int>(i);
            if (sample >= until) {
                ++bin;
                until = boundary(bin + 1);
            }
            for (size_t ch = 0; ch < state.size(); ++ch)
                state[ch] = static_cast<float>(taps[ch][i] * probeAmplitude * gain + state[ch] * pole);
           #if defined(AMBVERB_STEREO_COMPATIBILITY)
            peak = stereoPeak(state[0], state[1]);
           #else
            peak = 0.0f;
            for (float v : state)
                peak = std::max(peak, std::abs(v));
           #endif
            auto& current = early[static_cast<size_t>(bin)];
            current = std::max(current, peak);
        }
        // After the final tap only the common, monotonically decaying pole remains.
        const int lastSample = window.start + static_cast<int>(taps.front().size()) - 1;
        for (++bin; bin < TimeAxis::bins; ++bin) {
            const auto v = static_cast<float>(peak * std::pow(pole, boundary(bin) - lastSample));
            if (v < 1.0e-8f)
                break;
            early[static_cast<size_t>(bin)] = v;
        }
        earlyPeak = *std::max_element(early.begin(), early.end());

        // The six diagram paths light up at the strongest distinct arrivals
        // in the actual kernel. The drawing does not infer a wall direction.
        echoes.fill({});
        for (size_t i = 1; i + 1 < early.size(); ++i) {
            if (early[i] <= 0.0f || early[i] < early[i - 1] || early[i] <= early[i + 1])
                continue;
            Echo next { std::max(wet(), TimeAxis::seconds((static_cast<double>(i) + 0.5) / TimeAxis::bins)), early[i] };
            for (auto& echo : echoes)
                if (next.peak > echo.peak)
                    std::swap(next, echo);
        }
    }

    int spacing = 0;
    EarlyProbe taps;
};

// The optional Impulse view runs an isolated copy of the real W-driven
// network. No input from the host, audio callback, GUI pointer or shared
// delay-line history enters this worker. Cancel at most one block later.
class TailProbe final : private juce::Thread
{
public:
    TailProbe() : Thread("AmbVerb impulse") {}
    ~TailProbe() override { stopThread(-1); }

    void cancel()
    {
        const std::lock_guard<std::mutex> guard(lock);
        ++generation;
        pending.reset();
        result.reset();
    }

    bool request(const ProbeRoom& settings)
    {
        if (!isThreadRunning() && !startThread(Priority::low))
            return false;
        {
            const std::lock_guard<std::mutex> guard(lock);
            ++generation;
            pending = settings;
            result.reset();
        }
        notify();
        return true;
    }

    bool take(PathPeaks& output)
    {
        const std::lock_guard<std::mutex> guard(lock);
        if (!result)
            return false;
        output = *result;
        result.reset();
        return true;
    }

    template <class Cancelled>
    static bool measure(const ProbeRoom& settings, PathPeaks& peaks, Cancelled cancelled)
    {
        juce::ScopedNoDenormals noDenormals;
        const auto room = settings.room;
        FDN network(settings.channels(), settings.rate, room.size, room.decay, room.ratio);
        juce::AudioBuffer<float> output(settings.channels(), MaxChunkSize);
        std::array<float, MaxChunkSize> input {};
        input[0] = probeAmplitude;
        peaks.fill(0.0f);

        int offset = 0, index = 0;
        for (int bin = 0; bin < TimeAxis::bins; ++bin) {
            const int end = static_cast<int>(std::ceil(settings.rate * TimeAxis::seconds(
                static_cast<double>(bin + 1) / TimeAxis::bins) - 1.0e-8));
            float peak = 0.0f;
            while (offset < end) {
                if (index == 0) {
                    if (cancelled())
                        return false;
                    network.process(input.data(), output.getArrayOfWritePointers(), MaxChunkSize);
                    input.front() = 0.0f;
                }
                const int count = std::min(end - offset, MaxChunkSize - index);
               #if defined(AMBVERB_STEREO_COMPATIBILITY)
                const float* w = output.getReadPointer(0, index);
                const float* y = output.getReadPointer(1, index);
                for (int i = 0; i < count; ++i)
                    peak = std::max(peak, stereoPeak(w[i], y[i]));
               #else
                peak = std::max(peak, output.getMagnitude(index, count));
               #endif
                offset += count;
                index = (index + count) % MaxChunkSize;
            }
            peaks[static_cast<size_t>(bin)] = peak;
        }
        return true;
    }

private:
    void run() override
    {
        while (!threadShouldExit()) {
            wait(-1);
            if (threadShouldExit())
                break;
            std::optional<ProbeRoom> work;
            unsigned ticket = 0;
            {
                const std::lock_guard<std::mutex> guard(lock);
                work.swap(pending);
                ticket = generation.load();
            }
            if (!work)
                continue;
            PathPeaks peaks {};
            if (measure(*work, peaks, [&] { return threadShouldExit() || ticket != generation.load(); })) {
                const std::lock_guard<std::mutex> guard(lock);
                if (ticket == generation.load())
                    result = peaks;
            }
        }
    }

    std::mutex lock;
    std::atomic<unsigned> generation { 0 };
    std::optional<ProbeRoom> pending;
    std::optional<PathPeaks> result;
};
}
