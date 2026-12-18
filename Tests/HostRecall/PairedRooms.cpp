// Cross-check each gain-automated block on two 64-channel VST3s. This
// compares their work on the same thread, without testing a DAW deadline.
#include <juce_audio_processors_headless/juce_audio_processors_headless.h>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <thread>

namespace {
constexpr int rate = 48000, block = 128, channels = 64;
constexpr int warmup = 256, measured = 1024, tail = 256;
constexpr std::array<const char*, 7> names {
    "Room Size", "T60 (0 Hz)", "T60 Ratio", "Distance",
    "Early Reflections Volume", "Late Reverb Volume", "ER/LR Volume"
};

struct Instance {
    std::unique_ptr<juce::AudioPluginInstance> plugin;
    std::array<juce::AudioProcessorParameter*, names.size()> parameters {};
    juce::AudioBuffer<float> data {channels, block};
    juce::MidiBuffer midi;
    double elapsed = 0.0;

    bool load(juce::VST3PluginFormatHeadless& format, const char* path) {
        juce::OwnedArray<juce::PluginDescription> desc;
        format.findAllTypesForFile(desc, juce::String::fromUTF8(path));
        if (desc.size() != 1 || !desc[0]->name.containsIgnoreCase("AmbVerb"))
            return false;
        juce::String error;
        plugin = format.createInstanceFromDescription(*desc[0], rate, block, error);
        if (!plugin)
            return false;
        plugin->releaseResources();
        const auto bus = juce::AudioChannelSet::ambisonic(7);
        if (!plugin->setBusesLayout({{bus}, {bus}}))
            return false;
        for (size_t i = 0; i < names.size(); ++i) {
            for (auto* p : plugin->getParameters())
                if (p->getName(64) == names[i])
                    parameters[i] = p;
            if (!parameters[i])
                return false;
        }
        return true;
    }

    void prepare(int room) {
        const float size = float(room - 1000) / 1000.0f;
        parameters[0]->setValueNotifyingHost(size);
        parameters[1]->setValueNotifyingHost(0.3f + 0.2f * size);
        parameters[2]->setValueNotifyingHost(0.1f + 0.8f * size);
        plugin->prepareToPlay(rate, block);
        elapsed = 0.0;
    }

    void process(int t) {
        const float v = 0.5f + 0.4f * std::sin(0.02f * t);
        parameters[3]->setValueNotifyingHost(v);
        parameters[4]->setValueNotifyingHost(1.0f - v);
        parameters[5]->setValueNotifyingHost(v);
        parameters[6]->setValueNotifyingHost(0.5f + 0.5f * v);
        const auto a = std::chrono::steady_clock::now();
        plugin->processBlock(data, midi);
        const auto b = std::chrono::steady_clock::now();
        if (t >= warmup && t < warmup + measured)
            elapsed += std::chrono::duration<double, std::micro>(b - a).count();
    }
};
}

int main(int argc, char** argv) {
    if (argc != 3)
        return 1;
    juce::ScopedJuceInitialiser_GUI initialise;
    juce::VST3PluginFormatHeadless format;
    Instance pair[2];
    if (!pair[0].load(format, argv[1]) || !pair[1].load(format, argv[2]))
        return 2;

    juce::Random random(7931);
    std::puts("room,rate,block,timed_blocks,before_us,after_us,compared_samples,unequal");
    for (int room : {1000, 1460, 1499, 1500, 1637, 1700, 2000}) {
        for (auto& instance : pair)
            instance.prepare(room);
        const auto start = std::chrono::steady_clock::now();
        constexpr int n = warmup + measured + tail;
        for (int t = 0; t < n; ++t) {
            auto& in = pair[0].data;
            for (int ch = 0; ch < channels; ++ch) {
                for (int i = 0; i < block; ++i)
                    in.setSample(ch, i, t < warmup + measured ? (random.nextFloat() - 0.5f) * 0.1f : 0.0f);
                pair[1].data.copyFrom(ch, 0, in, ch, 0, block);
            }
            // Balance cache order and use the same calling thread for both.
            pair[t % 2].process(t);
            pair[1 - t % 2].process(t);
            for (int ch = 0; ch < channels; ++ch) {
                const auto* a = in.getReadPointer(ch);
                const auto* b = pair[1].data.getReadPointer(ch);
                if (std::memcmp(a, b, block * sizeof(float)) != 0) {
                    std::fprintf(stderr, "Mismatch in room %d, block %d, channel %d\n", room, t, ch);
                    return 3;
                }
                for (int i = 0; i < block; ++i)
                    if (!std::isfinite(a[i]))
                        return 4;
            }
            std::this_thread::sleep_until(start + std::chrono::nanoseconds(
                (t + 1) * static_cast<long long>(block) * 1000000000 / rate));
        }
        for (auto& instance : pair)
            instance.plugin->releaseResources();
        std::printf("%d,%d,%d,%d,%.2f,%.2f,%d,0\n", room, rate, block, measured,
                    pair[0].elapsed / measured, pair[1].elapsed / measured, n * channels * block);
        std::fflush(stdout);
    }
    return 0;
}
