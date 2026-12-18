#include "PluginEditor.h"
#include "PluginProcessor.h"

#include "ReverbEngine.hpp"
#if defined(AMBVERB_SPATIAL_STEREO)
 #include "SpatialStereo.hpp"
#endif

#include <algorithm>
#include <cmath>

namespace
{
constexpr auto parameterVersion = 1;
}

// Created only by prepareToPlay. The worker polls the atomic parameters, so
// automation never posts a message, allocates a filter or waits in processBlock.
class AmbVerbAudioProcessor::Renderer final : private juce::Thread
{
public:
    Renderer(AmbVerbAudioProcessor& owner, int order, double rate)
        : Thread("AmbVerb room"), processor(owner), processingOrder(order),
          channels(channelCountForOrder(order)), sampleRate(rate),
          workers(order == MaxAmbisonicsOrder && !owner.isNonRealtime() ? AMBVERB_DSP_WORKERS : 0),
          fadeLength(static_cast<int>(0.06 * rate)), inputFade(static_cast<int>(0.005 * rate)),
          input(channels, MaxChunkSize), splitBuffer(channels, MaxChunkSize),
          gains(3, MaxChunkSize), lastBuilt(readRoom()), active(build(lastBuilt))
    {
        initialiseGains();
        // Do not starve structural edits under sustained worker load.
        startThread(workers > 0 ? Priority::normal : Priority::low);
    }

    ~Renderer() override { stopThread(-1); }

    void reset() noexcept
    {
        active->reset();
        if (fading) {
            replacement->reset();
            transitionPosition = -std::max(active->onset, replacement->onset);
        }
        initialiseGains();
       #if defined(AMBVERB_SPATIAL_STEREO)
        spatial.reset();
       #endif
    }

    void process(juce::AudioBuffer<float>& buffer) noexcept
    {
        const auto requested = readRoom();
        if (!(requested == previousRequest)) {
            previousRequest = requested;
            editCount.fetch_add(1, std::memory_order_relaxed);
            samplesSinceEdit = 0;
        }
        acceptRoom(requested);
        if (samplesSinceEdit < inputFade)
            samplesSinceEdit += buffer.getNumSamples();
        const auto targets = readGains();
        const bool monitoring = processor.meterUsers.load(std::memory_order_relaxed) > 0;
        std::array<float, 3> activity {};
        for (size_t i = 0; i < levels.size(); ++i)
            levels[i].setTargetValue(targets[i]);

        for (int offset = 0; offset < buffer.getNumSamples(); offset += MaxChunkSize) {
            const int count = std::min(MaxChunkSize, buffer.getNumSamples() - offset);
            readInput(buffer, offset, count);
            for (int ch = 0; ch < 3; ++ch) {
                auto* data = gains.getWritePointer(ch);
                auto& level = levels[static_cast<size_t>(ch)];
                for (int i = 0; i < count; ++i)
                    data[i] = level.getNextValue();
            }

            if (fading)
                renderTransition(count);
            else if (monitoring)
                active->process<true>(input.getArrayOfReadPointers(), gains.getArrayOfReadPointers(),
                                      count, nullptr, nullptr, &activity);
            else
                active->process(input.getArrayOfReadPointers(), gains.getArrayOfReadPointers(), count);
            writeOutput(buffer, offset, count, activity);
            if (fading && transitionPosition >= fadeLength) {
                replacement->finishTransition(*active);
                active.swap(replacement);
                fading = false;
            }
        }
        if (monitoring)
            for (size_t i = 0; i < activity.size(); ++i)
                if (activity[i] > processor.pathPeaks[i].load(std::memory_order_relaxed))
                    processor.pathPeaks[i].store(activity[i], std::memory_order_relaxed);
        processor.changingRoom.store(fading || !(active->settings == readRoom()), std::memory_order_relaxed);
    }

private:
    // Fade the excitation of each reflection filter at its input. Offset
    // both ramps by the corresponding room delay so that their onsets meet.
    // Once a frame goes silent its FFT and products can be skipped, while
    // existing reflections still ring out from the spectral history.
    const float* const* reflectionInput(int onset, int count, bool incoming) noexcept
    {
        const int phase = transitionPosition + onset;
        if (phase >= inputFade || phase + count <= 0) {
            if (incoming == (phase >= inputFade))
                return input.getArrayOfReadPointers();
            splitBuffer.clear();
        } else {
            for (int i = 0; i < count; ++i) {
                const float ramp = juce::jlimit(0.0f, 1.0f,
                    static_cast<float>(phase + i) / static_cast<float>(inputFade));
                inputRamp[static_cast<size_t>(i)] = incoming ? ramp : 1.0f - ramp;
            }
            for (int ch = 0; ch < channels; ++ch)
                juce::FloatVectorOperations::multiply(splitBuffer.getWritePointer(ch),
                    input.getReadPointer(ch), inputRamp.data(), count);
        }
        return splitBuffer.getArrayOfReadPointers();
    }

