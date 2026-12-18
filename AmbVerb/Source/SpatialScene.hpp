#pragma once

#include <JuceHeader.h>
#include <array>
#include <cmath>

namespace ambverb::spatial
{
struct Control
{
    const char* id;
    const char* name;
    float low, high, initial, step;
    const char* unit;
};

// Top view in metres. +x is right, +y is forward. Bearings are clockwise
// from +y. Heights are relative to the plane of the microphones.
inline constexpr std::array<Control, 16> controls {{
    { "SourceLX", "Source L X", -3, 3, -1.25f, .01f, "m" },
    { "SourceLY", "Source L Y", -1.8f, 1.8f, 1.05f, .01f, "m" },
    { "SourceLRadius", "Source L Radius", 0, 1.6f, .35f, .01f, "m" },
    { "SourceLHeight", "Source L Height", -2, 2, .30f, .01f, "m" },
    { "SourceRX", "Source R X", -3, 3, 1.25f, .01f, "m" },
    { "SourceRY", "Source R Y", -1.8f, 1.8f, 1.05f, .01f, "m" },
    { "SourceRRadius", "Source R Radius", 0, 1.6f, .35f, .01f, "m" },
    { "SourceRHeight", "Source R Height", -2, 2, .30f, .01f, "m" },
    { "MicLX", "Mic L X", -3, 3, -.29f, .01f, "m" },
    { "MicLY", "Mic L Y", -1.8f, 1.8f, -.85f, .01f, "m" },
    { "MicLAim", "Mic L Bearing", -180, 180, -35, 1, "deg" },
    { "MicLFocus", "Mic L Focus", 0, 7, 1.5f, .01f, "" },
    { "MicRX", "Mic R X", -3, 3, .29f, .01f, "m" },
    { "MicRY", "Mic R Y", -1.8f, 1.8f, -.85f, .01f, "m" },
    { "MicRAim", "Mic R Bearing", -180, 180, 35, 1, "deg" },
    { "MicRFocus", "Mic R Focus", 0, 7, 1.5f, .01f, "" }
}};

using Scene = std::array<float, controls.size()>;

inline void addParameters(juce::AudioProcessorValueTreeState::ParameterLayout& layout)
{
    for (const auto& c : controls)
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID { c.id, 1 }, c.name,
            juce::NormalisableRange<float> { c.low, c.high, c.step }, c.initial,
            juce::AudioParameterFloatAttributes().withLabel(c.unit)));
}

// Interpolate between adjacent integer powers of a cardioid. Even the
// narrowest lobe is a polynomial representable at order seven.
inline float pickup(float cosine, float focus) noexcept
{
    const float v = juce::jlimit(0.f, 1.f, .5f + .5f * cosine);
    const int power = static_cast<int>(focus);
    float gain = 1.f;
    for (int i = 0; i < power; ++i)
        gain *= v;
    return gain * (1.f + (focus - static_cast<float>(power)) * (v - 1.f));
}
}
