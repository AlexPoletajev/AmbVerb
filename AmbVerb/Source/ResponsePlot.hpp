#pragma once

#include "PluginLookAndFeel.hpp"
#include "RoomResponse.hpp"

namespace ambverb::ui
{
inline juce::String timeText(double seconds)
{
    if (seconds < 0.2)
        return juce::String(1000.0 * seconds, 1) + " ms";
    if (seconds < 1.0)
        return juce::String(juce::roundToInt(1000.0 * seconds)) + " ms";
    return juce::String(seconds, 2) + " s";
}

inline juce::String levelText(float gain)
{
    if (gain <= 0.0f)
        return "Off";
    const auto value = std::round(juce::Decibels::gainToDecibels(gain, -160.0f) * 10.0f);
    return juce::String(value == 0.0f ? 0.0f : value / 10.0f, 1) + " dB";
}

struct ResponsePlot
{
    using Point = juce::Point<float>;
    static constexpr int left = 380, right = 940, top = 60, floor = 236;
    static constexpr int width = right - left;
    static_assert(width * 2 == TimeAxis::bins);
    static constexpr float depth = 100.0f;

    static float xAt(double time) noexcept
    {
        return left + static_cast<float>(width * TimeAxis::position(time));
    }

    static double timeAt(float x) noexcept
    {
        return TimeAxis::seconds(juce::jlimit(0.0, 1.0, static_cast<double>(x - left) / width));
    }

    static float yAt(float db) noexcept
    {
        return top - (floor - top) * db / depth;
    }

    static bool contains(Point point) noexcept
    {
        return point.x >= left && point.x <= right && point.y >= top - 4.0f && point.y <= floor + 5.0f;
    }

    static void marker(juce::Graphics& g, Point p, juce::Colour c, float radius, bool diamond)
    {
        g.setColour(c);
        if (!diamond) {
            g.fillEllipse(juce::Rectangle<float>(2.0f * radius, 2.0f * radius).withCentre(p));
            return;
        }
        juce::Path symbol;
        symbol.addQuadrilateral(p.x, p.y - radius, p.x + radius, p.y, p.x, p.y + radius, p.x - radius, p.y);
        g.fillPath(symbol);
    }

    Point handle(int index) const
    {
        const float db = juce::Decibels::gainToDecibels(response.gains[2], -100.0f) - 60.0f;
        const float xLow = xAt(response.full() + response.low());
        const float xHigh = xAt(response.full() + response.high());
        const float y = std::min(yAt(db), static_cast<float>(floor));
        // At 100% the two targets coincide. Stack their hit areas while
        // retaining the exact same time coordinate on the horizontal axis.
        return { index == 1 ? xLow : xHigh,
                 index == 2 ? y - 16.0f * juce::jlimit(0.0f, 1.0f, 1.25f - (xLow - xHigh) / 15.0f) : y };
    }

    int hit(Point p) const
    {
        if (impulse || response.gains[2] <= 0.0f)
            return -1;
        const float low = p.getDistanceFrom(handle(1)), high = p.getDistanceFrom(handle(2));
        if (std::min(low, high) > 11.0f)
            return -1;
        return low <= high ? decayIndex : ratioIndex;
    }

    void axes(juce::Graphics& g) const
    {
        for (int d = 0; d <= 100; d += 20) {
            const auto y = yAt(static_cast<float>(-d));
            g.setColour(silver.withAlpha(d == 100 ? 0.24f : 0.115f));
            g.drawLine(left, y, right, y, 0.9f);
            text(g, d == 0 ? juce::String("0 dB") : juce::String(-d), secondary, 13.5f,
                 { left - 43, juce::roundToInt(y) - 10, 34, 20 }, juce::Justification::centredRight);
        }
        for (double t : { 0.0, 0.05, 0.1, 0.15, 0.2, 0.3, 0.5, 1.0, 2.0, 5.0, 10.0 }) {
            const auto x = xAt(t);
            const auto label = t < 0.99 ? juce::String(juce::roundToInt(t * 1000.0)) + (t > 0.0 ? " ms" : "")
                                       : juce::String(juce::roundToInt(t)) + " s";
            g.setColour(silver.withAlpha(0.105f));
            g.drawLine(x, top, x, floor, 0.85f);
            g.setColour(secondary.withAlpha(0.7f));
            g.drawLine(x, floor, x, floor + 4.0f, 1.0f);
            text(g, label, secondary, 13.5f, { juce::roundToInt(x) - 27, floor + 5, 54, 22 },
                 juce::Justification::centred);
        }
    }