    void renderTransition(int count) noexcept
    {
        const bool split = !replacement->sharesReflections();
        const auto* signal = input.getArrayOfReadPointers();
        const auto* mix = gains.getArrayOfReadPointers();
        active->process(signal, mix, count, nullptr,
                        split ? reflectionInput(active->onset, count, false) : nullptr);
        replacement->process(signal, mix, count, active.get(),
                             split ? reflectionInput(replacement->onset, count, true) : nullptr);

        for (int i = 0; i < count; ++i) {
            const float p = static_cast<float>(transitionPosition + i);
            mixRamp[static_cast<size_t>(i)] = juce::jlimit(0.0f, 1.0f, p / static_cast<float>(fadeLength));
            tailRamp[static_cast<size_t>(i)] = juce::jlimit(0.0f, 1.0f,
                (static_cast<float>(fadeLength) - p) / static_cast<float>(fadeLength - inputFade));
        }
        for (int ch = 0; ch < channels; ++ch) {
            auto* a = active->output.getWritePointer(ch);
            const auto* b = replacement->output.getReadPointer(ch);
            for (int i = 0; i < count; ++i)
                a[i] += mixRamp[static_cast<size_t>(i)] * (b[i] - a[i]);
            if (split) {
                const auto* oldEarly = active->transitionReflections(ch);
                const auto* newEarly = replacement->transitionReflections(ch);
                for (int i = 0; i < count; ++i)
                    a[i] += tailRamp[static_cast<size_t>(i)] * oldEarly[i] + newEarly[i];
            }
        }
        transitionPosition += count;
    }

    RoomSettings readRoom() const noexcept
    {
        return { processor.roomSizeParameter->load(std::memory_order_relaxed),
                 processor.fdnT60Parameter->load(std::memory_order_relaxed),
                 processor.fdnT60RatioParameter->load(std::memory_order_relaxed) };
    }

    std::array<float, 3> readGains() const noexcept
    {
        return mixGains(processor.distanceParameter->load(std::memory_order_relaxed),
                        processor.earlyRefVolumeParameter->load(std::memory_order_relaxed),
                        processor.fdnVolumeParameter->load(std::memory_order_relaxed),
                        processor.reverbVolumeParameter->load(std::memory_order_relaxed));
    }

    void initialiseGains() noexcept
    {
        const auto initial = readGains();
        for (size_t i = 0; i < levels.size(); ++i) {
            levels[i].reset(sampleRate, 0.01);
            levels[i].setCurrentAndTargetValue(initial[i]);
        }
    }

    std::unique_ptr<ReverbEngine> build(RoomSettings settings)
    {
        auto filters = designEarlyReflections(processingOrder, reflectionSpacing(settings.size),
                                              workers > 0);
        return std::make_unique<ReverbEngine>(settings, channels, sampleRate, std::move(filters), workers);
    }

