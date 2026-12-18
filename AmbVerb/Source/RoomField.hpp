#pragma once

#include "PluginLookAndFeel.hpp"
#include "RoomResponse.hpp"

namespace ambverb::ui
{
// The geometry is a diagram of the three rotation spacings. The algorithm
// has no wall material, source position or literal dimensions in metres.
class RoomField
{
    using Point = juce::Point<float>;
    struct Position { float x, y, z; };
    static constexpr Position source   { -0.32f, 0.13f, 0.02f };
    static constexpr Position receiver { 0.34f, -0.12f, -0.06f };

    static void glow(juce::Graphics& g, Point p, float radius, juce::Colour colour, float intensity)
    {
        g.setGradientFill({ colour.withAlpha(intensity), p.x, p.y,
                            colour.withAlpha(0.0f), p.x + radius, p.y, true });
        g.fillRect(juce::Rectangle<float>(2.0f * radius, 2.0f * radius).withCentre(p));
    }

    static void dot(juce::Graphics& g, Point p, float radius, juce::Colour colour)
    {
        g.setColour(colour);
        g.fillEllipse(juce::Rectangle<float>(radius * 2.0f, radius * 2.0f).withCentre(p));
    }

    Point project(Position v) const
    {
        return centre + Point { 206.0f * v.x - 111.0f * v.y, 49.0f * v.x + 67.0f * v.y - 94.0f * v.z } * scale;
    }

    void enclosure(juce::Graphics& g) const
    {
        // The two rear walls and the floor share the same projection.
        const auto corner = project({ -0.5f, -0.5f, -0.5f });
        const auto x = project({ 0.5f, -0.5f, -0.5f }) - corner;
        const auto y = project({ -0.5f, 0.5f, -0.5f }) - corner;
        const auto z = project({ -0.5f, -0.5f, 0.5f }) - corner;

        const auto plane = [&](Point a, Point b, int na, int nb, juce::Colour c) {
            juce::Path side;
            side.startNewSubPath(corner);
            side.lineTo(corner + a);
            side.lineTo(corner + a + b);
            side.lineTo(corner + b);
            side.closeSubPath();
            g.setGradientFill({ c.withAlpha(0.20f), corner.x, corner.y, c.withAlpha(0.03f),
                                (corner + a + b).x, (corner + a + b).y, false });
            g.fillPath(side);
            g.setColour(silver.withAlpha(0.12f));
            for (int i = 1; i < na; ++i) {
                const auto p = corner + a * (static_cast<float>(i) / static_cast<float>(na));
                g.drawLine({ p, p + b }, 0.65f);
            }
            for (int i = 1; i < nb; ++i) {
                const auto p = corner + b * (static_cast<float>(i) / static_cast<float>(nb));
                g.drawLine({ p, p + a }, 0.65f);
            }
            g.setColour(silver.withAlpha(0.35f));
            g.strokePath(side, juce::PathStrokeType(0.95f));
        };
        plane(x, z, 10, 5, ice);
        plane(y, z, 7, 5, iris);
        plane(x, y, 10, 7, mint);
        for (auto v : { Point(), x, y, z, x + z, y + z, x + y })
            dot(g, corner + v, 1.65f, silver.withAlpha(0.77f));
        for (auto v : { x, y }) {
            const auto p = corner + v;
            g.setColour(silver.withAlpha(0.6f));
            g.drawLine({ p, p + z }, 1.0f);
            g.drawLine({ p + z, corner + z }, 1.0f);
            g.drawLine({ p, corner + x + y }, 1.1f);
        }
    }

    static float intensity(float gain)
    {
        return gain <= 0.0f ? 0.0f : std::pow(gain, 0.36f);
    }

