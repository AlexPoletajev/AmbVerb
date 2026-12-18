// VST3 automation driven by a silent, output-only AUHAL callback.
// Feed the plugin internally. Never route the test signal to a device.
#include <juce_audio_processors_headless/juce_audio_processors_headless.h>
#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <cstring>
#include <memory>
#include <numeric>
#include <string_view>
#include <thread>
#include <vector>

namespace {
constexpr int rate = 48000, block = 128, channels = 64, warmup = 375;
constexpr double budget = block * 1.0e6 / rate;
using Clock = std::chrono::steady_clock;

template<class T>
bool readDevice(AudioObjectID device, AudioObjectPropertySelector key, T& result) {
    AudioObjectPropertyAddress addr{key, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    UInt32 size = sizeof(result);
    return AudioObjectGetPropertyData(device, &addr, 0, nullptr, &size, &result) == noErr && size == sizeof(result);
}

AudioDeviceID virtualOutput() {
    AudioObjectPropertyAddress key{kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &key, 0, nullptr, &size) || !size)
        return kAudioObjectUnknown;
    std::vector<AudioDeviceID> devices(size / sizeof(AudioDeviceID));
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &key, 0, nullptr, &size, devices.data()))
        return kAudioObjectUnknown;
    AudioDeviceID mainOut, systemOut, mainIn;
    if (!readDevice(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultInputDevice, mainIn)
        || !readDevice(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice, mainOut)
        || !readDevice(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultSystemOutputDevice, systemOut))
        return kAudioObjectUnknown;
    for (auto id : devices) {
        if (id == mainOut || id == systemOut || id == mainIn)
            continue;
        CFStringRef cf = nullptr;
        if (!readDevice(id, kAudioObjectPropertyName, cf) || !cf)
            continue;
        const bool ok = CFEqual(cf, CFSTR("BlackHole 2ch"));
        CFRelease(cf);
        UInt32 running, frames, transport;
        Float64 sampleRate;
        if (ok && readDevice(id, kAudioDevicePropertyTransportType, transport)
               && transport == kAudioDeviceTransportTypeVirtual
               && readDevice(id, kAudioDevicePropertyDeviceIsRunningSomewhere, running) && !running
               && readDevice(id, kAudioDevicePropertyNominalSampleRate, sampleRate) && sampleRate == rate
               && readDevice(id, kAudioDevicePropertyBufferFrameSize, frames) && (frames == 512 || frames == block))
            return id;
    }
    return kAudioObjectUnknown;
}

// Only the idle virtual output is eligible. Keep the buffer request in
// the same client as AUHAL. Core Audio can reset it as the client exits.
struct BufferRequest {
    AudioDeviceID id;
    UInt32 previous = 0;
    bool changed = false;

    bool apply(UInt32 frames) const {
        AudioObjectPropertyAddress addr{kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal,
                                        kAudioObjectPropertyElementMain};
        if (AudioObjectSetPropertyData(id, &addr, 0, nullptr, sizeof(frames), &frames))
            return false;
        for (int i = 0; i < 80; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
            UInt32 actual = 0;
            if (readDevice(id, kAudioDevicePropertyBufferFrameSize, actual) && actual == frames)
                return true;
        }
        return false;
    }

    bool prepare() {
        if (!readDevice(id, kAudioDevicePropertyBufferFrameSize, previous))
            return false;
        if (previous == block)
            return true;
        if (previous != 512 || virtualOutput() != id)
            return false;
        changed = true;
        return apply(block);
    }

