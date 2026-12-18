#pragma once

#include <juce_dsp/juce_dsp.h>

#include "CompilationFlags.h"

#if AMBVERB_DSP_WORKERS > 0
 #include <atomic>
 #include <mach/mach.h>
 #include <pthread.h>
 #include <system_error>
 #include <thread>
#endif
#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

#include "PortableDsp.hpp"

// Collect a frame, spread its transforms and products across the next
// frame, then play the result. Both the early reflections and the delayed
// part of the FDN correction can afford this latency within their delays.
class ScheduledConvolution
{
public:
    struct Filters
    {
        Filters(int channels, int partition) : Filters(channels, channels, partition) {}

        Filters(int numInputs, int numOutputs, int partition, int workWindow = 0)
            : inputs(numInputs), window(workWindow == 0 ? partition : workWindow),
              period(static_cast<size_t>(partition)), rows(static_cast<size_t>(numOutputs))
        {
            jassert(numInputs > 0 && numOutputs > 0 && juce::isPowerOfTwo(partition));
            jassert(window > 0 && window <= partition);
        }

        [[nodiscard]] int fftOrder() const noexcept
        {
            return juce::findHighestSetBit(static_cast<juce::uint32>(2 * period));
        }

        // Called only during filter design, in ascending input order per row.
        void addRoute(int input, int output, const std::vector<float>& impulse,
                      juce::dsp::FFT& designFft)
        {
            jassert(juce::isPositiveAndBelow(input, inputs));
            jassert(juce::isPositiveAndBelow(output, static_cast<int>(rows.size())));
            ambverb::dsp::partitionImpulse(impulse.data(), impulse.size(), 1.0f, period, designFft,
                [&](size_t offset, std::vector<float> bins) {
                    const int lag = static_cast<int>(offset);
                    rows[static_cast<size_t>(output)].push_back({ input, lag, std::move(bins) });
                    historyLength = std::max(historyLength, lag + 1);
                    ++products;
                });
        }

        struct Partition
        {
            int input;
            int lag;
            std::vector<float> bins;
        };
        const int inputs, window;
        const size_t period;
        std::vector<std::vector<Partition>> rows;
        int historyLength = 1;
        int products = 0;
    };

    explicit ScheduledConvolution(std::shared_ptr<const Filters> impulse, bool parallel = false)
        : filters(std::move(impulse)),
          inputs(filters->inputs), outputs(static_cast<int>(filters->rows.size())),
          frameSize(static_cast<int>(filters->period)),
          totalWork(filters->products + (inputs + outputs) * transformCost),
          history(static_cast<size_t>(inputs * filters->historyLength) * (parallel ? 2u : 1u)),
          storage(history.size() * 2 * filters->period),
          audio(*filters), collecting(inputs, frameSize), previous(inputs, frameSize),
          playing(outputs, frameSize), next(outputs, frameSize), overlap(outputs, frameSize)
    {
       #if AMBVERB_DSP_WORKERS > 0
        if (parallel) {
            helper = std::make_unique<Worker>(*this);
            if (!helper->start())
                helper.reset();
        }
       #endif
        reset();
    }

    [[nodiscard]] int latency() const noexcept { return frameSize + filters->window; }

    void reset() noexcept
    {
        for (auto* buffer : { &collecting, &previous, &playing, &next, &overlap })
            buffer->clear();
        // An older job may still be reading its pinned spectra. Forget the
        // live mapping without clearing or reusing the worker's slots.
        std::fill(audio.bases.begin(), audio.bases.end(), -1);
        position = 0;
        audio.head = 0;
        startFrame(false);
    }

