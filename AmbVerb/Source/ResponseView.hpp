#pragma once

#include "ResponsePlot.hpp"
#include "RoomField.hpp"

namespace ambverb::ui
{
class ResponseView final : public juce::Component
{
public:
    explicit ResponseView(juce::AudioProcessorValueTreeState& params) : parameters(params)
    {
        setComponentID("roomResponse");
        setTitle("Room and time response");
        setDescription("Drag the low or high decay marker. Drag on the time scale to trace the room silently.");
        addAndMakeVisible(plotLayer);
        plotLayer.setBounds(split + 1, 45, 626, 223);
        plotLayer.setBufferedToImage(true);
        plotLayer.setInterceptsMouseClicks(false, false);
        const auto button = [this](juce::TextButton& b, const char* id, const char* tip, int x, int w) {
            addAndMakeVisible(b);
            b.setComponentID(id);
            b.setTooltip(tip);
            b.setBounds(x, 12, w, 31);
            b.setMouseCursor(juce::MouseCursor::PointingHandCursor);
        };
        button(trace, "traceRoom", "Follow a silent impulse on the expanded time scale. Click again to stop.", 228, 87);
        button(decay, "decayView", "Mix gains and T60 targets. Drag the circle for decay or the diamond for HF ratio.", 355, 80);
        button(impulse, "impulseView", "Measure a separate impulse through the same filters and network. No audio is played.", 438, 91);
        trace.onClick = [this] { toggleTrace(); };
        decay.onClick = [this] { selectMode(false); };
        impulse.onClick = [this] { selectMode(true); };
        decay.setToggleState(true, juce::dontSendNotification);
    }

    ~ResponseView() override { endGesture(); }

    void update(const ProbeRoom& settings, std::array<float, 3> gains, bool previewRate)
    {
        preview = previewRate;
        if (response.set(settings, gains)) {
            probe.cancel();
            ready = requested = failed = false;
            lastChange = now();
        }
        refreshPlot();
    }

    bool isImpulseReady() const noexcept { return impulseMode && ready; }

    void tick(float peak, int control, const std::array<float, 3>& signals = {})
    {
        const double current = now();
        if (control != hoverControl) {
            hoverControl = control;
            refreshPlot();
        }
        if (impulseMode && !ready && !failed) {
            if (!requested && current - lastChange >= 130.0) {
                requested = probe.request(response.settings);
                failed = !requested;
                if (failed)
                    repaint();
            }
            if (requested && probe.take(tail)) {
                ready = true;
                refreshPlot();
            }
        }
        if (playing) {
            cursorTime = response.traceTime((current - started) * 0.001);
            if (cursorTime < 0.0)
                stopTrace();
            else
                repaint();
        }
        bool active = false;
        for (size_t i = 0; i < signals.size(); ++i) {
            const auto db = juce::Decibels::gainToDecibels(signals[i], -72.0f);
            const auto value = std::max(activity[i] * 0.85f, juce::jlimit(0.0f, 1.0f, 1.0f + db / 72.0f));
            active = active || value > 0.01f || activity[i] > 0.01f;
            activity[i] = value > 0.01f ? value : 0.0f;
        }
        if (active && !playing && !scrubbing)
            repaint(1, 44, split - 2, 224);
        const float pulse = juce::jlimit(0.0f, 1.0f, std::sqrt(peak));
        if (std::abs(pulse - output) > 0.015f || (pulse <= 0.0f && output > 0.0f)) {
            output = pulse;
            if (!playing && !scrubbing)
                repaint(197, 126, 91, 92);
        }
    }