    void run() override
    {
        while (!threadShouldExit()) {
            const auto revision = editCount.load(std::memory_order_relaxed);
            wait(20);
            if (threadShouldExit())
                break;

            std::unique_ptr<ReverbEngine> discarded;
            {
                const juce::SpinLock::ScopedLockType guard(exchangeLock);
                discarded.swap(retired);
            }
            discarded.reset();

            const auto room = readRoom();
            if (room == lastBuilt)
                continue;

            // Parallel design can outrun the crossfade. During a sweep,
            // let the audio thread consume the waiting room first. After
            // motion stops, always replace a stale design with the target.
            if (workers > 0 && ready.load(std::memory_order_acquire)
                && editCount.load(std::memory_order_relaxed) - revision >= 3)
                continue;

            auto designed = build(room);
            if (threadShouldExit())
                return;
            // Publish at most one snapshot. The audio thread distinguishes a
            // superseded single edit from a sweep that outpaces filter design.
            lastBuilt = room;
            const juce::SpinLock::ScopedLockType guard(exchangeLock);
            pendingRevision = revision;
            pending.swap(designed);
            ready.store(true, std::memory_order_release);
        }
    }

    void acceptRoom(RoomSettings requested) noexcept
    {
        if (fading || (!replacement && !ready.load(std::memory_order_acquire)))
            return;

        {
            const juce::SpinLock::ScopedTryLockType guard(exchangeLock);
            if (!guard.isLocked() || retired)
                return;

            // Only the worker frees old or superseded rooms during playback.
            retired.swap(replacement);
            if (!pending)
                return;
            if (!(pending->settings == requested)) {
                // During continuous motion, crossfade to the latest completed
                // room instead of starving until the gesture stops. Once the
                // control settles, only its exact target is eligible.
                const auto edits = editCount.load(std::memory_order_relaxed) - pendingRevision;
                if (edits < 3 || samplesSinceEdit >= inputFade || active->settings == requested)
                    return;
            }
            replacement.swap(pending);
            ready.store(false, std::memory_order_release);
        }
        fading = !(active->settings == replacement->settings);
        if (fading) {
            replacement->beginTransition(*active);
            transitionPosition = -std::max(active->onset, replacement->onset);
        }
    }

    void readInput(const juce::AudioBuffer<float>& buffer, int offset, int count) noexcept
    {
       #if defined(AMBVERB_SPATIAL_STEREO)
        spatial.input(buffer, offset, count, input);
       #elif defined(AMBVERB_STEREO_COMPATIBILITY)
        input.clear();
        const auto* left = buffer.getReadPointer(0, offset);
        const auto* right = buffer.getReadPointer(1, offset);
        auto* w = input.getWritePointer(0);
        auto* y = input.getWritePointer(1);
        for (int i = 0; i < count; ++i) {
            w[i] = (left[i] + right[i]) * invSqrtTwo;
            y[i] = (left[i] - right[i]) * invSqrtTwo;
        }
       #else
        for (int ch = 0; ch < channels; ++ch)
            input.copyFrom(ch, 0, buffer, ch, offset, count);
       #endif
    }

    void writeOutput(juce::AudioBuffer<float>& buffer, int offset, int count,
                     [[maybe_unused]] std::array<float, 3>& activity) noexcept
    {
       #if defined(AMBVERB_SPATIAL_STEREO)
        const int oldDelay = active->onset - DirectLead;
        const int newDelay = fading ? replacement->onset - DirectLead : oldDelay;
        const float peak = spatial.output(buffer, offset, count, active->output, gains.getReadPointer(0),
                                          oldDelay, newDelay, fading ? mixRamp.data() : nullptr);
        activity[0] = std::max(activity[0], peak);
       #elif defined(AMBVERB_STEREO_COMPATIBILITY)
        const auto* w = active->output.getReadPointer(0);
        const auto* y = active->output.getReadPointer(1);
        auto* left = buffer.getWritePointer(0, offset);
        auto* right = buffer.getWritePointer(1, offset);
        for (int i = 0; i < count; ++i) {
            left[i] = (w[i] + y[i]) * invSqrtTwo;
            right[i] = (w[i] - y[i]) * invSqrtTwo;
        }
       #else
        for (int ch = 0; ch < channels; ++ch)
            buffer.copyFrom(ch, offset, active->output, ch, 0, count);
       #endif
    }

    static constexpr float invSqrtTwo = 0.7071067811865475f;
    AmbVerbAudioProcessor& processor;
    const int processingOrder, channels;
    const double sampleRate;
   #if defined(AMBVERB_SPATIAL_STEREO)
    ambverb::spatial::SpatialStereo spatial { processor.getParameterState(), sampleRate };
   #endif
    const int workers, fadeLength, inputFade;
    juce::AudioBuffer<float> input, splitBuffer, gains;
    std::array<float, MaxChunkSize> inputRamp {}, mixRamp {}, tailRamp {};
    std::array<juce::SmoothedValue<float>, 3> levels;

