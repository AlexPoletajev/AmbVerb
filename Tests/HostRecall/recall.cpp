// Compare the saved state of local AmbVerb VST3 builds across fresh processes.
// Only load trusted test builds and state files made by the accompanying script.
#include <juce_audio_processors_headless/juce_audio_processors_headless.h>
#include <array>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace juce;

namespace
{
constexpr int blockSize = 512;
constexpr int blockCount = 64;
constexpr double sampleRate = 48000.0;
constexpr size_t maxBytes = 1024 * 1024;
constexpr std::array<const char*, 7> names {
    "Early Reflections Volume", "Late Reverb Volume", "ER/LR Volume",
    "Distance", "Room Size", "T60 (0 Hz)", "T60 Ratio"
};
constexpr std::array<float, 7> values { 0.83f, 0.61f, 0.93f, 0.42f, 0.37f, 0.2f, 0.4f };

void require(bool ok, const std::string& reason)
{
    if (!ok)
        throw std::runtime_error(reason);
}

MemoryBlock loadState(const char* path)
{
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    const auto length = input.tellg();
    require(input.good() && length > 0 && length <= static_cast<std::streamoff>(maxBytes),
            "Empty, missing or oversized state");
    MemoryBlock state(static_cast<size_t>(length));
    input.seekg(0);
    input.read(static_cast<char*>(state.getData()), length);
    require(input.good(), "Incomplete state");
    return state;
}

void render(AudioPluginInstance& fx, int channels, const char* path)
{
    // One impulse per channel with different offsets, amplitudes and signs.
    // The test stores raw Float32 samples ordered by block, channel, frame.
    std::ofstream out(path, std::ios::binary);
    MidiBuffer midi;
    AudioBuffer<float> wave(channels, blockSize);
    for (int block = 0; block < blockCount; ++block)
    {
        wave.clear();
        if (block == 0)
            for (int c = 0; c < channels; ++c)
                wave.setSample(c, c * 7, (c % 2 ? -0.2f : 0.2f) / (1 + c));

        fx.processBlock(wave, midi);
        for (int c = 0; c < channels; ++c)
        {
            const auto* signal = wave.getReadPointer(c);
            for (int i = 0; i < blockSize; ++i)
                if (!std::isfinite(signal[i]))
                    throw std::runtime_error("Non-finite audio sample");

            out.write(reinterpret_cast<const char*>(signal), blockSize * sizeof(float));
        }
    }
    out.close();
    require(out.good(), "Cannot write test response");
}

void recall(bool save, const char* path, int order, const char* statePath, const char* audioPath)
{
    ScopedJuceInitialiser_GUI initialise;
    VST3PluginFormatHeadless vst;
    OwnedArray<PluginDescription> desc;
    vst.findAllTypesForFile(desc, String::fromUTF8(path));
    require(desc.size() == 1 && desc[0]->name.containsIgnoreCase("AmbVerb"),
            "Expected one AmbVerb plug-in");

    String error;
    auto fx = vst.createInstanceFromDescription(*desc[0], sampleRate, blockSize, error);
    require(fx != nullptr, error.toStdString());
    const int initial = fx->getTotalNumInputChannels();
    fx->releaseResources();

    // -1 keeps the original fixed third-order layout. 0 selects stereo.
    // The host configures the bus independently from the parameter state.
    int channels = 16;
    if (order >= 0)
    {
        const auto bus = order == 0 ? AudioChannelSet::stereo() : AudioChannelSet::ambisonic(order);
        require(fx->setBusesLayout({ { bus }, { bus } }), "Bus layout rejected");
        channels = bus.size();
    }

    std::array<AudioProcessorParameter*, names.size()> parameters {};
    for (size_t i = 0; i < names.size(); ++i)
    {
        for (auto* p : fx->getParameters())
            if (p->getName(80) == names[i])
                parameters[i] = p;

        require(parameters[i] != nullptr, std::string("Missing parameter ") + names[i]);
    }

    MemoryBlock state;
    if (save)
    {
        for (size_t i = 0; i < parameters.size(); ++i)
            parameters[i]->setValueNotifyingHost(values[i]);
    }
    else
    {
        state = loadState(statePath);
        fx->setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    }

    fx->prepareToPlay(sampleRate, blockSize);
    require(fx->getTotalNumInputChannels() == channels &&
            fx->getTotalNumOutputChannels() == channels, "Unexpected channel count");
    render(*fx, channels, audioPath);

    if (save)
    {
        fx->getStateInformation(state);
        require(state.getSize() > 0 && state.getSize() <= maxBytes, "Unexpected state size");
        std::ofstream out(statePath, std::ios::binary);
        out.write(static_cast<const char*>(state.getData()), state.getSize());
        out.close();
        require(out.good(), "Cannot write state");
    }

    std::cout << std::setprecision(9) << "{\"initial\":" << initial << ",\"bus\":" << channels
              << ",\"bytes\":" << state.getSize() << ",\"values\":[";
    for (size_t i = 0; i < parameters.size(); ++i)
        std::cout << (i == 0 ? "" : ",") << parameters[i]->getValue();

    std::cout << "]}\n";
    fx->releaseResources();
}
} // namespace

int main(int argc, char** argv)
{
    try
    {
        require(argc == 6, "Usage: HostRecall save|restore PLUGIN ORDER STATE RAW-FLOAT32");
        const std::string mode(argv[1]), order(argv[3]);
        require(mode == "save" || mode == "restore", "Choose save or restore");
        require(order == "-1" || (order.size() == 1 && order.front() >= '0' && order.front() <= '7'),
                "Expected -1 (original), 0 (stereo) or order 1 to 7");
        recall(mode == "save", argv[2], std::stoi(order), argv[4], argv[5]);
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
