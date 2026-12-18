#include "PluginProcessor.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>
#include <numeric>
#include <vector>

namespace
{
using Clock = std::chrono::steady_clock;

struct Options
{
    int order = DefaultAmbisonicsOrder;
    int sampleRate = 48000;
    int roomSize = 1700;
    int inputChannels = 0;
    int warmupBlocks = 512; // Fill the longest early filter even at 64 frames per callback.
    int measuredBlocks = 128;
    bool pathMeter = false;
    juce::File jsonOutput;

    [[nodiscard]] int partitionSize() const noexcept
    {
        return earlyPartitionSize(reflectionSpacing(static_cast<float>(roomSize)));
    }
};

bool parsePositiveInteger(const char* text, int& value)
{
    const auto parsed = juce::String(text).getIntValue();

    if (parsed <= 0)
        return false;

    value = parsed;
    return true;
}

bool parseOptions(int argc, char* argv[], Options& options)
{
    for (int i = 1; i < argc; ++i) {
        const juce::String argument(argv[i]);

        if (argument == "--order" && i + 1 < argc) {
            if (!parsePositiveInteger(argv[++i], options.order) || options.order > MaxAmbisonicsOrder)
                return false;
        } else if (argument == "--inputs" && i + 1 < argc) {
            if (!parsePositiveInteger(argv[++i], options.inputChannels))
                return false;
        } else if (argument == "--sample-rate" && i + 1 < argc) {
            if (!parsePositiveInteger(argv[++i], options.sampleRate)
                || options.sampleRate < 8000 || options.sampleRate > 96000)
                return false;
        } else if (argument == "--room" && i + 1 < argc) {
            if (!parsePositiveInteger(argv[++i], options.roomSize)
                || options.roomSize < MinRoomsize || options.roomSize > MaxRoomsize)
                return false;
        } else if (argument == "--warmup" && i + 1 < argc) {
            if (! parsePositiveInteger(argv[++i], options.warmupBlocks))
                return false;
        } else if (argument == "--blocks" && i + 1 < argc) {
            if (! parsePositiveInteger(argv[++i], options.measuredBlocks))
                return false;
        } else if (argument == "--path-meter") {
            options.pathMeter = true;
        } else if (argument == "--json" && i + 1 < argc) {
            options.jsonOutput = juce::File::getCurrentWorkingDirectory()
                                     .getChildFile(argv[++i]);
        } else {
            return false;
        }
    }

    return true;
}

bool setParameter(AmbVerbAudioProcessor& processor, const char* id, float value)
{
    auto* parameter = processor.getParameterState().getParameter(id);

    if (parameter == nullptr)
        return false;

    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    return true;
}

bool setBenchmarkParameters(AmbVerbAudioProcessor& processor, int roomSize)
{
    return setParameter(processor, ParameterIDs::earlyRefVolume, 0.82f)
        && setParameter(processor, ParameterIDs::fdnVolume, 0.76f)
        && setParameter(processor, ParameterIDs::reverbVolume, 0.9f)
        && setParameter(processor, ParameterIDs::distance, 0.32f)
        && setParameter(processor, ParameterIDs::roomSize, static_cast<float>(roomSize))
        && setParameter(processor, ParameterIDs::fdnT60, 3.2f)
        && setParameter(processor, ParameterIDs::fdnT60Ratio, 0.18f);
}

void fillInput(juce::AudioBuffer<float>& buffer, int blockIndex, int activeChannels)
{
    constexpr double twoPi = juce::MathConstants<double>::twoPi;

    if (activeChannels < buffer.getNumChannels())
        buffer.clear();
    for (int channel = 0; channel < activeChannels; ++channel) {
        auto* samples = buffer.getWritePointer(channel);
        const double frequency = 0.0007 * static_cast<double>(channel + 1);

        for (int sample = 0; sample < buffer.getNumSamples(); ++sample) {
            const auto absoluteSample = blockIndex * buffer.getNumSamples() + sample;
            samples[sample] = static_cast<float>(
                0.01 * std::sin(twoPi * frequency * static_cast<double>(absoluteSample)));
        }
    }
}

double percentile(std::vector<double> values, double fraction)
{
    std::sort(values.begin(), values.end());
    const auto index = static_cast<std::size_t>(std::ceil(
        fraction * static_cast<double>(values.size() - 1)));
    return values[index];
}

juce::var benchmarkCase(AmbVerbAudioProcessor& processor,
                        double sampleRate,
                        int blockSize,
                        const Options& options)
{
    const auto prepareStart = Clock::now();
    processor.prepareToPlay(sampleRate, blockSize);
    const auto prepareEnd = Clock::now();

    juce::AudioBuffer<float> buffer(processor.getTotalNumInputChannels(), blockSize);
    juce::MidiBuffer midi;

    for (int block = 0; block < options.warmupBlocks; ++block) {
        fillInput(buffer, block, options.inputChannels);
        processor.processBlock(buffer, midi);
    }

    std::vector<double> blockTimes;
    blockTimes.reserve(static_cast<std::size_t>(options.measuredBlocks));

    for (int block = 0; block < options.measuredBlocks; ++block) {
        fillInput(buffer, block + options.warmupBlocks, options.inputChannels);
        const auto start = Clock::now();
        processor.processBlock(buffer, midi);
        const auto end = Clock::now();
        blockTimes.push_back(
            std::chrono::duration<double, std::micro>(end - start).count());
    }

    processor.releaseResources();

    const double mean = std::accumulate(blockTimes.begin(), blockTimes.end(), 0.0)
        / static_cast<double>(blockTimes.size());
    const double blockBudget = 1.0e6 * static_cast<double>(blockSize) / sampleRate;
    auto result = std::make_unique<juce::DynamicObject>();
    result->setProperty("sampleRate", sampleRate);
    result->setProperty("blockSize", blockSize);
    result->setProperty("partitionSize", options.partitionSize());
    result->setProperty("convolutionFftSize", 2 * options.partitionSize());
    result->setProperty("workWindow", earlyWorkWindow(reflectionSpacing(static_cast<float>(options.roomSize))));
    result->setProperty("correctionPartitionSize",
                        correctionPartitionSize(sampleRate, static_cast<float>(options.roomSize)));
    result->setProperty("prepareUs",
                        std::chrono::duration<double, std::micro>(prepareEnd - prepareStart)
                            .count());
    result->setProperty("meanUs", mean);
    result->setProperty("p50Us", percentile(blockTimes, 0.50));
    result->setProperty("p95Us", percentile(blockTimes, 0.95));
    result->setProperty("p99Us", percentile(blockTimes, 0.99));
    result->setProperty("maxUs", *std::max_element(blockTimes.begin(), blockTimes.end()));
    result->setProperty("realtimeLoad", mean / blockBudget);
    result->setProperty("overBudgetBlocks", static_cast<int>(std::count_if(
        blockTimes.begin(), blockTimes.end(), [blockBudget](double t) { return t > blockBudget; })));
    return juce::var(result.release());
}

juce::String platformName()
{
   #if JUCE_MAC
    return "macOS";
   #elif JUCE_WINDOWS
    return "Windows";
   #elif JUCE_LINUX
    return "Linux";
   #else
    return "Unknown";
   #endif
}
}