    RoomSettings previousRequest {};
    int samplesSinceEdit = 0;
    std::atomic<unsigned> editCount { 0 };
    unsigned pendingRevision = 0; // protected by exchangeLock
    RoomSettings lastBuilt;
    std::unique_ptr<ReverbEngine> active, replacement;
    int transitionPosition = 0;
    bool fading = false;

    juce::SpinLock exchangeLock;
    std::atomic<bool> ready { false };
    std::unique_ptr<ReverbEngine> pending, retired;
};

AmbVerbAudioProcessor::AmbVerbAudioProcessor()
#ifndef JucePlugin_PreferredChannelConfigurations
    : AudioProcessor(BusesProperties()
                     #if !JucePlugin_IsMidiEffect
                      #if !JucePlugin_IsSynth
                       #if defined(AMBVERB_STEREO_COMPATIBILITY) || defined(AMBVERB_SPATIAL_STEREO)
                     .withInput("Input", juce::AudioChannelSet::stereo(), true)
                       #else
                     .withInput("Input", juce::AudioChannelSet::ambisonic(DefaultAmbisonicsOrder), true)
                       #endif
                      #endif
                      #if defined(AMBVERB_STEREO_COMPATIBILITY) || defined(AMBVERB_SPATIAL_STEREO)
                     .withOutput("Output", juce::AudioChannelSet::stereo(), true)
                      #else
                     .withOutput("Output", juce::AudioChannelSet::ambisonic(DefaultAmbisonicsOrder), true)
                      #endif
                     #endif
                     ),
      parameterState(*this, nullptr, "AmbVerbParameters", createParameterLayout())
#else
    : parameterState(*this, nullptr, "AmbVerbParameters", createParameterLayout())
#endif
{
    earlyRefVolumeParameter = parameterState.getRawParameterValue(ParameterIDs::earlyRefVolume);
    fdnVolumeParameter = parameterState.getRawParameterValue(ParameterIDs::fdnVolume);
    reverbVolumeParameter = parameterState.getRawParameterValue(ParameterIDs::reverbVolume);
    distanceParameter = parameterState.getRawParameterValue(ParameterIDs::distance);
    roomSizeParameter = parameterState.getRawParameterValue(ParameterIDs::roomSize);
    fdnT60Parameter = parameterState.getRawParameterValue(ParameterIDs::fdnT60);
    fdnT60RatioParameter = parameterState.getRawParameterValue(ParameterIDs::fdnT60Ratio);

    jassert(earlyRefVolumeParameter != nullptr
            && fdnVolumeParameter != nullptr
            && reverbVolumeParameter != nullptr
            && distanceParameter != nullptr
            && roomSizeParameter != nullptr
            && fdnT60Parameter != nullptr
            && fdnT60RatioParameter != nullptr);

    for (auto& peak : peaks)
        peak.store(0.0f);
    for (auto& peak : pathPeaks)
        peak.store(0.0f);
}

AmbVerbAudioProcessor::~AmbVerbAudioProcessor() = default;

juce::AudioProcessorValueTreeState::ParameterLayout AmbVerbAudioProcessor::createParameterLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { ParameterIDs::earlyRefVolume, parameterVersion },
        "Early Reflections Volume",
        juce::NormalisableRange<float> { 0.0f, 1.0f },
        0.7f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { ParameterIDs::fdnVolume, parameterVersion },
        "Late Reverb Volume",
        juce::NormalisableRange<float> { 0.0f, 1.0f },
        0.7f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { ParameterIDs::reverbVolume, parameterVersion },
        "ER/LR Volume",
        juce::NormalisableRange<float> { 0.0f, 1.0f },
        1.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { ParameterIDs::distance, parameterVersion },
        "Distance",
        juce::NormalisableRange<float> { 0.0f, 1.0f },
        0.1f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { ParameterIDs::roomSize, parameterVersion },
        "Room Size",
        juce::NormalisableRange<float> { static_cast<float>(MinRoomsize),
                                         static_cast<float>(MaxRoomsize),
                                         1.0f },
        static_cast<float>(MinRoomsize)));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { ParameterIDs::fdnT60, parameterVersion },
        "T60 (0 Hz)",
        juce::NormalisableRange<float> { 0.05f, 10.0f, 0.01f },
        2.0f));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { ParameterIDs::fdnT60Ratio, parameterVersion },
        "T60 Ratio",
        juce::NormalisableRange<float> { 0.01f, 1.0f, 0.001f },
        0.25f));

   #if defined(AMBVERB_SPATIAL_STEREO)
    ambverb::spatial::addParameters(layout);
   #endif
    return layout;
}