    void process(const float* const* input, float* const* output, int samples) noexcept
    {
        for (int offset = 0; offset < samples;) {
            // The output frame can start part-way through the collection
            // frame. Stop at that boundary before swapping playback buffers.
            const int window = filters->window;
            const bool computing = position < window;
            const int read = position - window + (computing ? frameSize : 0);
            const int count = std::min(samples - offset, (computing ? window : frameSize) - position);
            for (int ch = 0; ch < inputs; ++ch)
                std::copy_n(input[ch] + offset, count, collecting.getWritePointer(ch, position));
            for (int ch = 0; ch < outputs; ++ch)
                std::copy_n(playing.getReadPointer(ch, read), count, output[ch] + offset);

            offset += count;
            position += count;
            if (computing) {
                int target = position * totalWork / window;
               #if AMBVERB_DSP_WORKERS > 0
                // Leave the worker one short callback to start the input FFTs.
                // Keep the original deadline, even when it never wakes up.
                if (submitted && window >= 1024) {
                    constexpr int lead = 128;
                    target = std::max(0, position - lead) * totalWork / (window - lead);
                }
               #endif
                advance(target);
            }
            if (position == window) {
                jassert(outputChannel == outputs);
                std::swap(playing, next);
            }
            if (position == frameSize) {
                std::swap(collecting, previous);
                position = 0;
                audio.head = audio.head == 0 ? audio.bases.size() - 1 : audio.head - 1;
                startFrame(true);
            }
        }
    }

private:
    // Relative costs only control scheduling, never the numerical result.
    static constexpr int transformCost = 8;

    // Each thread has its own FFT, partial row and mapping from logical
    // history positions to the first channel of a physical spectrum bank.
    struct Frame
    {
        explicit Frame(const Filters& f)
            : fft(f.fftOrder()), scratch(4 * f.period), sum(2 * f.period),
              bases(static_cast<size_t>(f.historyLength), -1) {}

        void clearRow() noexcept
        {
            if (active)
                std::fill(sum.begin(), sum.end(), 0.0f);
            active = false;
            product = 0;
        }

        const float* inverse() noexcept
        {
            if (!active)
                return nullptr;
            ambverb::dsp::interleave(sum.data(), scratch.data(), sum.size() / 2);
            fft.performRealOnlyInverseTransform(scratch.data());
            return scratch.data();
        }

        juce::dsp::FFT fft;
        std::vector<float> scratch, sum;
        std::vector<int> bases;
        size_t head = 0, product = 0;
        bool active = false;
    };

    void forward(Frame& frame, int channel, const float* samples) noexcept
    {
        const auto slot = static_cast<size_t>(frame.bases[frame.head] + channel);
        const bool present = std::any_of(samples, samples + frameSize,
                                         [](float v) { return v != 0.0f; });
        if (!present) {
            history[slot] = nullptr;
            return;
        }
        auto* scratch = frame.scratch.data();
        std::copy_n(samples, frameSize, scratch);
        std::fill_n(scratch + frameSize, frameSize, 0.0f);
        frame.fft.performRealOnlyForwardTransform(scratch, true);
        auto* dest = storage.data() + slot * 2 * filters->period;
        ambverb::dsp::split(scratch, dest, filters->period);
        history[slot] = dest;
    }

    void multiply(Frame& frame, const std::vector<Filters::Partition>& row, size_t end) const noexcept
    {
        while (frame.product < end) {
            ambverb::dsp::Product group[2];
            int used = 0;
            do {
                const auto& part = row[frame.product++];
                auto index = frame.head + static_cast<size_t>(part.lag);
                if (index >= frame.bases.size())
                    index -= frame.bases.size();
                const int base = frame.bases[index];
                if (base >= 0) {
                    if (const auto* signal = history[static_cast<size_t>(base + part.input)])
                        group[used++] = { signal, part.bins.data() };
                }
            } while (used < 2 && frame.product < end);

            if (used == 2)
                ambverb::dsp::accumulate<2>(group, frame.sum.data(), filters->period);
            else if (used == 1)
                ambverb::dsp::accumulate<1>(group, frame.sum.data(), filters->period);
            frame.active |= used != 0;
        }
    }

