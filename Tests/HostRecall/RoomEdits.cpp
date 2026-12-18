// Paced 64-channel processor calls on macOS, with and without structural edits.
// Report elapsed wall time and the processing thread's CPU time separately, in microseconds.
#include <algorithm>
#include <array>
#include <cstdlib>
#include <memory>
#include <cstdint>
#include <utility>
#include <ctime>
#include <juce_audio_processors_headless/juce_audio_processors_headless.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <iterator>
#include <mach/mach_time.h>
#include <numeric>
#include <string_view>
#include <thread>
#include <vector>

class AudioThread final : public juce::Thread {
  public:
    explicit AudioThread(std::function<int()> callback)
        : Thread("AmbVerb probe"), render(std::move(callback)) {}
    void run() override { result = render(); }
    int result = 7;

  private:
    std::function<int()> render;
};

int main(int argc, char** argv) {
    // Optional duration selects the focused 48 kHz / 128 sample suite.
    const bool transitions = (argc == 4 || argc == 5) && std::string_view(argv[2]) == "--transitions";
    const int pauseMs = transitions && argc == 5 ? std::atoi(argv[4]) : 900;
    if (pauseMs < 1 || pauseMs > 30000)
        return 1;
    const bool pacedCapture = argc == 5 && std::string_view(argv[2]) == "--capture"
                              && std::string_view(argv[4]) == "--paced";
    const bool capture = transitions || pacedCapture || (argc == 4 && std::string_view(argv[2]) == "--capture");
    const bool realtime = !capture && (argc == 4 || argc == 5) && std::string_view(argv[3]) == "--rt";
    if (argc != 2 && argc != 3 && !realtime && !capture)
        return 1;
    const bool focus = argc >= 3;
    const int seconds = focus && !capture ? std::atoi(argv[2]) : 3;
    if (seconds < 2 || seconds > 600)
        return 1;
    juce::ScopedJuceInitialiser_GUI initialise;
    juce::VST3PluginFormatHeadless format;
    juce::OwnedArray<juce::PluginDescription> desc;
    format.findAllTypesForFile(desc, juce::String::fromUTF8(argv[1]));
    if (desc.size() != 1 || !desc[0]->name.containsIgnoreCase("AmbVerb"))
        return 2;
    juce::String error;
    auto plugin = format.createInstanceFromDescription(*desc[0], 48000, 512, error);
    if (!plugin)
        return 3;
    auto parameter = [&](juce::String name) {
        for (auto* p : plugin->getParameters())
            if (p->getName(64) == name)
                return p;
        std::exit(4);
    };
    enum Control { room, decay, ratio, distance, early, late, volume };
    juce::AudioProcessorParameter* parameters[] = {parameter("Room Size"),
                                                   parameter("T60 (0 Hz)"),
                                                   parameter("T60 Ratio"),
                                                   parameter("Distance"),
                                                   parameter("Early Reflections Volume"),
                                                   parameter("Late Reverb Volume"),
                                                   parameter("ER/LR Volume")};
    auto set = [&](Control id, float value) { parameters[id]->setValueNotifyingHost(value); };
    if (capture) {
        // Deterministic output for cmp. Gain automation runs synchronously.
        // Prepare each room independently so worker timing cannot affect the null test.
        auto bus = juce::AudioChannelSet::ambisonic(7);
        plugin->releaseResources();
        if (!plugin->setBusesLayout({{bus}, {bus}}))
            return 5;
        juce::AudioBuffer<float> data(64, 128);
        juce::MidiBuffer midi;
        juce::Random rng(7931);
        auto file = std::unique_ptr<FILE, decltype(&std::fclose)>(std::fopen(argv[3], "wbx"), &std::fclose);
        if (!file)
            return 8;
        const auto sizes = transitions ? std::vector<float>{.637f}
                                       : std::vector<float>{0.f, .46f, .499f, .5f, .637f, .7f, 1.f};
        for (float size : sizes) {
            set(room, size);
            set(decay, .3f + .2f * size);
            set(ratio, .1f + .8f * size);
            plugin->prepareToPlay(48000, 128);
            const auto start = std::chrono::steady_clock::now();
            for (int t = 0; t < 640; ++t) {
                for (int ch = 0; ch < 64; ++ch)
                    for (int i = 0; i < 128; ++i)
                        data.setSample(ch, i, t < 400 ? (rng.nextFloat() - .5f) * .1f : 0.f);
                // Let the worker complete A -> B -> A between calls. This
                // tests both crossfades with a live tail at fixed block indices.
                const bool changed = transitions && (t == 128 || t == 320);
                if (changed)
                    set(room, t == 128 ? .46f : size);
                const float v = .5f + .4f * std::sin(.02f * t);
                set(distance, v);
                set(early, 1.f - v);
                set(late, v);
                set(volume, .5f + .5f * v);
                plugin->processBlock(data, midi);
                if (changed)
                    juce::Thread::sleep(pauseMs);
                for (int ch = 0; ch < 64; ++ch)
                    if (std::fwrite(data.getReadPointer(ch), sizeof(float), 128, file.get()) != 128)
                        return 8;
                if (pacedCapture)
                    std::this_thread::sleep_until(start + std::chrono::nanoseconds(
                        (t + 1) * 128LL * 1000000000 / 48000));
            }
            plugin->releaseResources();
        }
        return std::fflush(file.get()) == 0 ? 0 : 8;
    }
    using Clock = std::chrono::steady_clock;
    std::puts("rate block case deadline p50 p95 p99 maximum samples over_budget cpu_p50 cpu_p95 cpu_p99 "
              "cpu_over_budget finish_late mean process_cpu_mean start_after_deadline");
    const std::vector<int> rates = focus ? std::vector<int>{48000} : std::vector<int>{48000, 96000};
    const std::vector<int> blocks = focus ? std::vector<int>{128} : std::vector<int>{64, 256};
    enum Mode { fixed, decaySteps, roomSteps, combined, sweep, delayCheck, stepCheck };
    const char* names[] = {"static", "decay", "room", "combined", "sweep", "tracking", "steps"};
    const std::string_view only = realtime && argc == 5 ? argv[4] : "";
    if (!only.empty() && std::find(std::begin(names), std::end(names), only) == std::end(names))
        return 1;
    for (int rate : rates)
        for (int block : blocks) {
            for (int mode = 0; mode <= (focus ? stepCheck : roomSteps); ++mode) {
                if (!only.empty() && only != names[mode])
                    continue;
                plugin->releaseResources();
                auto bus = juce::AudioChannelSet::ambisonic(7);
                if (!plugin->setBusesLayout({{bus}, {bus}}))
                    return 5;
                set(room, .637f);
                set(decay, .3f);
                set(ratio, .6f);
                const bool tracking = mode == delayCheck || mode == stepCheck;
                set(distance, tracking ? 0.f : .1f);
                set(early, .7f);
                set(late, .7f);
                set(volume, tracking ? 0.f : 1.f);
                plugin->prepareToPlay(rate, block);
                juce::AudioBuffer<float> data(64, block);
                std::vector<std::vector<float>> signal(64, std::vector<float>(block));
                for (int ch = 0; ch < 64; ++ch)
                    for (int i = 0; i < block; ++i)
                        signal[ch][i] = 0.005 * std::sin((1 + ch) * (i + 1) * 0.0007);
                // Probe the room-dependent dry delay with a periodic impulse.
                // Count distinct dominant offsets while moving, then check the
                // final delay after holding size 1800 for the last second.
                if (tracking) {
                    std::fill(signal[0].begin(), signal[0].end(), 0.f);
                    signal[0][0] = .25f;
                }
                std::array<bool, 128> offsets{};
                int finalOffset = -1;
                int matched = 0, requests = 0, arrivals = 0;
                juce::MidiBuffer midi;
                const double budget = 1.e6 * block / rate;
                int n = rate * seconds / block;
                int finishLate = 0, startAfterDeadline = 0;
                double processUs = 0.0;
                std::vector<double> timings;
                timings.reserve(n);
                std::vector<double> cpu;
                cpu.reserve(n);
                const auto ticks = juce::Time::getHighResolutionTicksPerSecond() * double(block) / rate;
                auto render = [&]() -> int {
                    const auto epoch = mach_absolute_time();
                    const auto start = Clock::now();
                    int last = 0, lastOffset = -1;
                    uint64_t processStart = 0;
                    for (int t = 0; t < n; ++t) {
                        // Include all plugin threads and the host itself. Take just two
                        // process-clock readings per case, outside the timed callbacks.
                        if (t * block >= rate / 3 && timings.empty())
                            processStart = clock_gettime_nsec_np(CLOCK_PROCESS_CPUTIME_ID);
                        for (int ch = 0; ch < 64; ++ch)
                            data.copyFrom(ch, 0, signal[ch].data(), block);
                        const bool rapid = mode == combined || mode == stepCheck;
                        const int step = t * block * (rapid ? 4 : 2) / rate;
                        if (step != last) {
                            if (mode == decaySteps)
                                set(decay, step % 2 ? .5f : .25f);
                            if (mode == roomSteps)
                                set(room, step % 2 ? .59f : .637f);
                            if (rapid) {
                                // Cross the partition-size boundary every 250 ms.
                                set(room, step % 2 ? .46f : .76f);
                                set(decay, step % 2 ? .55f : .22f);
                                set(ratio, step % 2 ? .28f : .81f);
                            }
                            last = step;
                        }
                        if (mode == delayCheck)
                            set(room, t < n - rate / block ? .5f + .45f * std::sin(t * .017f) : .8f);
                        if (mode == combined || mode == sweep) {
                            const float x = .5f + .45f * std::sin(t * .017f);
                            set(distance, x);
                            set(early, 1.f - x);
                            set(late, x);
                            set(volume, .5f + .5f * x);
                            if (mode == sweep) {
                                set(room, x);
                                set(decay, .2f + .5f * x);
                                set(ratio, .9f - .6f * x);
                            }
                        }
                        const auto deadline =
                            start + std::chrono::nanoseconds((long long)(1000 * (t + 1) * budget));
                        const auto c = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID);
                        auto a = Clock::now();
                        plugin->processBlock(data, midi);
                        auto b = Clock::now();
                        const auto cycles = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID) - c;
                        for (int ch = 0; ch < 64; ++ch) {
                            const auto* signalOut = data.getReadPointer(ch);
                            for (int i = 0; i < block; ++i)
                                if (!std::isfinite(signalOut[i]))
                                    return 6;
                        }
                        if (tracking && t * block >= rate / 3) {
                            auto* x = data.getReadPointer(0);
                            auto* peak = std::max_element(x, x + block);
                            const int offset = *peak > .1f ? int(peak - x) : -1;
                            if (mode == delayCheck) {
                                if (offset >= 0 && t < n - rate / block)
                                    offsets[static_cast<size_t>(offset)] = true;
                                if (t == n - 1)
                                    finalOffset = offset;
                            } else if ((t + 1) * block * 4 / rate != step) {
                                // Last block before each new request. Count the
                                // actual changes too, since an unmoving room
                                // could match every second target by chance.
                                const int expected = ((step % 2 ? 3650 : 4400) - 100) % block;
                                if (step > 1) {
                                    ++requests;
                                    matched += offset == expected;
                                    arrivals += offset == expected && offset != lastOffset;
                                }
                                lastOffset = offset;
                            }
                        }
                        if (t * block >= rate / 3) {
                            if (a > deadline)
                                ++startAfterDeadline;
                            if (b > deadline)
                                ++finishLate;
                            timings.push_back(std::chrono::duration<double, std::micro>(b - a).count());
                            cpu.push_back(0.001 * cycles);
                        }
                        if (realtime)
                            mach_wait_until(epoch + static_cast<uint64_t>((t + 1) * ticks));
                        else
                            std::this_thread::sleep_until(deadline);
                    }
                    processUs = 0.001 * (clock_gettime_nsec_np(CLOCK_PROCESS_CPUTIME_ID) - processStart);
                    return 0;
                };
                if (realtime) {
                    AudioThread thread(render);
                    auto options = juce::Thread::RealtimeOptions{}
                                       .withPeriodMs(budget / 1000)
                                       .withProcessingTimeMs(1.0)
                                       .withMaximumProcessingTimeMs(budget / 1000);
                    if (!thread.startRealtimeThread(options))
                        return 7;
                    thread.waitForThreadToExit(-1);
                    if (thread.result)
                        return thread.result;
                } else if (auto result = render())
                    return result;
                if (mode == stepCheck)
                    std::fprintf(stderr, "Dry steps: %d/%d matched at 250 ms, %d changed to target\n",
                                 matched, requests, arrivals);
                if (mode == delayCheck)
                    std::fprintf(stderr, "Dry delay offsets during sweep: %d, final: %d (expected %d)\n",
                                 int(std::count(offsets.begin(), offsets.end(), true)), finalOffset,
                                 (4500 - 100) % 128);
                std::sort(timings.begin(), timings.end());
                std::sort(cpu.begin(), cpu.end());
                auto cpuMiss = std::count_if(cpu.begin(), cpu.end(), [&](double v) { return v > budget; });
                auto count =
                    std::count_if(timings.begin(), timings.end(), [&](double v) { return v > budget; });
                std::printf("%d %d %s %.2f %.2f %.2f %.2f %.2f %zu %d %.2f %.2f %.2f %d %d %.2f %.2f %d\n",
                            rate, block,
                            names[mode], budget, timings[timings.size() / 2],
                            timings[timings.size() * 95 / 100], timings[timings.size() * 99 / 100],
                            timings.back(), timings.size(), int(count), cpu[cpu.size() / 2],
                            cpu[cpu.size() * 95 / 100], cpu[cpu.size() * 99 / 100], int(cpuMiss), finishLate,
                            std::accumulate(timings.begin(), timings.end(), 0.0) / timings.size(),
                            processUs / timings.size(), startAfterDeadline);
                std::fflush(stdout);
            }
        }
    plugin->releaseResources();
    return 0;
}