    void paint(juce::Graphics& g) override
    {
        const int focus = currentFocus();
        const auto area = getLocalBounds().toFloat().reduced(0.5f);
        juce::Path clip;
        clip.addRoundedRectangle(area, 12.0f);
        g.reduceClipRegion(clip);
        g.setGradientFill({ juce::Colour(0xff111d2a), 80.0f, 0.0f, juce::Colour(0xff090e17), 803.0f, 318.0f, false });
        g.fillAll();

        if (g.getClipBounds().getX() < split) {
            juce::Graphics::ScopedSaveState save(g);
            g.reduceClipRegion(0, 0, split, 268);
            text(g, "Room field", ink, 19.0f, { 20, 10, 170, 35 }, juce::Justification::centredLeft, true);
            RoomField(response.settings.room.size).draw(g, response, playing || scrubbing ? cursorTime : -1.0,
                                                       focus, playing || scrubbing ? 0.0f : output, activity);
        }

        if (g.getClipBounds().getRight() > split && g.getClipBounds().getY() < 45)
            drawTitle(g);
        if (g.getClipBounds().getBottom() > 266)
            drawReadout(g, focus);

        g.setColour(border);
        g.drawVerticalLine(split, 0.0f, area.getBottom());
        g.drawHorizontalLine(268, 0.0f, area.getRight());
        g.drawRoundedRectangle(area, 12.0f, 1.2f);
    }

    void paintOverChildren(juce::Graphics& g) override
    {
        if (cursorTime >= 0.0 && gesture == nullptr && hoverHandle < 0 && g.getClipBounds().getRight() > split)
            drawCursor(g);
    }