   #if AMBVERB_DSP_WORKERS > 0
   #if defined(AMBVERB_PARALLEL_TEST)
    friend struct ParallelTest;
   #endif
    // One in-flight frame. Only the worker waits. Publication is monotonic:
    // -1 = working on inputs, 0 = spectra ready, k = first k rows
    // either published or already mixed by the audio thread. Publishing
    // the final count returns the worker's buffers to the audio thread.
    struct Worker final
    {
        static_assert(std::atomic<int>::is_always_lock_free && std::atomic<bool>::is_always_lock_free);
        explicit Worker(ScheduledConvolution& owner)
            : bank(owner), task(*bank.filters),
              input(bank.inputs, bank.frameSize), result(bank.outputs, 2 * bank.frameSize),
              valid(static_cast<size_t>(bank.outputs)), completed(bank.outputs)
        {
            input.clear();
            result.clear();
        }

        bool start()
        {
            if (semaphore_create(mach_task_self(), &wake, SYNC_POLICY_FIFO, 0) != KERN_SUCCESS)
                return false;
            try {
                thread = std::thread([this] { run(); });
            } catch (const std::system_error&) {
                return false;
            }
            return true;
        }

        ~Worker()
        {
            // Only room disposal or teardown can join. A wake with no
            // pending frame requests exit, even with a queued first job.
            if (thread.joinable()) {
                pending.store(false, std::memory_order_release);
                semaphore_signal(wake);
                thread.join();
            }
            if (wake != MACH_PORT_NULL)
                semaphore_destroy(mach_task_self(), wake);
        }

        bool submit(const Frame& live, juce::AudioBuffer<float>& samples) noexcept
        {
            if (completed.load(std::memory_order_acquire) != bank.outputs)
                return false;
            task.head = live.head;
            std::copy(live.bases.begin(), live.bases.end(), task.bases.begin());
            task.bases[task.head] = static_cast<int>(task.head) * bank.inputs;
            // Rotate the third input buffer into service. Both threads can
            // read the submitted frame until the next successful handoff.
            std::swap(input, samples);

            consumed.store(0, std::memory_order_relaxed);
            completed.store(-1, std::memory_order_relaxed);
            pending.store(true, std::memory_order_release);
           #if defined(AMBVERB_PARALLEL_TEST)
            if (deferWake)
                return true;
           #endif
            semaphore_signal(wake);
            return true;
        }

        void run() noexcept
        {
            pthread_setname_np(bank.inputs == 1 ? "AmbVerb correction" : "AmbVerb reflections");
            pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
            juce::ScopedNoDenormals noDenormals;
            for (;;) {
                const auto status = semaphore_wait(wake);
                if (status == KERN_ABORTED)
                    continue;
                if (status != KERN_SUCCESS || !pending.exchange(false, std::memory_order_acquire))
                    break;

                if (consumed.load(std::memory_order_relaxed) == bank.outputs) {
                    completed.store(bank.outputs, std::memory_order_release);
                    continue;
                }
                for (int ch = 0; ch < bank.inputs; ++ch)
                    bank.forward(task, ch, input.getReadPointer(ch));
                completed.store(0, std::memory_order_release);
                for (int ch = 0; ch < bank.outputs; ++ch) {
                    // The audio thread only moves forward in a job. A
                    // stale count can cost extra work, never a missing row.
                    if (ch < consumed.load(std::memory_order_relaxed)) {
                        completed.store(ch + 1, std::memory_order_release);
                        continue;
                    }
                    const auto i = static_cast<size_t>(ch);
                    const auto& row = bank.filters->rows[i];
                    bank.multiply(task, row, row.size());
                    const auto* data = task.inverse();
                    valid[i] = static_cast<std::uint8_t>(data != nullptr);
                    if (data)
                        std::copy_n(data, 2 * bank.frameSize, result.getWritePointer(ch));
                    task.clearRow();
                    completed.store(ch + 1, std::memory_order_release);
                }
            }
        }

