#include "PluginProcessor.h"
#include "ResponseView.hpp"
#if !defined(AMBVERB_STEREO_COMPATIBILITY)
 #include "FeedbackDelayNetwork.hpp"
 #include "RotationResponse.hpp"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace
{
using Processor = AmbVerbAudioProcessor;
using Audio = juce::AudioBuffer<float>;
using Layout = juce::AudioChannelSet;

void require(bool ok, const juce::String& message)
{
    if (!ok)
        throw std::runtime_error(message.toStdString());
}

void selectLayout(Processor& processor, int order)
{
    processor.releaseResources();
    const auto layout = order == 0 ? Layout::stereo() : Layout::ambisonic(order);
    require(processor.setBusesLayout({ { layout }, { layout } }), "Layout rejected");
    require(processor.getTotalNumInputChannels() == layout.size()
            && processor.getTotalNumOutputChannels() == layout.size(), "Incorrect I/O");
}

void set(Processor& processor, const char* id, float value)
{
    auto* param = processor.getParameterState().getParameter(id);
    require(param != nullptr, "Missing parameter " + juce::String(id));
    param->setValueNotifyingHost(param->convertTo0to1(value));
}

float get(Processor& processor, const char* id)
{
    return processor.getParameterState().getRawParameterValue(id)->load();
}

void fillSignal(Processor& processor)
{
    juce::MidiBuffer midi;
    Audio audio(processor.getTotalNumInputChannels(), 256);
    for (int block = 0; block < 60; ++block) {
        for (int ch = 0; ch < audio.getNumChannels(); ++ch) {
            const float amplitude = 0.022f + 0.20f * std::abs(std::cos(2.2f * static_cast<float>(ch)));
            for (int i = 0; i < 256; ++i)
                audio.setSample(ch, i, amplitude * std::sin(0.008f * static_cast<float>(
                    (block * 256 + i) * (ch + 1))));
        }
        processor.processBlock(audio, midi);
    }
}

void writePreview(juce::Component& editor, const juce::File& dir,
                  const juce::String& name, int width, int height)
{
    editor.setSize(width, height);
    auto image = editor.createComponentSnapshot(editor.getLocalBounds(), true);
    require(image.isValid() && image.getWidth() == width && image.getHeight() == height,
            "Invalid editor snapshot");
    if (dir != juce::File()) {
        require(dir.createDirectory().wasOk(), "Cannot create preview directory");
        juce::FileOutputStream stream(dir.getChildFile(name + ".png"));
        require(stream.openedOk() && stream.setPosition(0) && stream.truncate().wasOk()
                && juce::PNGImageFormat().writeImageToStream(image, stream), "Cannot write preview");
    }
}

void render(Processor& processor, Audio& buffer, bool varying)
{
    constexpr std::array<int, 9> blocks { 7, 251, 64, 1, 490, 4097, 256, 127, 333 };
    juce::MidiBuffer midi;
    Audio empty(buffer.getNumChannels(), 0);
    processor.processBlock(empty, midi);
    size_t index = 0;
    for (int offset = 0; offset < buffer.getNumSamples();) {
        const int count = std::min(buffer.getNumSamples() - offset,
                                   varying ? blocks[index++ % blocks.size()] : 256);
        Audio view(buffer.getArrayOfWritePointers(), buffer.getNumChannels(), offset, count);
        processor.processBlock(view, midi);
        offset += count;
    }
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            if (!std::isfinite(buffer.getSample(ch, i)))
                throw std::runtime_error("Non-finite sample");
}

void checkDirect(int order)
{
    Processor processor;
    selectLayout(processor, order);
    set(processor, ParameterIDs::reverbVolume, 0.0f);
    set(processor, ParameterIDs::distance, 0.0f);
    processor.prepareToPlay(48000.0, 256);
    Audio audio(processor.getTotalNumInputChannels(), 13001);
    audio.clear();
    for (int ch = 0; ch < audio.getNumChannels(); ++ch)
        audio.setSample(ch, ch * 97, 0.25f);
    render(processor, audio, true);
    for (int ch = 0; ch < audio.getNumChannels(); ++ch) {
        for (int i = 0; i < audio.getNumSamples(); ++i) {
            const float expected = i == 2400 + ch * 97 ? 0.25f : 0.0f;
            if (std::abs(audio.getSample(ch, i) - expected) > 0.00001f)
                throw std::runtime_error("Direct path delay or channel routing mismatch");
        }
    }
}

void checkLayouts()
{
    Processor processor;
    const auto stereo = Layout::stereo();
    const auto third = Layout::ambisonic(3);
    const auto seventh = Layout::ambisonic(7);
    require(!processor.isBusesLayoutSupported({ { third }, { seventh } }), "Mismatched buses accepted");
    require(!processor.isBusesLayoutSupported({ { Layout::discreteChannels(16) },
                                                { Layout::discreteChannels(16) } }),
            "Discrete channels incorrectly treated as ACN");
   #if defined(AMBVERB_STEREO_COMPATIBILITY)
    require(!processor.isBusesLayoutSupported({ { third }, { third } }), "Stereo build accepted HOA");
    require(processor.isBusesLayoutSupported({ { stereo }, { stereo } }), "Stereo layout rejected");
   #else
    require(!processor.isBusesLayoutSupported({ { stereo }, { stereo } }), "Native build accepted stereo");
    require(!processor.isBusesLayoutSupported({ { Layout::mono() }, { Layout::mono() } }),
            "Native build accepted mono");
   #endif
}

#if !defined(AMBVERB_STEREO_COMPATIBILITY)
void checkReflectionWindows()
{
    std::weak_ptr<const ScheduledConvolution::Filters> unused = designEarlyReflections(2, 270);
    require(unused.expired(), "Unused filter spectra retained by cache");
    for (int size = MinRoomsize; size <= MaxRoomsize; ++size) {
        const int q = reflectionSpacing(static_cast<float>(size));
        require(earlyPartitionSize(q) + earlyWorkWindow(q) <= wetOnset(static_cast<float>(size)),
                "Convolution extends past the room pre-delay");
    }
    for (int q = Qmin; q <= Qmax; ++q) {
        const auto bank = designEarlyReflections(1, q);
        require(bank == designEarlyReflections(1, q), "Duplicate live reflection filters");
        const auto& w = bank->rows.front();
        require(w.size() == 1 && w.front().input == 0 && w.front().lag == 0
                && std::abs(w.front().bins.front() - 0.25f) < 1.0e-6f,
                "Lost the central W reflection at spacing " + juce::String(q));
    }
}

void checkEarlyTransition()
{
    Processor processor;
    selectLayout(processor, 7);
    set(processor, ParameterIDs::earlyRefVolume, 1.0f);
    set(processor, ParameterIDs::fdnVolume, 0.0f);
    set(processor, ParameterIDs::distance, 1.0f);
    set(processor, ParameterIDs::fdnT60, 10.0f);
    set(processor, ParameterIDs::fdnT60Ratio, 1.0f);
    processor.prepareToPlay(48000.0, 256);
    Audio audio(64, 251);
    juce::MidiBuffer midi;
    const auto feed = [&] {
        audio.clear();
        juce::FloatVectorOperations::fill(audio.getWritePointer(0), 0.125f, 251);
        processor.processBlock(audio, midi);
    };
    for (int i = 0; i < 32; ++i)
        feed();
    for (int size : { 2000, 1010, 1499, 1500, 1637, 1640, 1000 }) {
        set(processor, ParameterIDs::roomSize, static_cast<float>(size));
        const double start = juce::Time::getMillisecondCounterHiRes();
        do {
            feed();
            // The W route is a single 0.25 impulse. With this fixed input
            // and long decay a missing or doubled reflection is unambiguous.
            for (int i = 0; i < 251; ++i) {
                const auto value = audio.getSample(0, i);
                if (!(value > 0.026f && value < 0.034f))
                    throw std::runtime_error("Early transition gap or overlap at size "
                                             + std::to_string(size) + ": " + std::to_string(value));
            }
            require(juce::Time::getMillisecondCounterHiRes() - start < 10000.0,
                    "Timed out waiting for an early reflection change");
            juce::Thread::sleep(1);
        } while (processor.isRoomChanging());
    }
}

void checkEarly(int order)
{
    Processor processor;
    selectLayout(processor, order);
    set(processor, ParameterIDs::earlyRefVolume, 1.0f);
    set(processor, ParameterIDs::fdnVolume, 0.0f);
    set(processor, ParameterIDs::distance, 1.0f);
    const float roomSize = order % 2 == 0 ? 1499.0f : 1500.0f;
    set(processor, ParameterIDs::roomSize, roomSize);
    set(processor, ParameterIDs::fdnT60Ratio, 1.0f);
    processor.prepareToPlay(48000.0, 256);
    const int channels = channelCountForOrder(order);
    Audio impulse(channels, 18000);
    impulse.clear();
    impulse.setSample(channels - 1, 0, 1.0f);
    Audio regular(impulse);
    render(processor, regular, false);
    processor.reset();
    render(processor, impulse, true);

    int active = 0;
    float error = 0.0f;
    for (int ch = 0; ch < channels; ++ch) {
        const auto magnitude = regular.getMagnitude(ch, 0, regular.getNumSamples());
        if (ch < order * order)
            require(magnitude < 1.0e-6f, "Early reflections leaked between ACN degrees");
        else if (magnitude > 1.0e-6f)
            ++active;
        require(regular.getMagnitude(ch, 0, wetOnset(roomSize)) < 1.0e-6f, "Early reflection before pre-delay");
        for (int i = 0; i < impulse.getNumSamples(); ++i)
            error = std::max(error, std::abs(regular.getSample(ch, i) - impulse.getSample(ch, i)));
    }
    require(active == 2 * order + 1 && regular.getMagnitude(channels - 1, 0, 18000) > 0.001f,
            "The highest ACN input did not produce directional early reflections");
    require(error < 1.0e-5f, "Reset or callback-size invariance failed");
    std::cout << "Order " << order << ": ACN " << channels - 1 << " excited " << active
              << " channels in its degree, block error " << error << '\n';
}

// Blocks shorter than 64 keep the sample-by-sample feedback path. Compare
// it with full and partial blocks through wraparounds and a ringing tail.
void checkFeedbackBlocks()
{
    juce::ScopedNoDenormals noDenormals;
    for (const int channels : { 36, 49, 64 }) {
        const double rate = channels == 36 ? 8000.0 : (channels == 49 ? 96000.0 : 48000.0);
        const float room = channels == 36 ? 1000.0f : (channels == 49 ? 2000.0f : 1637.0f);
        FDN network(channels, rate, room, 3.2f, 0.62f);
        constexpr int length = 24001;
        Audio input(1, length), scalar(channels, length), grouped(channels, length);
        juce::Random random(7931);
        for (int i = 0; i < length; ++i)
            input.setSample(0, i, i < 14500 ? (random.nextFloat() - 0.5f) * 0.2f : 0.0f);
        const auto run = [&](Audio& result, bool small) {
            constexpr std::array<int, 7> pattern { 64, 128, 1, 251, 1024, 97, 63 };
            size_t index = 0;
            for (int offset = 0; offset < length;) {
                const int n = std::min(length - offset, small ? 31 : pattern[index++ % pattern.size()]);
                std::array<float*, MaxAmbisonicsChannels> pointers {};
                for (int ch = 0; ch < channels; ++ch)
                    pointers[static_cast<size_t>(ch)] = result.getWritePointer(ch, offset);
                network.process(input.getReadPointer(0, offset), pointers.data(), n);
                offset += n;
            }
        };
        run(scalar, true);
        network.reset();
        run(grouped, false);
        for (int ch = 0; ch < channels; ++ch) {
            const auto* a = scalar.getReadPointer(ch);
            const auto* b = grouped.getReadPointer(ch);
            for (int i = 0; i < length; ++i) {
                if (!std::isfinite(a[i]) || !std::isfinite(b[i]) || std::abs(a[i] - b[i]) > 1.0e-6f)
                    throw std::runtime_error("FDN feedback depends on callback size");
            }
           #if JUCE_MAC && defined(__aarch64__)
            require(std::memcmp(a, b, length * sizeof(float)) == 0, "FDN feedback was not bit-identical");
           #endif
        }
    }
}

void checkLate(int order)
{
    Processor processor;
    selectLayout(processor, order);
    set(processor, ParameterIDs::earlyRefVolume, 0.0f);
    set(processor, ParameterIDs::fdnVolume, 1.0f);
    set(processor, ParameterIDs::distance, 1.0f);
    set(processor, ParameterIDs::fdnT60Ratio, 0.85f);
    processor.prepareToPlay(48000.0, 512);
    const int channels = channelCountForOrder(order);
    constexpr int start = 6000, length = 24000;
    Audio tail(channels, length);
    tail.clear();
    tail.setSample(0, 0, 1.0f);
    render(processor, tail, true);
    std::vector<double> energy(static_cast<size_t>(channels));
    double maxCorrelation = 0.0;
    for (int ch = 0; ch < channels; ++ch) {
        require(tail.getMagnitude(ch, 0, 2500) < 1.0e-5f, "FDN onset cancellation failed");
        const auto* a = tail.getReadPointer(ch);
        auto& e = energy[static_cast<size_t>(ch)];
        for (int i = start; i < length; ++i)
            e += static_cast<double>(a[i]) * a[i];
        require(e > 1.0e-8, "Missing late tail");
        for (int other = 0; other < ch; ++other) {
            const auto* b = tail.getReadPointer(other);
            double dot = 0.0;
            for (int i = start; i < length; ++i)
                dot += static_cast<double>(a[i]) * b[i];
            maxCorrelation = std::max(maxCorrelation,
                std::abs(dot) / std::sqrt(e * energy[static_cast<size_t>(other)]));
        }
    }
    std::cout << "Order " << order << ": largest absolute zero-lag tail correlation "
              << maxCorrelation << '\n';
    require(maxCorrelation < 0.5, "Repeated or nearly identical FDN outputs");
}
#endif

// Continuously changing the target used to discard every finished
// design. Observe the actual dry delay while edits are still arriving.
void checkMovingRoom(int order)
{
    Processor processor;
    selectLayout(processor, order);
    constexpr int blockSize = 128;
    set(processor, ParameterIDs::reverbVolume, 0.0f);
    set(processor, ParameterIDs::distance, 0.0f);
    set(processor, ParameterIDs::roomSize, 1000.0f);
    processor.prepareToPlay(48000.0, blockSize);

    juce::MidiBuffer midi;
    Audio block(processor.getTotalNumInputChannels(), blockSize);
    const auto run = [&] {
        block.clear();
        block.setSample(0, 0, 0.25f);
        processor.processBlock(block, midi);
    };
    for (int i = 0; i < 50; ++i)
        run();
    constexpr int original = 2400 % blockSize;
    require(block.getSample(0, original) > 0.24f, "Missing initial delay");
    auto start = juce::Time::getMillisecondCounterHiRes();
    for (int i = 0; ; ++i) {
        // Keep all possible offsets distinct from the original position.
        set(processor, ParameterIDs::roomSize, 1500.0f + static_cast<float>(i % 12));
        run();
        if (block.getSample(0, original) < 0.1f && block.getMagnitude(0, 0, blockSize) > 0.1f)
            break;
        require(juce::Time::getMillisecondCounterHiRes() - start < 10000.0,
                "No room reached the output during continuous automation");
        juce::Thread::sleep(1);
    }
    set(processor, ParameterIDs::roomSize, 1800.0f);
    start = juce::Time::getMillisecondCounterHiRes();
    do {
        juce::Thread::sleep(1);
        run();
        require(juce::Time::getMillisecondCounterHiRes() - start < 10000.0,
                "Room sweep did not settle");
    } while (processor.isRoomChanging());
    require(block.getSample(0, 4400 % blockSize) > 0.24f, "Wrong final delay after sweep");
}

void checkTransition(int order)
{
    Processor processor;
    selectLayout(processor, order);
    set(processor, ParameterIDs::reverbVolume, 0.0f);
    set(processor, ParameterIDs::distance, 0.0f);
    processor.prepareToPlay(48000.0, 256);

    juce::MidiBuffer midi;
    const int channels = processor.getTotalNumInputChannels();
    Audio block(channels, 256);
    const auto run = [&](bool primed) {
        for (int ch = 0; ch < channels; ++ch)
            juce::FloatVectorOperations::fill(block.getWritePointer(ch), 0.125f, 256);
        processor.processBlock(block, midi);
        if (primed) {
            for (int ch = 0; ch < channels; ++ch)
                for (int i = 0; i < 256; ++i)
                    if (std::abs(block.getSample(ch, i) - 0.125f) > 1.0e-5f)
                        throw std::runtime_error("Dropout or gain error during a live room change");
        }
    };
    const auto settle = [&] {
        run(true);
        require(processor.isRoomChanging(), "Room edit was ignored");
        const auto start = juce::Time::getMillisecondCounterHiRes();
        while (processor.isRoomChanging()) {
            require(juce::Time::getMillisecondCounterHiRes() - start < 10000.0,
                    "Timed out waiting for the latest room");
            juce::Thread::sleep(1);
            run(true);
        }
    };
    for (int blockIndex = 0; blockIndex < 24; ++blockIndex)
        run(false);
    for (int size : { 1750, 1030, 1810, 1637, 1640, 1050 }) {
        set(processor, ParameterIDs::roomSize, static_cast<float>(size));
        run(true);
    }
    set(processor, ParameterIDs::roomSize, 2000.0f);
    set(processor, ParameterIDs::fdnT60, 2.6f);
    set(processor, ParameterIDs::fdnT60Ratio, 0.72f);
    settle();
    set(processor, ParameterIDs::fdnT60, 0.75f);
    settle();

    processor.reset();
    Audio impulse(channels, 5600);
    impulse.clear();
    impulse.setSample(0, 0, 0.25f);
    render(processor, impulse, true);
    for (int i = 0; i < impulse.getNumSamples(); ++i)
        if (std::abs(impulse.getSample(0, i) - (i == 4900 ? 0.25f : 0.0f)) > 1.0e-5f)
            throw std::runtime_error("Last room change did not take effect");
}

void checkDecayEdit(int order)
{
    Processor processor;
    selectLayout(processor, order);
    set(processor, ParameterIDs::earlyRefVolume, 0.0f);
    set(processor, ParameterIDs::fdnVolume, 1.0f);
    set(processor, ParameterIDs::distance, 1.0f);
    set(processor, ParameterIDs::fdnT60, 5.0f);
    set(processor, ParameterIDs::fdnT60Ratio, 0.8f);
    processor.prepareToPlay(48000.0, 256);
    const int channels = processor.getTotalNumInputChannels();
    Audio impulse(channels, 20000);
    impulse.clear();
    impulse.setSample(0, 0, 0.25f);
    render(processor, impulse, false);
    require(impulse.getMagnitude(16000, 4000) > 1.0e-5f, "No tail before decay edit");

    set(processor, ParameterIDs::fdnT60, 4.0f);
    set(processor, ParameterIDs::fdnT60Ratio, 0.7f);
    const auto start = juce::Time::getMillisecondCounterHiRes();
    juce::MidiBuffer midi;
    Audio block(channels, 256);
    do {
        block.clear();
        processor.processBlock(block, midi);
        require(juce::Time::getMillisecondCounterHiRes() - start < 10000.0,
                "Timed out waiting for a decay edit");
        juce::Thread::sleep(1);
    } while (processor.isRoomChanging());

    Audio tail(channels, 6000);
    tail.clear();
    render(processor, tail, true);
    require(tail.getMagnitude(0, 6000) > 1.0e-5f, "Decay edit erased a ringing tail");

    // A one-pole filter rounded to unity would freeze the last nonzero
    // value inherited from the long, bright room indefinitely.
    set(processor, ParameterIDs::fdnT60, 0.05f);
    set(processor, ParameterIDs::fdnT60Ratio, 0.01f);
    const auto edit = juce::Time::getMillisecondCounterHiRes();
    do {
        block.clear();
        processor.processBlock(block, midi);
        require(juce::Time::getMillisecondCounterHiRes() - edit < 10000.0,
                "Timed out waiting for the shortest decay");
        juce::Thread::sleep(1);
    } while (processor.isRoomChanging());
    tail.clear();
    render(processor, tail, true);
    require(tail.getMagnitude(5000, 1000) < 1.0e-6f, "Shortest decay left a DC offset");
}

void checkExtremes(int order)
{
    Processor processor;
    selectLayout(processor, order);
    const int channels = processor.getTotalNumInputChannels();
    for (const double rate : { 8000.0, 96000.0 }) {
        for (const float decay : { 0.05f, 10.0f }) {
            processor.releaseResources();
            set(processor, ParameterIDs::roomSize, 2000.0f);
            set(processor, ParameterIDs::fdnT60, decay);
            set(processor, ParameterIDs::fdnT60Ratio, decay < 1.0f ? 0.01f : 1.0f);
            processor.prepareToPlay(rate, 1);
            Audio audio(channels, 35840);
            audio.clear();
            audio.setSample(0, 0, 0.5f);
            audio.setSample(channels - 1, 200, -0.5f);
            render(processor, audio, true);
            require(audio.getMagnitude(0, 0, 35840) > 0.1f, "Missing output at sample-rate limit");
            processor.reset();
            audio.clear();
            render(processor, audio, true);
            require(audio.getMagnitude(0, 35840) < 1.0e-7f, "Reset left stale reverb");
        }
    }
}

template <typename T>
T& control(juce::Component& editor, const char* id)
{
    for (auto* child : editor.getChildren())
        if (auto* found = dynamic_cast<T*>(child->findChildWithID(id)))
            return *found;
    throw std::runtime_error(std::string("Missing editor control: ") + id);
}

void checkInteraction(Processor& processor, juce::Component& editor)
{
    auto& distance = control<juce::Slider>(editor, ParameterIDs::distance);
    auto& early = control<juce::Slider>(editor, ParameterIDs::earlyRefVolume);
    auto& decay = control<juce::Slider>(editor, ParameterIDs::fdnT60);
    auto& room = control<juce::ComboBox>(editor, "roomPreset");
    auto& wet = control<juce::TextButton>(editor, "wetOnly");
    require(room.getSelectedId() == 1, "The default room was not recognised");
    require(!early.hitTest(5, 5) && early.hitTest(20, 45) && early.hitTest(224, 10),
            "Fader label, track or number box has the wrong hit area");
    auto& previous = control<juce::TextButton>(editor, "previousRoom");
    auto& next = control<juce::TextButton>(editor, "nextRoom");
    previous.onClick();
    require(room.getSelectedId() == 6, "Previous did not wrap to the last room");
    for (int i = 1; i <= 6; ++i) {
        next.onClick();
        require(room.getSelectedId() == i, "Room navigation is out of sync");
    }
    next.onClick();
    require(room.getSelectedId() == 1, "Next did not wrap to the first room");

    distance.setValue(distance.getValueFromText("38,5 %"), juce::sendNotificationSync);
    early.setValue(early.getValueFromText("-20 dB"), juce::sendNotificationSync);
    require(std::abs(get(processor, ParameterIDs::distance) - 0.385f) < 1.0e-5f
            && std::abs(get(processor, ParameterIDs::earlyRefVolume) - 0.5f) < 1.0e-5f,
            "Incorrect percentage or dB conversion");
    require(early.getValueFromText("-inf dB") <= 0.0 && early.getValueFromText("mute") <= 0.0
            && std::abs(early.getValueFromText("oops") - 0.5) < 1.0e-5
            && std::abs(early.getValueFromText("-2.5.3 dB") - 0.5) < 1.0e-5
            && std::abs(early.getValueFromText("-1 ms") - 0.5) < 1.0e-5,
            "Unexpected mute or invalid input handling");

    wet.onClick();
    require(wet.getToggleState() && get(processor, ParameterIDs::distance) >= 1.0f,
            "Wet only did not mute the dry path");
    wet.onClick();
    require(!wet.getToggleState() && std::abs(distance.getValue() - 0.385) < 1.0e-5,
            "Wet only did not restore the previous distance");
    room.setSelectedId(4, juce::sendNotificationSync);
    require(std::abs(decay.getValue() - 2.6) < 1.0e-4
            && std::abs(distance.getValue() - 0.385) < 1.0e-5
            && std::abs(early.getValue() - 0.5) < 1.0e-5,
            "Room preset changed the mix or failed to update decay");
    decay.setValue(decay.getValueFromText("750 ms"), juce::sendNotificationSync);
    require(room.getSelectedId() == 0 && std::abs(decay.getValue() - 0.75) < 1.0e-4,
            "Custom room or millisecond conversion failed");
    set(processor, ParameterIDs::fdnT60Ratio, 0.63f);
    set(processor, ParameterIDs::fdnVolume, 0.37f);
    set(processor, ParameterIDs::reverbVolume, 0.83f);
    juce::MemoryBlock state;
    processor.getStateInformation(state);
    Processor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    require(restored.getParameters().size() == 7, "Unexpected automation parameter count");
    for (const auto* id : { ParameterIDs::roomSize, ParameterIDs::fdnT60, ParameterIDs::fdnT60Ratio,
                            ParameterIDs::distance, ParameterIDs::earlyRefVolume,
                            ParameterIDs::fdnVolume, ParameterIDs::reverbVolume })
        require(std::abs(get(restored, id) - get(processor, id)) < 0.0001f,
                "State mismatch for " + juce::String(id));

    juce::XmlElement legacy("ParamAmbverb");
    legacy.setAttribute(ParameterIDs::fdnT60, 3.75);
    legacy.setAttribute(ParameterIDs::roomSize, 1370);
    juce::AudioProcessor::copyXmlToBinary(legacy, state);
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    require(std::abs(get(restored, ParameterIDs::fdnT60) - 3.75f) < 0.001f
            && std::abs(get(restored, ParameterIDs::roomSize) - 1370.0f) < 0.5f
            && std::abs(get(restored, ParameterIDs::distance) - 0.385f) < 1.0e-5f,
            "Legacy state restoration failed");
}

void checkTimeAxis()
{
    using namespace ambverb::ui;
    require(std::abs(ResponsePlot::xAt(0.05) - 436.0f) < 0.0001f
            && std::abs(ResponsePlot::xAt(0.2) - 604.0f) < 0.0001f, "Early time scale changed");
    for (int i = 0; i <= 12000; ++i) {
        const double seconds = 0.001 * i;
        require(std::abs(TimeAxis::seconds(TimeAxis::position(seconds)) - seconds) < 1.0e-9,
                "Non-invertible time axis");
    }

    RoomResponse response;
    const auto mix = Processor::mixGains(0.1f, 0.7f, 0.7f, 1.0f);
    const auto db = [](float g) { return juce::Decibels::gainToDecibels(g); };
    require(std::abs(db(mix[0]) + 4.0f) < 0.001f && std::abs(db(mix[1]) + 12.0f) < 0.001f,
            "Wrong effective mix readings");
    for (int order : { 1, 4, 7 }) {
        for (double rate : { 8000.0, 44100.0, 48000.0, 96000.0 }) {
            for (float size : { 1000.0f, 1010.0f, 1580.0f, 2000.0f }) {
                for (float duration : { 0.05f, 2.0f, 10.0f }) {
                    for (float ratio : { 0.01f, 0.25f, 1.0f }) {
                        response.set({ { size, duration, ratio }, rate, order }, mix);
                        require(std::abs((response.wet() - response.direct()) * rate - 100.0) < 1.0e-7
                                && response.full() + response.low() < TimeAxis::end, "Invalid timing");
                        require(response.fade(response.wet()) <= 0.0 && response.fade(response.full()) >= 1.0,
                                "Incorrect tail window");
                        require(response.earlyPeak > 0.0f, "Missing first-degree early probe");
                        require(std::abs(response.traceTime(1.0) - response.direct()) < 1.0e-8
                                && response.traceTime(2.0) > response.wet()
                                && response.traceTime(7.5) < 0.0, "Invalid silent trace timing");
                        for (float t60 : response.times) {
                            const auto level = response.tailDb(response.full() + t60, t60);
                            require(std::isfinite(level) && std::abs(level - db(mix[2]) + 60.0f) < 0.001f,
                                    "T60 must be relative to the effective return gain");
                        }
                        PathPeaks impulse {};
                        const ResponsePlot plot { response, impulse, -1, false, false };
                        require(plot.hit(plot.handle(1)) == 1 && plot.hit(plot.handle(2)) == 2,
                                "Overlapping T60 handles");
                    }
                }
            }
        }
    }
}

// Compare the independent W/Y probe against the complete plug-in signal
// path, including the FFT scheduler, damping, mix and stereo fold-down.
void checkProbe(int order)
{
    using namespace ambverb::ui;
    constexpr int samples = 24000;
    const ProbeRoom settings { { 1580.0f, 2.6f, 0.72f }, 48000.0, order == 0 ? ReferenceOrder : order };
    RoomResponse response;
    response.set(settings, Processor::mixGains(1.0f, 0.8f, 0.7f, 0.88f));
    PathPeaks tail {};
    require(TailProbe::measure(settings, tail, [] { return false; }), "Impulse measurement failed");
    for (int path : { 1, 2 }) {
        Processor p;
        selectLayout(p, order);
        set(p, ParameterIDs::roomSize, settings.room.size);
        set(p, ParameterIDs::fdnT60, settings.room.decay);
        set(p, ParameterIDs::fdnT60Ratio, settings.room.ratio);
        set(p, ParameterIDs::distance, 1.0f);
        set(p, ParameterIDs::earlyRefVolume, path == 1 ? 0.8f : 0.0f);
        set(p, ParameterIDs::fdnVolume, path == 2 ? 0.7f : 0.0f);
        set(p, ParameterIDs::reverbVolume, 0.88f);
        p.prepareToPlay(settings.rate, 256);
        Audio audio(p.getTotalNumInputChannels(), samples);
        audio.clear();
        audio.setSample(0, 0, order == 0 ? 1.0f : probeAmplitude);
        if (order != 0)
            audio.setSample(1, 0, probeAmplitude);
        Audio metered(audio);
        render(p, audio, true);
        p.reset();
        p.enablePathMeter(true);
        render(p, metered, true);
        p.enablePathMeter(false);
        const auto activity = p.takePathPeaks();
        for (int i = 0; i < 3; ++i)
            require((activity[static_cast<size_t>(i)] > 1.0e-6f) == (i == path),
                    "Live field lit the wrong path");
        for (int ch = 0; ch < audio.getNumChannels(); ++ch)
            require(std::equal(audio.getReadPointer(ch), audio.getReadPointer(ch) + samples,
                               metered.getReadPointer(ch)), "Field monitoring changed the audio");
        int start = 0;
        float maxError = 0.0f;
        const auto& peaks = path == 1 ? response.early : tail;
        for (size_t i = 0; i < peaks.size(); ++i) {
            const auto time = TimeAxis::seconds(static_cast<double>(i + 1) / TimeAxis::bins);
            const int end = static_cast<int>(std::ceil(settings.rate * time - 1.0e-8));
            if (end > samples)
                break;
            const auto expected = response.gains[static_cast<size_t>(path)] * peaks[i];
            maxError = std::max(maxError, std::abs(audio.getMagnitude(start, end - start) - expected));
            start = end;
        }
        require(maxError < 2.0e-6f, "Impulse plot does not match path " + juce::String(path)
                                  + ", max error " + juce::String(maxError, 8));
    }
}

juce::MouseEvent pointerEvent(juce::Component& target, juce::Point<float> p)
{
    return { juce::Desktop::getInstance().getMainMouseSource(), p, {}, 0, 0, 0, 0, 0,
             &target, &target, {}, p, {}, 1, false };
}

void checkResponseView(Processor& processor, juce::Component& editor, const juce::File& dir,
                       const juce::String& mode)
{
    using namespace ambverb::ui;
    auto& view = control<ResponseView>(editor, "roomResponse");
    const auto button = [&](const char* id) -> juce::TextButton& {
        auto* b = dynamic_cast<juce::TextButton*>(view.findChildWithID(id));
        require(b != nullptr, "Missing response control");
        return *b;
    };
    const auto snapshot = [&](const juce::String& name) {
        if (dir != juce::File())
            writePreview(editor, dir, mode + "-" + name, 1000, 640);
    };
    auto& room = control<juce::ComboBox>(editor, "roomPreset");
    const auto initial = view.createComponentSnapshot(view.getLocalBounds());
    const auto changed = [&](const juce::Rectangle<int>& region) {
        const auto current = view.createComponentSnapshot(view.getLocalBounds());
        int pixels = 0;
        for (int y = region.getY(); y < region.getBottom(); y += 2)
            for (int x = region.getX(); x < region.getRight(); x += 2)
                if (current.getPixelAt(x, y) != initial.getPixelAt(x, y))
                    ++pixels;
        return pixels;
    };
    for (const auto* id : { ParameterIDs::roomSize, ParameterIDs::fdnT60, ParameterIDs::fdnT60Ratio,
                            ParameterIDs::distance, ParameterIDs::earlyRefVolume,
                            ParameterIDs::fdnVolume, ParameterIDs::reverbVolume }) {
        const float initialValue = get(processor, id);
        set(processor, id, initialValue >= 1000.0f ? 1750.0f : initialValue > 1.0f ? 5.75f : 0.91f - 0.55f * initialValue);
        require(changed({ 5, 48, 320, 212 }) > 8, "Room does not react to " + juce::String(id));
        require(changed({ 379, 56, 561, 182 }) > 10, "Plot does not react to " + juce::String(id));
        require(changed({ 365, 243, 595, 22 }) == 0, "Axis labels moved with " + juce::String(id));
        set(processor, id, initialValue);
    }
    const auto small = RoomField(MinRoomsize).handle(), large = RoomField(MaxRoomsize).handle();
    view.mouseDown(pointerEvent(view, small));
    view.mouseDrag(pointerEvent(view, large));
    view.mouseUp(pointerEvent(view, large));
    require(std::abs(get(processor, ParameterIDs::roomSize) - MaxRoomsize) < 0.5f
            && std::abs(get(processor, ParameterIDs::fdnT60) - 2.0f) < 0.001f,
            "Dragging the room wall must only resize the room");
    snapshot("wall");
    view.mouseExit(pointerEvent(view, large));
    room.setSelectedId(1, juce::sendNotificationSync);

    const auto drag = [&](int handle, double time) {
        RoomResponse response;
        response.set({ { get(processor, ParameterIDs::roomSize), get(processor, ParameterIDs::fdnT60),
                         get(processor, ParameterIDs::fdnT60Ratio) }, 48000.0, processor.getProcessingOrder() },
                     Processor::mixGains(0.1f, 0.7f, 0.7f, 1.0f));
        PathPeaks impulse {};
        const ResponsePlot plot { response, impulse, -1, false, false };
        const auto p = plot.handle(handle);
        const auto at = p.withX(ResponsePlot::xAt(response.full() + time));
        view.mouseDown(pointerEvent(view, p));
        view.mouseDrag(pointerEvent(view, at));
        view.mouseUp(pointerEvent(view, at));
        view.mouseExit(pointerEvent(view, at));
    };
    drag(1, 4.0);
    require(std::abs(get(processor, ParameterIDs::fdnT60) - 4.0f) < 0.001f, "Decay gesture missed");
    snapshot("decay");
    drag(2, 4.0);
    require(std::abs(get(processor, ParameterIDs::fdnT60Ratio) - 1.0f) < 0.001f, "HF gesture missed");
    snapshot("equal");
    drag(2, 0.5);
    require(std::abs(get(processor, ParameterIDs::fdnT60Ratio) - 0.125f) < 0.001f, "Coincident HF handle lost");
    button("traceRoom").onClick();
    require(button("traceRoom").getToggleState(), "Trace failed to start");
    view.tick(0.0f, -1);
    button("traceRoom").onClick();
    require(!button("traceRoom").getToggleState() && get(processor, ParameterIDs::fdnT60) > 3.99f,
            "Silent trace changed the room or did not stop");
    room.setSelectedId(4, juce::sendNotificationSync);
    snapshot("hall");
    view.tick(0.35f, -1, { 0.44f, 0.079f, 0.045f });
    snapshot("active");
    const auto cursor = pointerEvent(view, { ResponsePlot::xAt(0.098), 135.0f });
    view.mouseDown(cursor);
    snapshot("trace");
    view.mouseUp(cursor);
    view.mouseExit(cursor);
    button("impulseView").onClick();
    const auto start = juce::Time::getMillisecondCounterHiRes();
    while (!view.isImpulseReady() && juce::Time::getMillisecondCounterHiRes() - start < 15000.0) {
        view.tick(0.0f, -1);
        juce::Thread::sleep(5);
    }
    require(view.isImpulseReady(), "No response from the non-realtime impulse worker");
    snapshot("impulse");
    set(processor, ParameterIDs::reverbVolume, 0.0f);
    require(view.isImpulseReady(), "Mix change discarded the impulse");
    snapshot("dry");
    button("decayView").onClick();
    set(processor, ParameterIDs::distance, 1.0f);
    snapshot("silent");
    set(processor, ParameterIDs::reverbVolume, 1.0f);
    set(processor, ParameterIDs::distance, 0.1f);
    room.setSelectedId(6, juce::sendNotificationSync);
    snapshot("dark");
    set(processor, ParameterIDs::fdnT60, 10.0f);
    set(processor, ParameterIDs::fdnT60Ratio, 1.0f);
    snapshot("max");
    set(processor, ParameterIDs::fdnT60, 0.05f);
    set(processor, ParameterIDs::fdnT60Ratio, 0.01f);
    snapshot("min");
    room.setSelectedId(1, juce::sendNotificationSync);
}

void checkEditor(int order, const juce::File& snapshots)
{
    Processor processor;
    selectLayout(processor, order);
    processor.prepareToPlay(48000.0, 256);
    fillSignal(processor);
    std::unique_ptr<juce::AudioProcessorEditor> editor(processor.createEditor());
    require(editor != nullptr, "Missing editor");
    const auto mode = order == 0 ? juce::String("Stereo") : ("Order-" + juce::String(order));
    writePreview(*editor, snapshots, mode, 1000, 640);
    auto* panel = control<juce::Slider>(*editor, ParameterIDs::distance).getParentComponent();
    const juce::Point<float> lastMeter { 794.0f, 610.0f };
    const juce::MouseEvent hover { juce::Desktop::getInstance().getMainMouseSource(), lastMeter, {},
                                   0, 0, 0, 0, 0, panel, panel, {}, lastMeter, {}, 0, false };
    panel->mouseMove(hover);
    writePreview(*editor, snapshots, mode + "-meter", 1000, 640);
    panel->mouseExit(hover);
    writePreview(*editor, snapshots, mode + "-small", 800, 512);
    writePreview(*editor, snapshots, mode + "-large", 1600, 1024);
    editor->setSize(1000, 640);
    checkResponseView(processor, *editor, snapshots, mode);
    checkInteraction(processor, *editor);
    writePreview(*editor, snapshots, mode + "-custom", 1000, 640);
}
}

int main(int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI initialise;
    try {
        juce::File snapshots;
        if (argc == 3 && juce::String(argv[1]) == "--snapshots")
            snapshots = juce::File::getCurrentWorkingDirectory().getChildFile(argv[2]);
        else if (argc != 1)
            return 2;

        checkLayouts();
        checkTimeAxis();
       #if defined(AMBVERB_STEREO_COMPATIBILITY)
        checkProbe(0);
        checkDirect(0);
        checkTransition(0);
        checkMovingRoom(0);
        checkExtremes(0);
        checkDecayEdit(0);
        checkEditor(0, snapshots);
       #else
        rotation_test::check();
        checkReflectionWindows();
        checkFeedbackBlocks();
        checkEarlyTransition();
        checkProbe(7);
        checkEditor(3, snapshots);
        checkEditor(7, snapshots);
        checkTransition(7);
        checkMovingRoom(7);
        checkExtremes(7);
        checkDecayEdit(7);
        for (int order = MinAmbisonicsOrder; order <= MaxAmbisonicsOrder; ++order) {
            checkDirect(order);
            checkEarly(order);
            checkLate(order);
        }
       #endif
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