    void curve(juce::Graphics& g, size_t index, juce::Colour colour, float emphasis) const
    {
        const bool low = index == 0, high = index == response.times.size() - 1;
        const auto t60 = response.times[index];
        const float begin = xAt(response.wet()), peak = xAt(response.full());
        const auto y = [&](double t) {
            return std::min(static_cast<float>(floor), yAt(response.tailDb(t, t60)));
        };
        juce::Path line;
        line.startNewSubPath(begin, floor);
        for (int i = 1; i < 36; ++i) {
            const auto t = response.wet() + (response.full() - response.wet()) * i / 36.0;
            line.lineTo(xAt(t), y(t));
        }
        line.lineTo(peak, y(response.full()));
        // Start densely for sub-millisecond treble, then sample at each pixel.
        const float range = depth + juce::Decibels::gainToDecibels(response.gains[2], -depth);
        const float end = std::min(static_cast<float>(right), xAt(response.full() + t60 * range / 60.0));
        const int steps = std::max(6, static_cast<int>(std::ceil((end - peak) * 0.30f)));
        for (int i = 1; i <= steps; ++i) {
            const float x = peak + (end - peak) * static_cast<float>(i) / static_cast<float>(steps);
            const auto v = y(timeAt(x));
            line.lineTo(x, v);
            if (v >= floor)
                break;
        }

        if (low || high) {
            juce::Path area(line);
            area.lineTo(line.getCurrentPosition().x, floor);
            area.closeSubPath();
            const auto yPeak = y(response.full());
            g.setGradientFill({ colour.withAlpha((low ? 0.32f : 0.23f) * emphasis), begin, yPeak,
                                colour.withAlpha(0.018f * emphasis), begin, floor, false });
            g.fillPath(area);
            g.setColour(colour.withAlpha(0.11f * emphasis));
            g.strokePath(line, juce::PathStrokeType(6.5f));
        }

        g.setColour(colour.withAlpha((low || high ? 1.0f : 0.30f) * emphasis));
        g.strokePath(line, juce::PathStrokeType(low || high ? 2.15f : 0.9f,
                                               juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    void targets(juce::Graphics& g, float emphasis) const
    {
        const auto from = handle(1), to = handle(2);
        const float db = juce::Decibels::gainToDecibels(response.gains[2], -100.0f) - 60.0f;
        if (db > -depth) {
            const float dash[] { 3.0f, 4.0f };
            g.setColour(mint.withAlpha(0.45f * emphasis));
            g.drawDashedLine({ xAt(response.full()), from.y, from.x, from.y }, dash, 2, 1.0f);
        }
        if (from.y > to.y) {
            g.setColour(iris.withAlpha(0.78f * emphasis));
            g.drawLine({ to, { to.x, from.y } }, 1.2f);
        }
        for (int i : { 1, 2 }) {
            const auto p = i == 1 ? from : to;
            const auto colour = i == 1 ? mint : iris;
            const float size = (i == 1 ? 5.4f : 6.7f) + (focus == i ? 1.3f : 0.0f);
            marker(g, p, inset, size + 2.2f, i == 2);
            marker(g, p, colour.withAlpha(emphasis), size, i == 2);
            marker(g, p, inset, size * 0.43f, i == 2);
        }
    }

    // The readout and stroke share one peak bucket, even in the log tail.
    static int stride(bool stems) { return stems ? 6 : 2; }

    static auto maximum(const PathPeaks& peaks, int bin, bool stems)
    {
        const int count = stride(stems);
        const int start = bin - bin % count;
        return std::max_element(peaks.begin() + start, peaks.begin() + std::min(start + count, TimeAxis::bins));
    }

    void pathPeaks(juce::Graphics& g, const PathPeaks& peaks, float gain, juce::Colour c,
                   float emphasis, bool stems) const
    {
        if (gain <= 0.0f)
            return;
        juce::Path bars, tips;
        for (int bin = 0; bin < TimeAxis::bins; bin += stride(stems)) {
            const auto it = maximum(peaks, bin, stems);
            const auto db = juce::Decibels::gainToDecibels(*it * gain, -depth);
            if (db <= -depth + 0.25f)
                continue;
            const float x = left + 0.5f * static_cast<float>(it - peaks.begin()) + 0.25f;
            const float y = yAt(db);
            bars.startNewSubPath(x, floor);
            bars.lineTo(x, y);
            if (stems) {
                tips.startNewSubPath(x, y);
                tips.lineTo(x, std::min(static_cast<float>(floor), y + 3.2f));
            }
        }
        g.setGradientFill({ c.withAlpha(emphasis), left, top, c.withAlpha(0.14f * emphasis), left, floor, false });
        g.strokePath(bars, juce::PathStrokeType(stems ? 1.7f : 1.25f));
        if (stems) {
            g.setColour(c.withAlpha(emphasis));
            g.strokePath(tips, juce::PathStrokeType(2.0f));
        }
    }

    void draw(juce::Graphics& g) const
    {
        axes(g);
        const auto& gains = response.gains;
        const float direct = focus == distanceIndex || focus <= roomIndex ? 1.0f : 0.48f;
        const float early = focus == distanceIndex || focus == lateIndex || focus == decayIndex || focus == ratioIndex ? 0.36f : 1.0f;
        const float late = focus == distanceIndex || focus == earlyIndex ? 0.38f : 1.0f;
        if (gains[2] > 0.0f) {
            if (impulse) {
                if (impulseReady)
                    pathPeaks(g, tail, gains[2], mint, late, false);
            } else {
                const auto n = response.times.size() - 1;
                curve(g, 0, mint, focus == ratioIndex ? 0.55f : late);
                if (response.settings.room.ratio < 1.0f) {
                    for (size_t i = 1; i < n; ++i) {
                        const float h = static_cast<float>(i) / static_cast<float>(n);
                        curve(g, i, mint.interpolatedWith(iris, h), late);
                    }
                    curve(g, n, iris, focus == decayIndex ? 0.58f : late);
                }
            }
        }

        if (response.earlyPeak > 0.0f)
            pathPeaks(g, response.early, impulse ? gains[1] : gains[1] / response.earlyPeak, gold, early, true);
        if (gains[0] > 0.0f) {
           #if defined(AMBVERB_STEREO_COMPATIBILITY)
            const auto gain = gains[0];
           #else
            const auto gain = impulse ? gains[0] * probeAmplitude : gains[0];
           #endif
            const auto x = xAt(response.direct()), y = yAt(juce::Decibels::gainToDecibels(gain));
            g.setColour(ice.withAlpha(direct * 0.20f));
            g.drawLine(x, floor, x, y, 6.5f);
            g.setColour(ice.withAlpha(direct));
            g.drawLine(x, floor, x, y, 2.2f);
            marker(g, { x, y }, ice.withAlpha(direct), 3.65f, false);
        }
        if (gains[2] > 0.0f && !impulse)
            targets(g, late);
        if (gains[0] + gains[1] + gains[2] <= 0.0f)
            text(g, "All paths muted", secondary, 17.0f, { left, 130, width, 34 }, juce::Justification::centred);
    }

    const RoomResponse& response;
    const PathPeaks& tail;
    int focus;
    bool impulse, impulseReady;
};
}
