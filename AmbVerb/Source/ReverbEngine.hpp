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
   #if defined(AMBVERB_SPATIAL_STEREO)
    // The scene renderer computes all four direct paths separately.
    static constexpr bool renderDirect = false;
   #else
    static constexpr bool renderDirect = true;
   #endif

    ReverbEngine(RoomSettings room, int channels, double sampleRate,
                 std::shared_ptr<const ScheduledConvolution::Filters> filters, int workers = 0)
        : settings(room), onset(wetOnset(room.size)),
          output(channels, MaxChunkSize), early(std::make_unique<ScheduledConvolution>(
              std::move(filters), workers >= 1)),
          late(channels, sampleRate, room.size, room.decay, room.ratio, workers >= 2),
          earlyOutput(channels, MaxChunkSize), directHistory(renderDirect ? channels : 0, DelayBufferSize),
          earlyHistory(channels, DelayBufferSize)
    {
        jassert(onset >= early->latency());
        output.clear();
        earlyOutput.clear();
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

        // The entire chunk fits alongside the delayed reads. Dampen before
        // mixing so the split transition can reuse earlyOutput as scratch.
        const auto* const* raw = rawOutput.getArrayOfReadPointers();
        auto* const* damped = earlyHistory.getArrayOfWritePointers();
        ambverb::dsp::forChannelGroups(output.getNumChannels(), [&](size_t base, auto width) {
            constexpr size_t count = decltype(width)::value;
            std::array<float, count> levels;
            std::copy_n(previous.data() + base, count, levels.data());
            for (int i = 0; i < samples; ++i) {
                const int pos = (writePosition + i) & mask;
                for (size_t j = 0; j < count; ++j) {
                    levels[j] = static_cast<float>(raw[base + j][i] * gain + levels[j] * pole);
                    damped[base + j][pos] = levels[j];
                }
            }
            std::copy_n(levels.data(), count, previous.data() + base);
        });

        for (int ch = 0; ch < output.getNumChannels(); ++ch) {
            auto* direct = renderDirect ? directHistory.getWritePointer(ch) : nullptr;
            const auto* reflections = earlyHistory.getReadPointer(ch);
            auto* result = output.getWritePointer(ch);
            auto* split = splitInput != nullptr ? earlyOutput.getWritePointer(ch) : nullptr;
            for (int i = 0; i < samples; ++i) {
                const int pos = writePosition + i;
                float dry = 0.f;
                if constexpr (renderDirect) {
                    direct[pos & mask] = input[ch][i];
                    dry = direct[(pos + DelayBufferSize - directDelay) & mask] * gains[0][i];
                }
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
                        (*peaks)[0] = std::max((*peaks)[0], std::abs(dry));
                        (*peaks)[1] = std::max((*peaks)[1], std::abs(wet));
                        (*peaks)[2] = std::max((*peaks)[2], std::abs(result[i] * gains[2][i]));
                    }
                }
                result[i] = dry
                    + (split != nullptr ? 0.0f : wet) + result[i] * gains[2][i];
            }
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