    // Low-discrepancy points stay in place when only a level changes.
    // Brightness shows the low/high lifetime of the diffuse field.
    void diffuse(juce::Graphics& g, const RoomResponse& response, double time, float amount, float live) const
    {
        if (amount <= 0.0f)
            return;
        const bool tracing = time >= 0.0;
        const auto energy = [&](double t60) {
            if (tracing)
                return intensity(juce::Decibels::decibelsToGain(response.tailDb(time, t60), -100.0f));
            const float length = static_cast<float>(std::log1p(5.0 * t60) / std::log(51.0));
            return std::min(1.0f, intensity(response.gains[2]) * (0.32f + 0.68f * length) + 0.55f * live);
        };
        const float low = energy(response.low()) * amount;
        const float high = energy(response.high()) * amount;
        if (low + high < 0.004f)
            return;
        const float spread = tracing ? static_cast<float>(0.36 + 0.64 * response.fade(time)) : 1.0f + 0.06f * live;
        const auto point = [&](float x, float y, float z) {
            return project({ x * spread, y * spread, z * spread });
        };
        glow(g, point(0.08f, 0.08f, -0.12f), 112.0f * scale, mint, low * 0.63f);
        glow(g, point(0.12f, -0.02f, 0.25f), 90.0f * scale, iris, high * 0.57f);

        // A dissolving wavefront. Each ring is a contour in the room's
        // horizontal plane, with short, bright treble above longer bass.
        for (int ring = 0; ring < 10; ++ring) {
            const float h = static_cast<float>(ring) / 9.0f;
            const float strength = low + (high - low) * h;
            const float r = (0.18f + 0.30f * std::sin(0.35f + h * 2.58f))
                            * (0.72f + 0.38f * strength);
            juce::Path wave;
            for (int i = 0; i <= 76; ++i) {
                const float a = static_cast<float>(i) * juce::MathConstants<float>::twoPi / 76.0f;
                const auto p = point(r * std::cos(a), r * std::sin(a),
                                     -0.40f + h * 0.79f + (0.037f + 0.04f * live) * std::sin(3.0f * a + h * 5.0f + live * 3.0f));
                if (i == 0)
                    wave.startNewSubPath(p);
                else
                    wave.lineTo(p);
            }
            g.setColour(mint.interpolatedWith(iris, h * h).withAlpha(0.78f * strength));
            g.strokePath(wave, juce::PathStrokeType(0.9f));
        }

        for (int i = 1; i <= 730; ++i) {
            const float x = static_cast<float>((i * 553) % 739) / 739.0f - 0.5f;
            const float y = static_cast<float>((i * 311) % 743) / 743.0f - 0.5f;
            const float h = static_cast<float>((i * 167) % 751) / 751.0f;
            const float brightness = static_cast<float>((i * 37) % 131) / 131.0f;
            const float strength = low + (high - low) * h;
            if (brightness > 0.12f + 1.45f * strength)
                continue;
            const auto p = point(x * 0.96f, y * 0.96f, (h - 0.5f) * 0.95f);
            auto colour = mint.interpolatedWith(iris, h * h);
            if (i % 7 == 0)
                colour = colour.interpolatedWith(ink, 0.56f);
            g.setColour(colour.withAlpha(std::min(1.0f, (0.85f + brightness) * strength)));
            const float size = i % 7 == 0 ? 2.3f : 1.45f;
            g.fillRect(p.x, p.y, size, size);
        }
    }

    // Construct a one-bounce diagram around the source/listener pair.
    // x, y and z are axes of the rotational kernel, not measured walls.
    void reflections(juce::Graphics& g, const RoomResponse& response, double time, float amount) const
    {
        if (amount <= 0.0f)
            return;
        const auto a = project(source), b = project(receiver);
        size_t index = 0;
        for (int axis = 0; axis < 3; ++axis) {
            for (float sign : { -1.0f, 1.0f }) {
                const auto& echo = response.echoes[index++];
                if (echo.peak <= 0.0f)
                    continue;
                const auto start = response.direct();
                const auto duration = (response.full() - response.wet()) * 0.55;
                const float travel = time < 0.0 ? 1.0f : static_cast<float>((time - start) / (echo.time - start));
                const float strength = 0.55f + 0.45f * intensity(echo.peak / response.earlyPeak);
                const float alpha = amount * strength * (time < 0.0 ? 1.0f
                    : juce::jlimit(0.0f, 1.0f, travel * 3.0f)
                        * static_cast<float>(std::exp(-std::max(0.0, time - echo.time) / duration)));
                if (alpha < 0.01f)
                    continue;
                Position bounce { 0.0f, 0.0f, 0.0f };
                if (axis == 0)
                    bounce = { sign * 0.5f, -sign * 0.08f, -0.02f };
                else if (axis == 1)
                    bounce = { sign * -0.08f, sign * 0.5f, 0.02f };
                else
                    bounce = { sign * 0.03f, 0.06f, sign * 0.5f };
                const auto p = project(bounce);
                juce::Path ray;
                ray.startNewSubPath(a);
                ray.lineTo(p);
                ray.lineTo(b);
                g.setColour(gold.withAlpha(0.15f * alpha));
                g.strokePath(ray, juce::PathStrokeType(4.0f));
                g.setColour(gold.withAlpha(std::min(1.0f, alpha * 1.15f)));
                g.strokePath(ray, juce::PathStrokeType(0.85f + 0.6f * alpha));
                glow(g, p, 12.0f, gold, 0.48f * alpha);
                dot(g, p, 1.2f + 2.0f * alpha, gold.withAlpha(std::sqrt(alpha)));
                if (travel < 1.0f) {
                    const auto head = ray.getPointAlongPath(travel * ray.getLength());
                    dot(g, head, 2.3f, ink.withAlpha(alpha));
                }
            }
        }
    }

public:
    explicit RoomField(float size)
        : scale(0.79f + 0.21f * (size - MinRoomsize) / (MaxRoomsize - MinRoomsize)) {}