    bool restore() {
        if (!changed)
            return true;
        for (int i = 0; i < 80; ++i) {
            UInt32 actual = 0;
            if (readDevice(id, kAudioDevicePropertyBufferFrameSize, actual)
                && (actual == previous || (actual == block && virtualOutput() == id && apply(previous)))) {
                changed = false;
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        return false;
    }

    ~BufferRequest() {
        if (!restore())
            std::fprintf(stderr, "Check BlackHole 2ch buffer size after device activity.\n");
    }
};

struct Driver {
    std::unique_ptr<juce::AudioPluginInstance> plugin;
    std::array<juce::AudioProcessorParameter*, 7> params {};
    juce::AudioBuffer<float> data {channels, block}, signal {channels, block};
    juce::MidiBuffer midi;
    std::vector<double> elapsed, full, cpu, clockStep;
    std::atomic<int> state {0};
    int frame = 0, last = 0, jumps = 0, noStamp = 0, nonSilent = 0;
    double previous = 0.0, difference = 0.0;
    bool sweep;

    Driver(int seconds, bool all)
        : elapsed(static_cast<size_t>(seconds * rate / block)), full(elapsed.size()),
          cpu(elapsed.size()), clockStep(elapsed.size()), sweep(all) {
        populateInput();
    }

    void populateInput() {
        for (int ch = 0; ch < channels; ++ch)
            for (int i = 0; i < block; ++i)
                signal.setSample(ch, i, 0.005 * std::sin((1 + ch) * (i + 1) * 0.0007));
        data.clear();
    }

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
        const char* names[] = {"Room Size", "T60 (0 Hz)", "T60 Ratio", "Distance",
                               "Early Reflections Volume", "Late Reverb Volume", "ER/LR Volume"};
        constexpr float initial[] = {.637f, .3f, .6f, .1f, .7f, .7f, 1.f};
        for (size_t i = 0; i < params.size(); ++i) {
            for (auto* p : plugin->getParameters())
                if (p->getName(64) == names[i])
                    params[i] = p;
            if (!params[i])
                return false;
            params[i]->setValueNotifyingHost(initial[i]);
        }
        plugin->prepareToPlay(rate, block);
        return true;
    }

    static OSStatus callback(void* ptr, AudioUnitRenderActionFlags* flags, const AudioTimeStamp* stamp,
                             UInt32, UInt32 frames, AudioBufferList* buffers) noexcept {
        const auto entry = Clock::now();
        auto& self = *static_cast<Driver*>(ptr);
        for (UInt32 i = 0; i < buffers->mNumberBuffers; ++i) {
            auto& out = buffers->mBuffers[i];
            if (out.mData)
                std::memset(out.mData, 0, out.mDataByteSize);
        }
        *flags |= kAudioUnitRenderAction_OutputIsSilence;
        if (!self.state.load(std::memory_order_relaxed)) {
            if (frames != block)
                self.state.store(-1);
            else
                self.process(*stamp, entry);
        }
        return noErr;
    }

    void automate(int t) noexcept {
        const int step = t * block * 4 / rate;
        const float x = .5f + .45f * std::sin(t * .017f);
        if (sweep || last != step) {
            params[0]->setValueNotifyingHost(sweep ? x : (step % 2 ? .46f : .76f));
            params[1]->setValueNotifyingHost(sweep ? .2f + .5f * x : (step % 2 ? .55f : .22f));
            params[2]->setValueNotifyingHost(sweep ? .9f - .6f * x : (step % 2 ? .28f : .81f));
            last = step;
        }
        params[3]->setValueNotifyingHost(x);
        params[4]->setValueNotifyingHost(1.f - x);
        params[5]->setValueNotifyingHost(x);
        params[6]->setValueNotifyingHost(.5f + .5f * x);
    }

    void process(const AudioTimeStamp& stamp, Clock::time_point entry) noexcept {
        const int t = frame++;
        const bool measure = t >= warmup;
        if (measure) {
            if (!(stamp.mFlags & kAudioTimeStampSampleTimeValid))
                ++noStamp;
            else if (stamp.mSampleTime != previous + block) {
                ++jumps;
                const double delta = stamp.mSampleTime - previous - block;
                difference += delta;
                clockStep[static_cast<size_t>(t - warmup)] = delta;
            }
        }
        previous = stamp.mSampleTime;
        for (int ch = 0; ch < channels; ++ch)
            data.copyFrom(ch, 0, signal, ch, 0, block);
        if (plugin)
            automate(t);
        const auto startCpu = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID);
        const auto begin = Clock::now();
        if (plugin)
            plugin->processBlock(data, midi);
        const auto end = Clock::now();
        const auto cpuNs = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID) - startCpu;
        bool active = false;
        for (int ch = 0; ch < channels; ++ch) {
            const auto* samples = data.getReadPointer(ch);
            for (int i = 0; i < block; ++i) {
                if (!std::isfinite(samples[i])) {
                    state.store(-2);
                    return;
                }
                active |= samples[i] != 0.0f;
            }
        }
        if (!measure)
            return;
        nonSilent += active;
        const auto index = static_cast<size_t>(t - warmup);
        cpu[index] = static_cast<double>(cpuNs) * 0.001;
        elapsed[index] = std::chrono::duration<double, std::micro>(end - begin).count();
        full[index] = std::chrono::duration<double, std::micro>(Clock::now() - entry).count();
        if (index + 1 == elapsed.size())
            state.store(1);
    }

    void report() {
        // Report spikes only after the hardware callback has stopped.
        int events = 0;
        for (size_t i = 0; i < full.size() && events < 20; ++i) {
            if (clockStep[i] || full[i] > budget) {
                std::fprintf(stderr, "block %zu delta %.0f frames, total %.2f us, plugin %.2f us, cpu %.2f us\n",
                             i, clockStep[i], full[i], elapsed[i], cpu[i]);
                ++events;
            }
        }
        for (auto* times : {&elapsed, &full, &cpu}) {
            if (!plugin && times != &full)
                continue;
            const auto* scope = times == &elapsed ? "plugin" : (times == &full ? "total" : "thread_cpu");
            std::sort(times->begin(), times->end());
            const auto over = std::count_if(times->begin(), times->end(), [](double v) { return v > budget; });
            std::printf("%s,%s,%d,%d,%zu,%.2f,%.2f,%.2f,%ld,%d,%.0f,%d,%d\n",
                        !plugin ? "control" : (sweep ? "sweep" : "combined"), scope,
                        rate, block, times->size(),
                        std::accumulate(times->begin(), times->end(), 0.0) / times->size(),
                        (*times)[times->size() * 99 / 100], times->back(), static_cast<long>(over),
                        jumps, difference, noStamp, nonSilent);
        }
    }
};

