#include "PluginProcessor.h"
#include "SpatialStereo.hpp"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace
{
using Processor = AmbVerbAudioProcessor;
using Audio = juce::AudioBuffer<float>;
using namespace ambverb::spatial;

void require(bool ok, const char* message)
{
    if (!ok)
        throw std::runtime_error(message);
}

void set(Processor& p, const char* id, float value)
{
    auto* param = p.getParameterState().getParameter(id);
    require(param != nullptr, "Missing parameter");
    param->setValueNotifyingHost(param->convertTo0to1(value));
}

float get(Processor& p, const char* id)
{
    return p.getParameterState().getRawParameterValue(id)->load();
}

void harmonics()
{
    const auto left = encode({ -1, 0, 0 }, 0);
    require(std::abs(left[1]-1.f) < 1.e-6f && std::abs(left[3]) < 1.e-6f, "ACN axes");
    const auto point = encode({ -.3f, .8f, .4f }, 0);
    const auto broad = encode({ -.3f, .8f, .4f }, .65f);
    for (size_t n = 0; n <= 7; ++n) {
        float a = 0.f, b = 0.f;
        for (size_t c = n*n; c < (n+1)*(n+1); ++c) {
            a += point[c]*point[c];
            b += broad[c]*broad[c];
        }
        require(std::abs(a-1.f) < 1.e-5f, "Order power / SN3D");
        require(n == 0 ? std::abs(a-b) < 1.e-6f : b < a, "Source spread");
    }
    for (const float focus : { 0.f, .75f, 1.f, 3.5f, 7.f })
        for (const float x : { -1.f, -.25f, .5f, 1.f }) {
            const Vector aim { x, std::sqrt(1.f-x*x), 0 };
            const float direct = directPickup({1,0,0}, aim, 0, focus);
            require(std::abs(direct-pickup(x,focus)) < 1.e-5f, "Direct microphone pattern");
        }
}

Audio impulse(Processor& p, int block = 128, int channel = 0)
{
    p.reset();
    Audio result(2, 16384);
    result.clear();
    result.setSample(channel, 0, 1.f);
    juce::MidiBuffer midi;
    for (int i = 0; i < result.getNumSamples(); i += block) {
        Audio audio(result.getArrayOfWritePointers(), 2, i, std::min(block, result.getNumSamples()-i));
        p.processBlock(audio, midi);
    }
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < result.getNumSamples(); ++i)
            require(std::isfinite(result.getSample(ch, i)), "Invalid audio");
    return result;
}

float difference(const Audio& a, const Audio& b)
{
    float maximum = 0.f;
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < a.getNumSamples(); ++i)
            maximum = std::max(maximum, std::abs(a.getSample(c,i)-b.getSample(c,i)));
    return maximum;
}

void acoustics(Processor& p)
{
    require(p.getProcessingOrder() == 7 && p.getTotalNumInputChannels() == 2
            && p.getTotalNumOutputChannels() == 2, "Stereo buses and internal order");
    require(p.getParameters().size() == 23, "Spatial parameter count");
    require(!p.isBusesLayoutSupported({ {juce::AudioChannelSet::mono()}, {juce::AudioChannelSet::stereo()} }),
            "Unexpected support for mono bus");

    const auto baseline = impulse(p);
    require(difference(baseline, impulse(p, 2059)) < 1.e-5f, "Host chunk dependence");
    set(p, ParameterIDs::reverbVolume, 0);
    const auto dry = impulse(p);
    for (int mic = 0; mic < 2; ++mic) {
        const float dx = -1.25f-(mic == 0 ? -.29f : .29f);
        const float distance = std::sqrt(dx*dx+1.9f*1.9f+.3f*.3f);
        const int time = 2400+static_cast<int>(distance*48000.f/343.f);
        require(dry.getMagnitude(mic, 0, time) < 1.e-7f
                && dry.getMagnitude(mic, time, 2) > .02f
                && dry.getMagnitude(mic, time+2, dry.getNumSamples()-time-2) < 1.e-7f,
                "Incorrect microphone travel time");
        std::cout << "Source L to mic " << mic << " first sample " << time << '\n';
    }
    const auto other = impulse(p, 128, 1);
    require(std::abs(dry.getMagnitude(0,0,4096)-other.getMagnitude(1,0,4096)) < 1.e-4f,
            "Mirrored direct path");

    set(p, ParameterIDs::reverbVolume, 1);
    set(p, ParameterIDs::distance, 1);
    set(p, ParameterIDs::fdnVolume, 0);
    const auto wet = impulse(p);
    require(wet.getMagnitude(0,0,2600) < 1.e-7f && wet.getMagnitude(0,0,16384) > .0001f,
            "Wet-only early path");
    for (const auto& c : controls) {
        const int input = juce::String(c.id).startsWith("SourceR") ? 1 : 0;
        const auto before = input == 0 ? wet : impulse(p,128,1);
        set(p, c.id, c.high);
        const auto after = impulse(p,128,input);
        if (difference(before, after) < 1.e-6f)
            throw std::runtime_error(juce::String(c.id).toStdString()+" does not affect the early field");
        set(p, c.id, c.initial);
    }
    for (size_t i = 8; i < 12; ++i)
        set(p, controls[i+4].id, controls[i].initial);
    const auto mono = impulse(p);
    for (int i = 0; i < mono.getNumSamples(); ++i)
        require(std::abs(mono.getSample(0,i)-mono.getSample(1,i)) < 1.e-6f,
                "Coincident identical microphones should match");
    for (size_t i = 12; i < 16; ++i)
        set(p, controls[i].id, controls[i].initial);
    set(p, ParameterIDs::fdnVolume, .7f);
    set(p, ParameterIDs::distance, .1f);
    const auto restored = impulse(p);
    const auto repeated = impulse(p);
    std::cout << "Restored impulse max error " << difference(baseline, restored)
              << ", reset max error " << difference(restored, repeated) << '\n';
    require(difference(baseline, restored) < 1.e-6f, "Restoring controls changed the impulse");
    require(difference(restored, repeated) < 1.e-5f, "Reset left a history");
}