    Point handle() const { return project({ 0.5f, -0.5f, 0.0f }); }

    void draw(juce::Graphics& g, const RoomResponse& response, double time,
              int focus, float output, const std::array<float, 3>& levels) const
    {
        const auto emphasis = [focus](int i) {
            if (focus < 0 || focus == roomIndex || focus == i || (focus == reverbIndex && i != distanceIndex)
                || ((focus == decayIndex || focus == ratioIndex) && i == lateIndex))
                return 1.0f;
            return 0.23f;
        };

        enclosure(g);
        const auto activity = [&](size_t i) {
            return time < 0.0 && response.gains[i] > 0.0f ? levels[i] : 0.0f;
        };
        diffuse(g, response, time, emphasis(lateIndex), activity(2));
        reflections(g, response, time, emphasis(earlyIndex) * std::min(1.0f, intensity(response.gains[1]) + 0.64f * activity(1)));

        const auto a = project(source), b = project(receiver);
        const float direct = emphasis(distanceIndex) * std::min(1.0f, intensity(response.gains[0]) + 0.38f * activity(0));
        const float travel = time < 0.0 ? 1.0f : static_cast<float>(time / response.direct());
        const float flash = direct * std::exp(-std::max(0.0f, travel - 1.0f) * 6.0f);
        if (flash > 0.005f) {
            const auto p = a + (b - a) * std::min(travel, 1.0f);
            g.setColour(ice.withAlpha(0.25f * flash));
            g.drawLine({ a, p }, 8.0f + 7.0f * activity(0));
            g.setColour(ice.withAlpha(flash));
            g.drawLine({ a, p }, 1.5f + 2.0f * flash);
            g.setColour(ink.withAlpha(flash));
            g.drawLine({ a, p }, 1.0f);
            if (time < 0.0) {
                const auto centrePoint = a + (b - a) * 0.54f;
                const auto angle = a.getAngleToPoint(b);
                juce::Path arrow;
                arrow.addTriangle(centrePoint.getPointOnCircumference(6.5f, angle),
                                  centrePoint.getPointOnCircumference(6.5f, angle + 2.3f),
                                  centrePoint.getPointOnCircumference(6.5f, angle - 2.3f));
                g.setColour(ink.withAlpha(flash));
                g.fillPath(arrow);
            }
            if (travel < 1.0f) {
                glow(g, p, 19.0f, ice, 0.8f * flash);
                dot(g, p, 3.1f, ink);
            }
        }

        const auto pin = [&](Point p, bool emitter) {
            const auto level = emitter ? activity(0) : output;
            const auto c = emitter ? ice : ink;
            glow(g, p, 17.0f + level * 14.0f, c, 0.45f + 0.48f * level);
            dot(g, p, 10.0f, inset);
            g.setColour(c);
            const auto ring = juce::Rectangle<float>(20.0f, 20.0f).withCentre(p);
            g.drawEllipse(ring, 1.35f);
            if (emitter) {
                for (int i = -2; i < 3; ++i) {
                    const float x = p.x + 2.5f * static_cast<float>(i);
                    const float h = 5.2f - 1.85f * static_cast<float>(std::abs(i));
                    g.drawLine(x, p.y - h, x, p.y + h, 1.5f);
                }
            } else {
                g.drawEllipse(ring.expanded(3.5f + 4.5f * level), 1.15f);
                dot(g, p, 4.0f, c);
            }
        };
        pin(a, true);
        pin(b, false);

        if (time < 0.0) {
            const auto h = handle();
            const auto colour = focus == roomIndex ? mint : silver;
            const auto grip = juce::Rectangle<float>(14.0f, 20.0f).withCentre(h);
            g.setColour(inset);
            g.fillRoundedRectangle(grip, 4.0f);
            g.setColour(colour.withAlpha(focus == roomIndex ? 1.0f : 0.72f));
            g.drawRoundedRectangle(grip, 4.0f, 1.1f);
            for (float dx : { -1.5f, 1.5f })
                g.drawLine(h.x + dx, h.y - 4.0f, h.x + dx, h.y + 4.0f, 1.2f);
        }
    }

private:
    Point centre { 167.0f, 155.0f };
    float scale = 1.0f;
};
}