        ScheduledConvolution& bank;
        Frame task;
        juce::AudioBuffer<float> input, result;
        std::vector<std::uint8_t> valid;
        std::atomic<int> completed;
        std::atomic<int> consumed { 0 };
        std::atomic<bool> pending { false };
        semaphore_t wake = MACH_PORT_NULL;
        std::thread thread;
       #if defined(AMBVERB_PARALLEL_TEST)
        bool deferWake = false;
       #endif
    };
   #endif

    void startFrame(bool collected) noexcept
    {
        inputChannel = outputChannel = work = 0;
        audio.clearRow();
        int base = static_cast<int>(audio.head) * inputs;
       #if AMBVERB_DSP_WORKERS > 0
        submitted = collected && helper && helper->submit(audio, previous);
        // The helper pins at most one of two banks at each logical index.
        // This holds even if it falls a whole ring behind or reset intervenes.
        if (helper && helper->task.bases[audio.head] == base)
            base += inputs * filters->historyLength;
       #else
        juce::ignoreUnused(collected);
       #endif
        audio.bases[audio.head] = base;
    }

    void advance(int target) noexcept
    {
       #if AMBVERB_DSP_WORKERS > 0
        int ready = -1;
       #endif
        while (work < target) {
           #if AMBVERB_DSP_WORKERS > 0
            // A worker can catch up while we finish an input transform.
            if (submitted && outputChannel >= ready)
                ready = helper->completed.load(std::memory_order_acquire);
            if (inputChannel < inputs && ready >= 0) {
                audio.bases[audio.head] = helper->task.bases[audio.head];
                work += (inputs - inputChannel) * transformCost;
                inputChannel = inputs;
                continue;
            }
           #endif
            if (inputChannel < inputs) {
               #if AMBVERB_DSP_WORKERS > 0
                const auto& source = submitted ? helper->input : previous;
               #else
                const auto& source = previous;
               #endif
                forward(audio, inputChannel, source.getReadPointer(inputChannel));
                ++inputChannel;
                work += transformCost;
                continue;
            }

            const auto i = static_cast<size_t>(outputChannel);
            const auto& row = filters->rows[i];
            const float* data;
           #if AMBVERB_DSP_WORKERS > 0
            if (outputChannel < ready) {
                data = helper->valid[i] ? helper->result.getReadPointer(outputChannel) : nullptr;
                work += static_cast<int>(row.size() - audio.product);
            } else
           #endif
            {
                if (audio.product < row.size()) {
                    const auto end = std::min(row.size(), audio.product + static_cast<size_t>(target - work));
                    work += static_cast<int>(end - audio.product);
                    multiply(audio, row, end);
                    continue;
                }
                data = audio.inverse();
            }

            auto* nextFrame = next.getWritePointer(outputChannel);
            auto* remainder = overlap.getWritePointer(outputChannel);
            if (data) {
                juce::FloatVectorOperations::add(nextFrame, data, remainder, frameSize);
                std::copy_n(data + frameSize, frameSize, remainder);
            } else {
                std::copy_n(remainder, frameSize, nextFrame);
                std::fill_n(remainder, frameSize, 0.0f);
            }
            audio.clearRow();
            ++outputChannel;
            work += transformCost;
        }
       #if AMBVERB_DSP_WORKERS > 0
        if (submitted && outputChannel > 0 && outputChannel > ready)
            helper->consumed.store(outputChannel, std::memory_order_relaxed);
       #endif
    }

    std::shared_ptr<const Filters> filters;
    const int inputs, outputs, frameSize, totalWork;
    std::vector<const float*> history;
    std::vector<float> storage;
    Frame audio;
    juce::AudioBuffer<float> collecting, previous, playing, next, overlap;
    int position = 0, inputChannel = 0, outputChannel = 0, work = 0;
   #if AMBVERB_DSP_WORKERS > 0
    // Destroy the helper before its bank and immutable filters.
    std::unique_ptr<Worker> helper;
    bool submitted = false;
   #endif
};