    void mouseMove(const juce::MouseEvent& e) override
    {
        if (playing)
            return;
        const int previous = hoverHandle;
        hoverHandle = hit(e.position);
        const bool inside = ResponsePlot::contains(e.position);
        cursorTime = inside && hoverHandle < 0 ? ResponsePlot::timeAt(e.position.x) : -1.0;
        setMouseCursor(hoverHandle >= 0 ? juce::MouseCursor::LeftRightResizeCursor
            : inside ? juce::MouseCursor::CrosshairCursor
            : inRoom(e.position) ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
        if (previous != hoverHandle)
            refreshPlot();
        else
            repaint(split, 46, getWidth() - split, getHeight() - 46);
    }

    void mouseExit(const juce::MouseEvent&) override
    {
        if (!playing && !scrubbing && gesture == nullptr) {
            hoverHandle = -1;
            cursorTime = -1.0;
            refreshPlot();
        }
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            return;
        const auto handle = hit(e.position);
        if (inRoom(e.position) && (playing || handle != roomIndex)) {
            toggleTrace();
            return;
        }
        stopTrace();
        if (handle >= 0) {
            const auto* id = handle == roomIndex ? ParameterIDs::roomSize
                : handle == decayIndex ? ParameterIDs::fdnT60 : ParameterIDs::fdnT60Ratio;
            gesture = parameters.getParameter(id);
            if (gesture != nullptr) {
                dragging = handle;
                dragOffset = (handle == roomIndex ? RoomField(response.settings.room.size).handle().x
                                                  : graph(-1).handle(handle).x) - e.position.x;
                gesture->beginChangeGesture();
            }
        } else if (ResponsePlot::contains(e.position)) {
            scrubbing = true;
            cursorTime = ResponsePlot::timeAt(e.position.x);
        }
        refreshPlot();
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (gesture != nullptr) {
            const float x = e.position.x + dragOffset;
            const auto value = [&] {
                if (dragging == roomIndex) {
                    const auto min = RoomField(MinRoomsize).handle().x, max = RoomField(MaxRoomsize).handle().x;
                    return MinRoomsize + (x - min) * (MaxRoomsize - MinRoomsize) / (max - min);
                }
                const double t = ResponsePlot::timeAt(x) - response.full();
                return static_cast<float>(dragging == decayIndex ? t : t / response.low());
            };
            const auto& range = gesture->getNormalisableRange();
            gesture->setValueNotifyingHost(gesture->convertTo0to1(juce::jlimit(range.start, range.end, value())));
        } else if (scrubbing) {
            cursorTime = ResponsePlot::timeAt(e.position.x);
            repaint();
        }
    }

    void mouseUp(const juce::MouseEvent& e) override
    {
        endGesture();
        scrubbing = false;
        refreshPlot();
        mouseMove(e);
    }

private:
    static constexpr int split = 336;
    static double now() { return juce::Time::getMillisecondCounterHiRes(); }
    static bool inRoom(juce::Point<float> p) { return p.x < split && p.y > 44.0f && p.y < 268.0f; }

    int currentFocus() const noexcept
    {
        return gesture != nullptr ? dragging : hoverHandle >= 0 ? hoverHandle : hoverControl;
    }

    ResponsePlot graph(int focus) const { return { response, tail, focus, impulseMode, ready }; }

    int hit(juce::Point<float> p) const
    {
        if (RoomField(response.settings.room.size).handle().getDistanceFrom(p) <= 12.0f)
            return roomIndex;
        return graph(-1).hit(p);
    }

    // Keep the high-DPI plot while the playhead, meters and room move.
    struct PlotLayer final : juce::Component
    {
        explicit PlotLayer(ResponseView& v) : view(v) {}
        void paint(juce::Graphics& g) override
        {
            g.setOrigin(-getX(), -getY());
            view.graph(view.currentFocus()).draw(g);
        }
        ResponseView& view;
    };

    void refreshPlot()
    {
        plotLayer.repaint();
        repaint();
    }

    void endGesture()
    {
        if (gesture != nullptr)
            gesture->endChangeGesture();
        gesture = nullptr;
        dragging = -1;
    }

    void selectMode(bool measured)
    {
        if (impulseMode == measured)
            return;
        impulseMode = measured;
        if (!impulseMode && !ready) {
            probe.cancel();
            requested = failed = false;
        }
        decay.setToggleState(!measured, juce::dontSendNotification);
        impulse.setToggleState(measured, juce::dontSendNotification);
        refreshPlot();
    }

    void toggleTrace()
    {
        if (playing) {
            stopTrace();
        } else {
            playing = true;
            started = now();
            cursorTime = 0.0;
            hoverHandle = -1;
            trace.setButtonText("Stop");
            trace.setToggleState(true, juce::dontSendNotification);
            refreshPlot();
        }
    }

    void stopTrace()
    {
        playing = false;
        cursorTime = -1.0;
        trace.setButtonText("Trace");
        trace.setToggleState(false, juce::dontSendNotification);
        refreshPlot();
    }

    void drawTitle(juce::Graphics& g) const
    {
        if (impulseMode) {
           #if defined(AMBVERB_STEREO_COMPATIBILITY)
            const juce::String label("Left impulse     /     Peak across L and R");
           #else
            const juce::String label("W + Y impulse     /     Peak across ACN outputs");
           #endif
            text(g, failed ? juce::String("Tail measurement unavailable")
                           : ready ? label : juce::String("Calculating tail..."),
                 failed ? gold : secondary, 15.0f, { 539, 12, 401, 31 }, juce::Justification::centredRight);
            return;
        }
        text(g, "T60", secondary, 14.0f, { 598, 12, 40, 31 }, juce::Justification::centredRight, true);
        for (int i = 0; i < 2; ++i) {
            const auto c = i == 0 ? mint : iris;
            const int x = 670 + 143 * i;
            ResponsePlot::marker(g, { static_cast<float>(x), 27.5f }, c, i == 0 ? 4.5f : 5.5f, i == 1);
            text(g, i == 0 ? "Low" : "High", secondary, 15.0f, { x + 12, 12, 35, 31 });
            text(g, timeText(i == 0 ? response.low() : response.high()), c, 16.0f,
                 { x + 51, 12, 79, 31 }, juce::Justification::centredLeft, true);
        }
    }

    void drawCursor(juce::Graphics& g) const
    {
        const float x = ResponsePlot::xAt(cursorTime);
        g.setColour(ink.withAlpha(0.12f));
        g.fillRect(x - 3.0f, static_cast<float>(ResponsePlot::top), 6.0f,
                   static_cast<float>(ResponsePlot::floor - ResponsePlot::top));
        g.setColour(ink.withAlpha(0.86f));
        g.drawLine(x, ResponsePlot::top, x, ResponsePlot::floor, 1.1f);
        if (!impulseMode && cursorTime >= response.wet() && response.gains[2] > 0.0f) {
            for (int i = 0; i < 2; ++i) {
                const auto db = response.tailDb(cursorTime, i == 0 ? response.low() : response.high());
                if (db > -ResponsePlot::depth)
                    ResponsePlot::marker(g, { x, ResponsePlot::yAt(db) }, i == 0 ? mint : iris, 4.0f, i != 0);
            }
        }
    }

    juce::String traceCaption() const
    {
        const auto& gains = response.gains;
        if (cursorTime < response.direct())
            return gains[0] > 0.0f ? "The direct signal travels first." : "Wet only. Waiting for the reverb window.";
        if (cursorTime < response.wet())
            return gains[0] > 0.0f ? "Direct arrival     " + levelText(gains[0]) + "     /     "
                + timeText(response.wet() - response.direct()) + " before the reverb window." : "Wet only";
        if (cursorTime < response.full()) {
            if (gains[1] <= 0.0f)
                return "Reflections muted. The diffuse tail fades in.";
            if (gains[2] <= 0.0f)
                return "Directional reflections only. The late path is muted.";
            return "Early reflections overlap the rising diffuse tail.";
        }
        if (gains[2] <= 0.0f)
            return "Early reflections only";
        if (impulseMode)
            return {};
        const auto elapsed = cursorTime - response.full();
        if (std::abs(elapsed - response.low()) < 0.00001)
            return (response.settings.room.ratio >= 1.0f ? "Both targets" : "Low target")
                + juce::String("     /     60 dB down after ") + timeText(response.low());
        if (std::abs(elapsed - response.high()) < 0.00001)
            return "High target     /     60 dB down after " + timeText(response.high());
        if (elapsed < response.high() * 0.1)
            return "The W channel feeds " + juce::String(response.settings.lines()) + " mixed delay lines.";
        return {};
    }

    void drawReadout(juce::Graphics& g, int focus) const
    {
        const int y = 269;
        const auto centreLeft = juce::Justification::centredLeft;
        const auto& gains = response.gains;
        const auto right = [&](const juce::String& s, juce::Colour c) {
            text(g, s, c, 15.5f, { 356, y, 589, 48 });
        };
        if (preview) {
            text(g, "Timing preview at 48 kHz", secondary, 15.0f, { 18, y, 300, 48 }, juce::Justification::centred);
        } else {
            text(g, "Direct", secondary, 14.5f, { 20, y, 52, 48 });
            text(g, timeText(response.direct()), ice, 15.5f, { 74, y, 84, 48 }, centreLeft, true);
            text(g, "Pre-delay", secondary, 14.5f, { 162, y, 75, 48 });
            text(g, timeText(response.wet()), ink, 15.5f, { 239, y, 92, 48 }, centreLeft, true);
        }

        if (cursorTime >= 0.0 && gesture == nullptr && hoverHandle < 0) {
            text(g, timeText(cursorTime), ink, 16.0f, { 356, y, 90, 48 }, centreLeft, true);
            if (playing) {
                const auto message = traceCaption();
                if (message.isNotEmpty()) {
                    text(g, message, ink, 15.0f, { 453, y, 494, 48 });
                    return;
                }
            }
            const auto bin = TimeAxis::bin(cursorTime);
            const auto reading = [&](const PathPeaks& peaks, bool stems) {
                const auto gain = gains[stems ? 1u : 2u];
                if (gain <= 0.0f)
                    return juce::String("Off");
                const float amplitude = *ResponsePlot::maximum(peaks, bin, stems) * gain;
                return amplitude < 0.00001f ? juce::String("< -100 dB") : levelText(amplitude);
            };
            if (cursorTime < response.wet()) {
                const auto direct = cursorTime >= response.direct() && gains[0] > 0.0f;
                text(g, direct ? "Direct arrival" : "Pre-delay", direct ? ice : secondary, 15.5f, { 454, y, 464, 48 });
            } else if (impulseMode) {
                text(g, "Early   " + reading(response.early, true), gold, 15.5f, { 454, y, 220, 48 });
                text(g, ready ? "Late   " + reading(tail, false) : "Late   ...", mint, 15.5f, { 684, y, 230, 48 });
            } else {
                const auto at = [&](double t) {
                    const float db = response.tailDb(cursorTime, t);
                    return gains[2] <= 0.0f ? juce::String("Off")
                        : db <= -100.0f ? juce::String("< -100 dB") : juce::String(db, 1) + " dB";
                };
                text(g, cursorTime < response.full() ? "Fade-in" : "Tail", secondary, 15.5f, { 454, y, 101, 48 });
                text(g, "Low   " + at(response.low()), mint, 15.5f, { 566, y, 183, 48 });
                text(g, "High   " + at(response.high()), iris, 15.5f, { 762, y, 190, 48 });
            }
            return;
        }
        if (focus == roomIndex) {
            right("Pre-delay   " + timeText(response.wet()) + "     /     Tail fade-in ends at "
                  + timeText(response.full()) + "     /     Base spacing   "
                  + timeText(reflectionSpacing(response.settings.room.size) / response.settings.rate), silver);
            return;
        }
        if (focus == decayIndex || focus == ratioIndex) {
            const auto time = focus == decayIndex ? response.low() : response.high();
            right((focus == decayIndex ? "Low" : "High") + juce::String(" target     -60 dB after ") + timeText(time)
                  + (gains[2] <= 0.0f ? "     /     Late reverb is muted" : "     /     Fade-in ends at " + timeText(response.full())),
                  focus == decayIndex ? mint : iris);
            return;
        }
        if (focus == distanceIndex) {
            right(gains[0] > 0.0f ? "Direct     " + levelText(gains[0]) + "     /     Distance changes its level only."
                                  : juce::String("Wet only     /     The direct path is muted."), ice);
            return;
        }
        if (focus == earlyIndex || focus == lateIndex) {
            const bool early = focus == earlyIndex;
            const auto branch = early ? ParameterIDs::earlyRefVolume : ParameterIDs::fdnVolume;
            const auto trim = parameters.getRawParameterValue(branch)->load();
            const auto reverb = parameters.getRawParameterValue(ParameterIDs::reverbVolume)->load();
            const auto path = early ? 1u : 2u;
            const auto name = early ? "Early     " : "Late     ";
            const auto label = [](float v) { return v > 0.0f ? juce::String((v - 1.0f) * 40.0f, 1) + " dB"
                                                             : juce::String("Off"); };
            right(name + label(trim) + "     +     Reverb level     " + label(reverb)
                + "     =     " + levelText(gains[path]), early ? gold : mint);
            return;
        }
        for (int i = 0; i < 3; ++i) {
            const int x = 361 + i * 199;
            const auto c = i == 0 ? ice : i == 1 ? gold : mint;
            const auto level = gains[static_cast<size_t>(i)];
            const auto name = i == 0 ? "Direct" : i == 1 ? "Early" : "Late";
            g.setColour(level > 0.0f ? c : secondary);
            const float dx = static_cast<float>(x);
            if (i == 0)
                g.drawLine(dx + 4.0f, 285.0f, dx + 4.0f, 301.0f, 2.4f);
            else if (i == 1) {
                for (float k : { 0.0f, 1.0f, 2.0f })
                    g.drawLine(dx + 4.0f * k, 286.0f + 3.0f * k, dx + 4.0f * k, 301.0f, 1.8f);
            } else {
                juce::Path tailIcon;
                tailIcon.startNewSubPath(dx - 2.0f, 286.0f);
                tailIcon.quadraticTo(dx + 1.5f, 298.0f, dx + 12.0f, 300.0f);
                g.strokePath(tailIcon, juce::PathStrokeType(2.0f));
            }
            text(g, name, secondary, 15.0f, { x + 23, y, 58, 48 });
            text(g, levelText(level), level > 0.0f ? c : secondary, 15.5f,
                 { x + 84, y, 93, 48 }, centreLeft, true);
        }
    }

    juce::AudioProcessorValueTreeState& parameters;
    RoomResponse response;
    TailProbe probe;
    PathPeaks tail {};
    PlotLayer plotLayer { *this };
    std::array<float, 3> activity {};
    juce::TextButton trace { "Trace" }, decay { "Decay" }, impulse { "Impulse" };
    juce::RangedAudioParameter* gesture = nullptr;
    double lastChange = 0.0, started = 0.0, cursorTime = -1.0;
    float output = 0.0f, dragOffset = 0.0f;
    int hoverControl = -1, hoverHandle = -1, dragging = -1;
    bool preview = true, playing = false, scrubbing = false, impulseMode = false;
    bool requested = false, ready = false, failed = false;
};
}
