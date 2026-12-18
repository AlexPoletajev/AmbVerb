#pragma once

#include "EarlyReflections.hpp"
#include "FeedbackDelayNetwork.hpp"

struct RoomSettings
{
    float size, decay, ratio;

    bool operator==(const RoomSettings& other) const noexcept
    {
        return juce::approximatelyEqual(size, other.size)
            && juce::approximatelyEqual(decay, other.decay)
            && juce::approximatelyEqual(ratio, other.ratio);
    }
};

// All state for one room. Construct outside processBlock and keep the old
// room alive while the new delay lines fill. Inputs and gains are read-only
// so the two rooms can render the same block during the transition.
class ReverbEngine
{
public:
    ReverbEngine(RoomSettings room, int channels, double sampleRate,
                 std::shared_ptr<const ScheduledConvolution::Filters> filters)
        : settings(room), onset(wetOnset(room.size)),
          output(channels, MaxChunkSize), early(std::make_unique<ScheduledConvolution>(std::move(filters))),
          late(channels, sampleRate, room.size, room.decay, room.ratio),
          earlyOutput(channels, MaxChunkSize), directHistory(channels, DelayBufferSize),
          earlyHistory(channels, DelayBufferSize)
    {
        jassert(onset >= early->latency());
        directHistory.clear();
        earlyHistory.clear();
    }

    void reset() noexcept
    {
        early->reset();
        late.reset();
        directHistory.clear();
        earlyHistory.clear();
        previous.fill(0.0f);
        writePosition = 0;
    }

    // When the spacing stays the same, use one live convolution for both
    // rooms. It keeps its full input history across changes to the damping.
    void beginTransition(const ReverbEngine& source) noexcept
    {
        shareEarly = reflectionSpacing(settings.size) == reflectionSpacing(source.settings.size);
        if (juce::approximatelyEqual(settings.size, source.settings.size))
            late.copyTailFrom(source.late);
    }

    void finishTransition(ReverbEngine& source) noexcept
    {
        if (shareEarly)
            early.swap(source.early);
        shareEarly = false;
    }

    bool sharesReflections() const noexcept { return shareEarly; }
    const float* transitionReflections(int ch) const noexcept { return earlyOutput.getReadPointer(ch); }

    template <bool meter = false>
    void process(const float* const* input, const float* const* gains, int samples,
                 const ReverbEngine* source = nullptr,
                 const float* const* splitInput = nullptr,
                 std::array<float, 3>* peaks = nullptr) noexcept
    {
        jassert(!shareEarly || source != nullptr);
        if (!shareEarly)
            early->process(splitInput != nullptr ? splitInput : input,
                           earlyOutput.getArrayOfWritePointers(), samples);
        const auto& rawOutput = shareEarly ? source->earlyOutput : earlyOutput;
        late.process(input[0], output.getArrayOfWritePointers(), samples);

        constexpr int mask = DelayBufferSize - 1;
        static_assert((DelayBufferSize & mask) == 0);
        const int directDelay = onset - DirectLead;
        const int earlyDelay = onset - early->latency();
        const double gain = late.dampingGain(), pole = late.dampingPole();

        for (int ch = 0; ch < output.getNumChannels(); ++ch) {
            auto* direct = directHistory.getWritePointer(ch);
            auto* reflections = earlyHistory.getWritePointer(ch);
            const auto* raw = rawOutput.getReadPointer(ch);
            auto* result = output.getWritePointer(ch);
            auto* split = splitInput != nullptr ? earlyOutput.getWritePointer(ch) : nullptr;
            float level = previous[static_cast<size_t>(ch)];
            for (int i = 0; i < samples; ++i) {
                const int pos = writePosition + i;
                level = static_cast<float>(raw[i] * gain + level * pole);
                direct[pos & mask] = input[ch][i];
                reflections[pos & mask] = level;
                const float wet = reflections[(pos + DelayBufferSize - earlyDelay) & mask] * gains[1][i];
                if (split != nullptr)
                    split[i] = wet;
                // Only meter the stable room. Stereo folds back W and Y.
                // Keep all three observations out of the closed-editor path.
                if constexpr (meter) {
                   #if defined(AMBVERB_STEREO_COMPATIBILITY)
                    if (ch < 2)
                   #endif
                    {
                        const float dry = direct[(pos + DelayBufferSize - directDelay) & mask] * gains[0][i];
                        (*peaks)[0] = std::max((*peaks)[0], std::abs(dry));
                        (*peaks)[1] = std::max((*peaks)[1], std::abs(wet));
                        (*peaks)[2] = std::max((*peaks)[2], std::abs(result[i] * gains[2][i]));
                    }
                }
                result[i] = direct[(pos + DelayBufferSize - directDelay) & mask] * gains[0][i]
                    + (split != nullptr ? 0.0f : wet) + result[i] * gains[2][i];
            }
            previous[static_cast<size_t>(ch)] = level;
        }
        writePosition = (writePosition + samples) & mask;
    }

    const RoomSettings settings;
    const int onset;
    juce::AudioBuffer<float> output;

private:
    bool shareEarly = false;
    std::unique_ptr<ScheduledConvolution> early;
    FDN late;
    juce::AudioBuffer<float> earlyOutput, directHistory, earlyHistory;
    std::array<float, MaxAmbisonicsChannels> previous {};
    int writePosition = 0;
};
