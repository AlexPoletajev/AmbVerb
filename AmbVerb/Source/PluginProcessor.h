#pragma once

#include <JuceHeader.h>

#include <array>
#include <atomic>
#include <memory>

#include "CompilationFlags.h"

namespace ParameterIDs
{
inline constexpr auto earlyRefVolume = "EarlyrefVolume";
inline constexpr auto fdnVolume = "FdnVolume";
inline constexpr auto reverbVolume = "ReverbVolume";
inline constexpr auto distance = "Distance";
inline constexpr auto roomSize = "Roomsize";
inline constexpr auto fdnT60 = "FdnT60";
inline constexpr auto fdnT60Ratio = "FdnT60Ratio";
}

class AmbVerbAudioProcessor final : public juce::AudioProcessor
{
public:
    AmbVerbAudioProcessor();
    ~AmbVerbAudioProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void reset() override;

   #ifndef JucePlugin_PreferredChannelConfigurations
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
   #endif

    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    const juce::String getName() const override;
    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int index, const juce::String& newName) override;

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    [[nodiscard]] juce::AudioProcessorValueTreeState& getParameterState() noexcept
    {
        return parameterState;
    }

    [[nodiscard]] int getProcessingOrder() const noexcept { return displayOrder.load(); }
    [[nodiscard]] double getProcessingRate() const noexcept { return displayRate.load(); }
    [[nodiscard]] bool isRoomChanging() const noexcept { return changingRoom.load(); }
    float takePeak(int index) noexcept;
    void enablePathMeter(bool enable) noexcept;
    std::array<float, 3> takePathPeaks() noexcept;
    // Effective direct, reflection and tail gains before the mix ramps.
    static std::array<float, 3> mixGains(float distance, float early, float late, float reverb) noexcept;

private:
    class Renderer;
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    static float parameterToGain(float value) noexcept;
    static float distanceToGain(float value) noexcept;

    juce::AudioProcessorValueTreeState parameterState;

    std::atomic<float>* earlyRefVolumeParameter = nullptr;
    std::atomic<float>* fdnVolumeParameter = nullptr;
    std::atomic<float>* reverbVolumeParameter = nullptr;
    std::atomic<float>* distanceParameter = nullptr;
    std::atomic<float>* roomSizeParameter = nullptr;
    std::atomic<float>* fdnT60Parameter = nullptr;
    std::atomic<float>* fdnT60RatioParameter = nullptr;

    std::atomic<int> displayOrder { DefaultAmbisonicsOrder };
    std::atomic<double> displayRate { 0.0 };
    std::atomic<bool> changingRoom { false };
    std::array<std::atomic<float>, MaxAmbisonicsChannels> peaks {};
    std::atomic<int> meterUsers { 0 };
    std::array<std::atomic<float>, 3> pathPeaks {};
    std::unique_ptr<Renderer> renderer;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AmbVerbAudioProcessor)
};