struct ClockUnit {
    AudioUnit unit = nullptr;
    bool initialised = false, started = false;

    ~ClockUnit() {
        if (started)
            AudioOutputUnitStop(unit);
        if (initialised)
            AudioUnitUninitialize(unit);
        if (unit)
            AudioComponentInstanceDispose(unit);
    }

    OSStatus start(AudioDeviceID id, Driver& driver) {
        AudioComponentDescription type {kAudioUnitType_Output, kAudioUnitSubType_HALOutput,
                                        kAudioUnitManufacturer_Apple, 0, 0};
        const auto component = AudioComponentFindNext(nullptr, &type);
        if (!component)
            return -1;
        if (auto err = AudioComponentInstanceNew(component, &unit))
            return err;
        UInt32 disabled = 0;
        if (auto err = AudioUnitSetProperty(unit, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Input,
                                           1, &disabled, sizeof(disabled)))
            return err;
        if (auto err = AudioUnitSetProperty(unit, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global,
                                           0, &id, sizeof(id)))
            return err;
        AudioStreamBasicDescription fmt {};
        fmt.mSampleRate = rate;
        fmt.mFormatID = kAudioFormatLinearPCM;
        fmt.mFormatFlags = kAudioFormatFlagsNativeFloatPacked | kAudioFormatFlagIsNonInterleaved;
        fmt.mBytesPerPacket = fmt.mBytesPerFrame = sizeof(float);
        fmt.mFramesPerPacket = 1;
        fmt.mChannelsPerFrame = 2;
        fmt.mBitsPerChannel = 32;
        if (auto err = AudioUnitSetProperty(unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input,
                                           0, &fmt, sizeof(fmt)))
            return err;
        AURenderCallbackStruct cb {Driver::callback, &driver};
        if (auto err = AudioUnitSetProperty(unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input,
                                           0, &cb, sizeof(cb)))
            return err;
        if (auto err = AudioUnitInitialize(unit))
            return err;
        initialised = true;
        if (auto err = AudioOutputUnitStart(unit))
            return err;
        started = true;
        return noErr;
    }
};
}

int main(int argc, char** argv) {
    if (argc != 5 || std::string_view(argv[4]) != "--blackhole-128") {
        std::fprintf(stderr, "Usage: CoreAudioClock /path/to/plug-in.vst3 seconds combined|sweep --blackhole-128\n"
                             "       CoreAudioClock - seconds control --blackhole-128\n"
                             "Temporarily requests 128 frames on an idle, non-default BlackHole 2ch.\n");
        return 1;
    }
    char* end = nullptr;
    const auto seconds = std::strtol(argv[2], &end, 10);
    const std::string_view mode = argv[3];
    const bool control = mode == "control" && std::string_view(argv[1]) == "-";
    if (*end || seconds < 1 || seconds > 600 || (!control && mode != "sweep" && mode != "combined"))
        return 1;
    juce::ScopedJuceInitialiser_GUI initialise;
    juce::VST3PluginFormatHeadless format;
    Driver driver(static_cast<int>(seconds), mode == "sweep");
    if (!control && !driver.load(format, argv[1]))
        return 2;
    const auto id = virtualOutput();
    BufferRequest buffer{id};
    {
        if (!id || !buffer.prepare()) {
            std::fprintf(stderr, "Requires idle non-default BlackHole 2ch at 48000 Hz and 128 or 512 samples.\n");
            return 3;
        }
        ClockUnit audio;
        if (auto error = audio.start(id, driver)) {
            std::fprintf(stderr, "AUHAL error %d\n", static_cast<int>(error));
            return 4;
        }
        const auto limit = Clock::now() + std::chrono::seconds(seconds + 12);
        while (!driver.state.load() && Clock::now() < limit)
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (!buffer.restore())
        return 6;
    std::fprintf(stderr, "BlackHole 2ch, previous buffer %u, restored.\n", buffer.previous);
    const auto result = driver.state.load();
    if (result != 1 || !driver.nonSilent) {
        std::fprintf(stderr, "Render failed, state %d, non-silent blocks %d\n", result, driver.nonSilent);
        return 5;
    }
    if (driver.plugin)
        driver.plugin->releaseResources();
    std::puts("case,scope,rate,block,blocks,mean_us,p99_us,maximum_us,over_budget,discontinuities,delta_frames,missing_stamps,active_blocks");
    driver.report();
}