int main(int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI juceInitialiser;
    Options options;

    if (! parseOptions(argc, argv, options)) {
        std::cerr << "Usage: AmbVerbDspBenchmark [--order 1-7] [--inputs N] [--sample-rate HZ] "
                     "[--room 1000-2000] [--warmup N] [--blocks N] [--path-meter] [--json FILE]\n";
        return 2;
    }

    const auto constructorStart = Clock::now();
    auto processor = std::make_unique<AmbVerbAudioProcessor>();
    const auto constructorEnd = Clock::now();

   #if defined(AMBVERB_STEREO_COMPATIBILITY)
    if (options.order != ReferenceOrder) {
        std::cerr << "The stereo build uses order 3 internally\n";
        return 2;
    }
   #else
    const auto layout = juce::AudioChannelSet::ambisonic(options.order);
    if (!processor->setBusesLayout({ { layout }, { layout } })) {
        std::cerr << "Requested channel layout rejected\n";
        return 1;
    }
   #endif
    if (options.inputChannels == 0)
        options.inputChannels = processor->getTotalNumInputChannels();
    if (options.inputChannels > processor->getTotalNumInputChannels()) {
        std::cerr << "Input signal count exceeds the bus size\n";
        return 2;
    }
    if (! setBenchmarkParameters(*processor, options.roomSize)) {
        std::cerr << "Could not configure benchmark parameters\n";
        return 1;
    }

    auto report = std::make_unique<juce::DynamicObject>();
    report->setProperty("schemaVersion", 3);
    report->setProperty("platform", platformName());
    report->setProperty("operatingSystem", juce::SystemStats::getOperatingSystemName());
    report->setProperty("cpu", juce::SystemStats::getCpuModel());
    report->setProperty("ambisonicsOrder", options.order);
    report->setProperty("channels", processor->getTotalNumInputChannels());
    report->setProperty("activeInputs", options.inputChannels);
    report->setProperty("pathMeter", options.pathMeter);
    if (options.pathMeter)
        processor->enablePathMeter(true);
    report->setProperty("roomSize", options.roomSize);
    report->setProperty("delayLines", delayLineCount(channelCountForOrder(options.order)));
    report->setProperty("fftSize", 2 * options.partitionSize());
    report->setProperty("runtimeConvolution", "scheduled-early-and-split-fdn");
    report->setProperty("warmupBlocks", options.warmupBlocks);
    report->setProperty("measuredBlocks", options.measuredBlocks);
    report->setProperty("constructorUs",
                        std::chrono::duration<double, std::micro>(constructorEnd - constructorStart)
                            .count());

    juce::Array<juce::var> cases;

    for (const int blockSize : { 64, 128, 256, 512, 1024 })
        cases.add(benchmarkCase(*processor, options.sampleRate, blockSize, options));

    report->setProperty("cases", cases);
    const auto json = juce::JSON::toString(juce::var(report.release()), true);
    std::cout << json << '\n';

    if (options.jsonOutput != juce::File()) {
        if (! options.jsonOutput.getParentDirectory().createDirectory()) {
            std::cerr << "Could not create "
                      << options.jsonOutput.getParentDirectory().getFullPathName() << '\n';
            return 1;
        }

        if (! options.jsonOutput.replaceWithText(json)) {
            std::cerr << "Could not write " << options.jsonOutput.getFullPathName() << '\n';
            return 1;
        }
    }

    return 0;
}
