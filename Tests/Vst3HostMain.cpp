#include <juce_audio_processors/juce_audio_processors.h>

#include <cmath>
#include <iostream>
#include <vector>

// Exercise the built bundle, including the wrapper's ACN bus negotiation.
// Create and reopen the plug-in view through the actual VST3 controller.
// No installation, scan of unrelated plug-ins, window or audio device is required.
int main(int argc, char** argv)
{
    if (argc != 3)
        return 2;

    juce::ScopedJuceInitialiser_GUI initialise;
    juce::VST3PluginFormat format;
    juce::OwnedArray<juce::PluginDescription> descriptions;
    format.findAllTypesForFile(descriptions, juce::String::fromUTF8(argv[1]));
    if (descriptions.size() != 1) {
        std::cerr << "Could not load exactly one VST3 from " << argv[1] << '\n';
        return 1;
    }

    juce::String error;
    auto plugin = format.createInstanceFromDescription(*descriptions[0], 48000, 512, error);
    if (!plugin) {
        std::cerr << error << '\n';
        return 1;
    }

    const int initialOrder = juce::String(argv[2]).getIntValue();
    const auto initial = initialOrder == 0 ? juce::AudioChannelSet::stereo()
                                            : juce::AudioChannelSet::ambisonic(initialOrder);
    if (plugin->getChannelLayoutOfBus(true, 0) != initial
        || plugin->getChannelLayoutOfBus(false, 0) != initial) {
        std::cerr << "Unexpected default VST3 layout\n";
        return 1;
    }

    plugin->prepareToPlay(48000.0, 256);
   #if defined(AMBVERB_SPATIAL_STEREO)
    constexpr double aspect = 0.736;
   #else
    constexpr double aspect = 0.64;
   #endif
    for (int pass = 0; pass < 2; ++pass) {
        if (!plugin->hasEditor()) {
            std::cerr << "The VST3 controller did not expose a view\n";
            return 1;
        }
        std::unique_ptr<juce::AudioProcessorEditor> editor(plugin->createEditorAndMakeActive());
        if (editor == nullptr || editor->getWidth() < 400 || editor->getHeight() < 256
            || !editor->isResizable()
            || std::abs(editor->getWidth() * aspect - editor->getHeight()) > 2.0) {
            std::cerr << "Invalid VST3 view bounds or resizing support\n";
            return 1;
        }
        std::cout << "VST3 editor " << pass + 1 << ": " << editor->getWidth()
                  << " x " << editor->getHeight() << ", resizable\n";
    }

    const std::vector<int> orders = initialOrder == 0 ? std::vector<int>{ 0 }
                                                      : std::vector<int>{ 1, 2, 3, 4, 5, 6, 7, 3 };
    for (const int order : orders) {
        const auto bus = order == 0 ? juce::AudioChannelSet::stereo()
                                    : juce::AudioChannelSet::ambisonic(order);
        const int channels = bus.size();
        for (const double rate : { 44100.0, 48000.0, 96000.0 }) {
            plugin->releaseResources();
            if (!plugin->setBusesLayout({ { bus }, { bus } })) {
                std::cerr << "VST3 rejected " << bus.getDescription() << '\n';
                return 1;
            }
            plugin->prepareToPlay(rate, 512);
            if (plugin->getTotalNumInputChannels() != channels
                || plugin->getTotalNumOutputChannels() != channels)
                return 1;

            std::vector<double> tail(static_cast<size_t>(channels));
            juce::MidiBuffer midi;
            int position = 0;
            for (int repeat = 0; repeat < 12; ++repeat) {
                for (int count : { 512, 251, 64, 127, 7, 490, 300, 256 }) {
                    juce::AudioBuffer<float> data(channels, count);
                    data.clear();
                    if (position == 0) {
                        data.setSample(0, 0, 0.5f);
                        data.setSample(channels - 1, 0, 0.25f);
                    }
                    plugin->processBlock(data, midi);
                    for (int ch = 0; ch < channels; ++ch) {
                        for (int i = 0; i < count; ++i) {
                            const double v = data.getSample(ch, i);
                            if (!std::isfinite(v)) {
                                std::cerr << "Non-finite output at " << position + i << '\n';
                                return 1;
                            }
                           #if !defined(AMBVERB_SPATIAL_STEREO)
                            if (position + i == 2400) {
                                const double amplitude = ch == 0 ? 0.5 : ch == channels - 1 ? 0.25 : 0.0;
                                if (std::abs(v - amplitude * std::pow(10.0, -4.0 / 20.0)) > 1.0e-5) {
                                    std::cerr << "Unexpected direct signal on channel " << ch << '\n';
                                    return 1;
                                }
                            }
                           #endif
                            if (position + i > 0.1 * rate)
                                tail[static_cast<size_t>(ch)] += v * v;
                        }
                    }
                    position += count;
                }
            }
            const auto audible = std::count_if(tail.begin(), tail.end(), [](double e) { return e > 1.0e-10; });
            std::cout << bus.getDescription() << ", " << rate << " Hz: "
                      << audible << "/" << channels << " channels with tail after 100 ms\n";
            if (audible != channels)
                return 1;
        }
    }
    plugin->releaseResources();
    return 0;
}