const juce::String AmbVerbAudioProcessor::getName() const { return JucePlugin_Name; }

bool AmbVerbAudioProcessor::acceptsMidi() const
{
   #if JucePlugin_WantsMidiInput
    return true;
   #else
    return false;
   #endif
}

bool AmbVerbAudioProcessor::producesMidi() const
{
   #if JucePlugin_ProducesMidiOutput
    return true;
   #else
    return false;
   #endif
}

bool AmbVerbAudioProcessor::isMidiEffect() const
{
   #if JucePlugin_IsMidiEffect
    return true;
   #else
    return false;
   #endif
}

double AmbVerbAudioProcessor::getTailLengthSeconds() const { return 10.5; }

int AmbVerbAudioProcessor::getNumPrograms() { return 1; }
int AmbVerbAudioProcessor::getCurrentProgram() { return 0; }
void AmbVerbAudioProcessor::setCurrentProgram(int index) { juce::ignoreUnused(index); }
const juce::String AmbVerbAudioProcessor::getProgramName(int index)
{
    juce::ignoreUnused(index);
    return {};
}
void AmbVerbAudioProcessor::changeProgramName(int index, const juce::String& newName)
{
    juce::ignoreUnused(index, newName);
}

void AmbVerbAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    releaseResources();
    if (!(sampleRate >= 8000.0 && sampleRate <= 96000.0) || samplesPerBlock <= 0)
        return;

   #if defined(AMBVERB_SPATIAL_STEREO)
    constexpr int order = 7;
   #elif defined(AMBVERB_STEREO_COMPATIBILITY)
    const int order = ReferenceOrder;
   #else
    const int order = getChannelLayoutOfBus(true, 0).getAmbisonicOrder();
    if (order < MinAmbisonicsOrder || order > MaxAmbisonicsOrder)
        return;
   #endif
    renderer = std::make_unique<Renderer>(*this, order, sampleRate);
    displayOrder.store(order);
    displayRate.store(sampleRate);
}

void AmbVerbAudioProcessor::releaseResources()
{
    renderer.reset();
    displayRate.store(0.0);
    changingRoom.store(false);
    for (auto& peak : peaks)
        peak.store(0.0f);
    for (auto& peak : pathPeaks)
        peak.store(0.0f);
}

void AmbVerbAudioProcessor::reset()
{
    if (renderer)
        renderer->reset();
    for (auto& peak : peaks)
        peak.store(0.0f);
    for (auto& peak : pathPeaks)
        peak.store(0.0f);
}

#ifndef JucePlugin_PreferredChannelConfigurations
bool AmbVerbAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
   #if JucePlugin_IsMidiEffect
    juce::ignoreUnused(layouts);
    return true;
   #else
    if (layouts.inputBuses.size() != 1 || layouts.outputBuses.size() != 1)
        return false;
    #if defined(AMBVERB_STEREO_COMPATIBILITY) || defined(AMBVERB_SPATIAL_STEREO)
    return layouts.getMainInputChannelSet() == juce::AudioChannelSet::stereo()
        && layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
    #else
    const auto& input = layouts.getMainInputChannelSet();
    const int order = input.getAmbisonicOrder();
    return order >= MinAmbisonicsOrder && order <= MaxAmbisonicsOrder
        && input == layouts.getMainOutputChannelSet();
    #endif
   #endif
}
#endif