void snapshot(juce::Component& editor, const juce::File& dir, juce::String name)
{
    const auto image = editor.createComponentSnapshot(editor.getLocalBounds());
    require(image.isValid(), "Editor did not render");
    if (dir == juce::File()) return;
    juce::FileOutputStream stream(dir.getChildFile(name+".png"));
    require(stream.openedOk() && stream.setPosition(0) && stream.truncate().wasOk()
            && juce::PNGImageFormat().writeImageToStream(image, stream), "Snapshot write");
}

void interfaceTest(Processor& p, const juce::File& dir)
{
    std::unique_ptr<juce::AudioProcessorEditor> editor(p.createEditor());
    auto* panel = editor->getChildComponent(0);
    auto* room = panel->findChildWithID("spatialRoom");
    require(room && room->isVisible(), "Room missing");
    snapshot(*editor, dir, "Spatial");
    using Point = juce::Point<float>;
    const auto drag = [&](Point a, Point b) {
        auto event = [&](Point v) {
            return juce::MouseEvent { juce::Desktop::getInstance().getMainMouseSource(), v,
                    juce::ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0, room, room, {}, a, {}, 1, false };
        };
        room->mouseDown(event(a));
        room->mouseDrag(event(b));
        room->mouseUp(event(b));
    };
    drag({210,119}, {170,159});
    require(std::abs(get(p,"SourceLX")+1.75f) < .001f && std::abs(get(p,"SourceLY")-.55f) < .001f,
            "Source drag");
    drag({198,159}, {238,159});
    require(std::abs(get(p,"SourceLRadius")-.85f) < .001f, "Source extent drag");
    drag({333,271}, {373,271});
    require(std::abs(get(p,"MicRX")-.79f) < .001f, "Microphone drag");
    drag({403,228}, {373,215});
    require(std::abs(get(p,"MicRAim")) < 1.1f, "Microphone bearing drag");
    snapshot(*editor, dir, "Microphones");
    auto* response = dynamic_cast<juce::TextButton*>(panel->findChildWithID("responseTab"));
    require(response != nullptr, "Response selector");
    response->onClick();
    require(!room->isVisible(), "Response page");
    snapshot(*editor, dir, "Response");

    juce::MemoryBlock state;
    p.getStateInformation(state);
    Processor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    auto* reset = dynamic_cast<juce::TextButton*>(room->findChildWithID("resetScene"));
    require(reset != nullptr, "Reset scene");
    for (const auto& c : controls)
        require(std::abs(get(p,c.id)-get(restored,c.id)) < .001f, "Scene recall");
    reset->onClick();
    for (const auto& c : controls)
        require(std::abs(get(p,c.id)-c.initial) < .001f, "Scene reset");
}

void automate(Processor& p)
{
    constexpr int block = 128;
    Audio audio(2, block);
    juce::MidiBuffer midi;
    std::vector<double> elapsed;
    for (int n = 0; n < 1800; ++n) {
        const auto phase = static_cast<float>(n)*.021f;
        set(p,"SourceLX", 2.8f*std::sin(phase));
        set(p,"SourceRRadius", .75f+.75f*std::sin(phase));
        set(p,"MicRX", 2.8f*std::cos(phase));
        set(p,"MicLAim", 165.f*std::cos(phase));
        if (n%24 == 0)
            set(p,ParameterIDs::roomSize,1500.f+470.f*std::sin(phase));
        for (int i = 0; i < block; ++i) {
            audio.setSample(0,i,.1f*std::sin(.035f*static_cast<float>(n*block+i)));
            audio.setSample(1,i,.1f*std::cos(.061f*static_cast<float>(n*block+i)));
        }
        using Clock = std::chrono::steady_clock;
        const auto start = Clock::now();
        p.processBlock(audio,midi);
        const auto end = Clock::now();
        if (n >= 100)
            elapsed.push_back(std::chrono::duration<double, std::milli>(end-start).count());
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < block; ++i)
                require(std::isfinite(audio.getSample(c,i)), "Automation produced invalid audio");
    }
    std::sort(elapsed.begin(),elapsed.end());
    std::cout << "48 kHz / 128 samples, moving sources, microphones and room, " << elapsed.size()
              << " blocks, p50 " << elapsed[elapsed.size()/2] << " ms, p99 "
              << elapsed[elapsed.size()*99/100] << " ms, max " << elapsed.back()
              << " ms, above 2.667 ms " << std::count_if(elapsed.begin(),elapsed.end(),
                                    [](double t) { return t > 128./48.; }) << '\n';
}
}

int main(int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI initialise;
    try {
        harmonics();
        Processor p;
        p.prepareToPlay(48000., 128);
        acoustics(p);
        interfaceTest(p, argc == 2 ? juce::File(argv[1]) : juce::File());
        automate(p);
        p.releaseResources();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
    return 0;
}