float AmbVerbAudioProcessor::parameterToGain(float value) noexcept
{
    value = juce::jlimit(0.0f, 1.0f, value);
    return value == 0.0f ? 0.0f : 0.01f * std::exp(4.605170f * value);
}

float AmbVerbAudioProcessor::distanceToGain(float value) noexcept
{
    value = juce::jlimit(0.0f, 1.0f, value);
    return value == 1.0f ? 0.0f : 0.01f * std::exp(4.605170f * (1.0f - value));
}

std::array<float, 3> AmbVerbAudioProcessor::mixGains(float distance, float early, float late, float reverb) noexcept
{
    const float wet = parameterToGain(reverb);
    return { distanceToGain(distance), wet * parameterToGain(early), wet * parameterToGain(late) };
}

void AmbVerbAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer,
                                         juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    juce::ScopedNoDenormals noDenormals;

    const int samples = buffer.getNumSamples();
    if (samples == 0)
        return;

   #if defined(AMBVERB_STEREO_COMPATIBILITY) || defined(AMBVERB_SPATIAL_STEREO)
    constexpr int expectedChannels = 2;
   #else
    const int expectedChannels = channelCountForOrder(displayOrder.load(std::memory_order_relaxed));
   #endif
    if (!renderer || buffer.getNumChannels() != expectedChannels) {
        buffer.clear();
        return;
    }
    renderer->process(buffer);

    for (int i = 0; i < expectedChannels; ++i) {
        const float value = buffer.getMagnitude(i, 0, samples);
        auto& peak = peaks[static_cast<size_t>(i)];
        if (value > peak.load(std::memory_order_relaxed))
            peak.store(value, std::memory_order_relaxed);
    }
}

void AmbVerbAudioProcessor::enablePathMeter(bool enable) noexcept
{
    if (enable) {
        takePathPeaks();
        meterUsers.fetch_add(1, std::memory_order_relaxed);
    } else {
        meterUsers.fetch_sub(1, std::memory_order_relaxed);
    }
}

std::array<float, 3> AmbVerbAudioProcessor::takePathPeaks() noexcept
{
    std::array<float, 3> result {};
    for (size_t i = 0; i < result.size(); ++i)
        result[i] = pathPeaks[i].exchange(0.0f, std::memory_order_relaxed);
    return result;
}

float AmbVerbAudioProcessor::takePeak(int index) noexcept
{
    return juce::isPositiveAndBelow(index, static_cast<int>(peaks.size()))
        ? peaks[static_cast<size_t>(index)].exchange(0.0f, std::memory_order_relaxed)
        : 0.0f;
}

bool AmbVerbAudioProcessor::hasEditor() const { return true; }

juce::AudioProcessorEditor* AmbVerbAudioProcessor::createEditor()
{
    return new AmbVerbAudioProcessorEditor(*this);
}

void AmbVerbAudioProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    if (auto xml = parameterState.copyState().createXml())
        copyXmlToBinary(*xml, destData);
}

void AmbVerbAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary(data, sizeInBytes)) {
        if (xml->hasTagName("ParamAmbverb")) {
            const auto restoreLegacyParameter = [this, &xml](const char* parameterID) {
                if (auto* parameter = parameterState.getParameter(parameterID)) {
                    const float currentValue = parameter->convertFrom0to1(parameter->getValue());
                    const float restoredValue = static_cast<float>(
                        xml->getDoubleAttribute(parameterID, currentValue));
                    parameter->setValueNotifyingHost(parameter->convertTo0to1(restoredValue));
                }
            };

            for (auto* parameterID : { ParameterIDs::earlyRefVolume,
                                       ParameterIDs::fdnVolume,
                                       ParameterIDs::reverbVolume,
                                       ParameterIDs::distance,
                                       ParameterIDs::roomSize,
                                       ParameterIDs::fdnT60,
                                       ParameterIDs::fdnT60Ratio })
                restoreLegacyParameter(parameterID);

            return;
        }

        const auto state = juce::ValueTree::fromXml(*xml);

        if (state.isValid() && state.hasType(parameterState.state.getType())) {
            parameterState.replaceState(state);
        }
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new AmbVerbAudioProcessor();
}
