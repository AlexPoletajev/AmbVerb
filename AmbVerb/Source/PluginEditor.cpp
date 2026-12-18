#include "PluginEditor.h"
#include "ResponseView.hpp"
#if defined(AMBVERB_SPATIAL_STEREO)
 #include "SpatialView.hpp"
#endif

#include <algorithm>
#include <array>
#include <cmath>

namespace
{
using namespace ambverb::ui;
#if defined(AMBVERB_SPATIAL_STEREO)
constexpr int extra = 96;
#else
constexpr int extra = 0;
#endif
constexpr int panelWidth = 1000, panelHeight = 640 + extra;
constexpr int headerHeight = 64, footerY = 574 + extra, dividerX = 439;

struct Control
{
    const char* id;
    const char* title;
    const char* help;
    juce::Colour colour;
};

const Control controls[] {
    { ParameterIDs::roomSize, "Room size", "Sets reflection spacing and the base delay in samples.", silver },
    { ParameterIDs::fdnT60, "Decay (T60)", "Time for low frequencies to decay by 60 dB.", mint },
    { ParameterIDs::fdnT60Ratio, "HF ratio", "High-frequency decay as a percentage of the low-frequency time.", iris },
    { ParameterIDs::distance, "Distance", "Attenuates direct sound. At 100% only reverb remains.", ice },
    { ParameterIDs::earlyRefVolume, "Early reflections", "Level of the directional reflections before the reverb level.", gold },
    { ParameterIDs::fdnVolume, "Late reverb", "Level of the diffuse tail before the reverb level.", mint },
    { ParameterIDs::reverbVolume, "Reverb level", "Controls both reverb paths. Direct sound is unchanged.", silver }
};

// Presets touch only the three room controls. The mix stays where the user left it.
struct Room
{
    const char* name;
    std::array<float, 3> parameters;
};

constexpr Room rooms[] {
    { "Studio",        { 1000.0f, 2.00f, 0.250f } },
    { "Short chamber", { 1050.0f, 0.55f, 0.480f } },
    { "Wood room",     { 1240.0f, 1.15f, 0.320f } },
    { "Bright hall",   { 1580.0f, 2.60f, 0.720f } },
    { "Stone vault",   { 1820.0f, 4.20f, 0.450f } },
    { "Dark wash",     { 2000.0f, 7.50f, 0.120f } }
};
constexpr int roomCount = static_cast<int>(std::size(rooms));

juce::String displayValue(int index, double v)
{
    switch (index) {
        case roomIndex: return juce::String(juce::roundToInt(v)) + " smp";
        case decayIndex: return juce::String(v, 2) + " s";
        case ratioIndex:
        case distanceIndex: return juce::String(v * 100.0, 1) + " %";
        default: {
            const double db = std::round((v - 1.0) * 400.0) / 10.0;
            return v <= 0.0 ? "-inf dB" : db >= 0.0 ? "0.0 dB" : juce::String(db, 1) + " dB";
        }
    }
}

double parseValue(int index, const juce::String& value, double previous)
{
    const auto input = value.trim().replaceCharacter(',', '.').toLowerCase();
    if (index > distanceIndex && (input == "-inf" || input == "-inf db" || input == "mute"))
        return 0.0;

    const auto number = input.initialSectionContainingOnly("-+0123456789.");
    const auto unit = input.substring(number.length()).trim();
    if (!number.containsAnyOf("0123456789") || number.substring(1).containsAnyOf("-+")
        || number.fromFirstOccurrenceOf(".", false, false).containsChar('.'))
        return previous;
    const double v = number.getDoubleValue();
    if (!std::isfinite(v))
        return previous;

    switch (index) {
        case roomIndex: return unit.isEmpty() || unit == "smp" ? v : previous;
        case decayIndex:
            if (unit == "ms")
                return v * 0.001;
            return unit.isEmpty() || unit == "s" ? v : previous;
        case ratioIndex:
        case distanceIndex: return unit.isEmpty() || unit == "%" ? v * 0.01 : previous;
        default: return unit.isEmpty() || unit == "db" ? 1.0 + v / 40.0 : previous;
    }
}

class ParameterSlider final : public juce::Slider
{
public:
    bool hitTest(int x, int y) override
    {
        // Leave the caption above a fader inert, while retaining its number box.
        return isRotary() || y >= 27 || x >= getWidth() - 89;
    }
};

void drawLogo(juce::Graphics& g)
{
    juce::Graphics::ScopedSaveState save(g);
    g.addTransform(juce::AffineTransform::translation(-9.0f, -4.0f));
    g.setColour(mint);
    for (int i = 0; i < 6; ++i) {
        juce::Path orbit;
        orbit.addEllipse(40.0f, 16.0f, 16.0f, 40.0f);
        g.strokePath(orbit, juce::PathStrokeType(1.45f),
                     juce::AffineTransform::rotation(juce::MathConstants<float>::pi
                                                     * static_cast<float>(i) / 6.0f, 48.0f, 36.0f));
    }
    g.fillEllipse(45.0f, 33.0f, 6.0f, 6.0f);
    text(g, "AmbVerb", ink, 30.0f, { 80, 14, 180, 44 }, juce::Justification::centredLeft, true);
}
}

class AmbVerbAudioProcessorEditor::Panel final : public juce::Component, private juce::Timer
{
public:
    explicit Panel(AmbVerbAudioProcessor& owner) : audio(owner), view(owner.getParameterState())
    {
        setLookAndFeel(&skin);
        setOpaque(true);
        setSize(panelWidth, panelHeight);
        addAndMakeVisible(view);
        view.setBounds(18, headerHeight + extra/2, 964, 318);
       #if defined(AMBVERB_SPATIAL_STEREO)
        addAndMakeVisible(stage);
        stage.setBounds(18, headerHeight, 964, 318 + extra);
        addAndMakeVisible(sceneTab);
        addAndMakeVisible(responseTab);
        sceneTab.setBounds(779, 13, 94, 38);
        responseTab.setBounds(878, 13, 104, 38);
        sceneTab.setComponentID("sceneTab");
        responseTab.setComponentID("responseTab");
        sceneTab.onClick = [this] { showScene(true); };
        responseTab.onClick = [this] { showScene(false); };
        showScene(true);
       #endif
        for (int i = 0; i < static_cast<int>(std::size(controls)); ++i) {
            const auto& definition = controls[i];
            auto& slider = sliders[static_cast<size_t>(i)];
            addAndMakeVisible(slider);
            slider.setName(definition.title);
            slider.setTitle(definition.title);
            slider.setTooltip(juce::String(definition.help) + " Double-click to reset.");
            slider.setComponentID(definition.id);
            slider.setWantsKeyboardFocus(true);
            slider.setColour(juce::Slider::trackColourId, definition.colour);
            slider.setColour(juce::Slider::rotarySliderFillColourId, definition.colour);
            if (i < distanceIndex) {
                slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
                slider.setRotaryParameters(juce::degreesToRadians(215.0f),
                                           juce::degreesToRadians(505.0f), true);
                slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 116, 27);
                slider.setBounds(17 + 139 * i, 420 + extra, 139, 137);
            } else {
                slider.setSliderStyle(juce::Slider::LinearHorizontal);
                slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 89, 27);
                const int mix = i - distanceIndex;
                slider.setBounds(462 + 270 * (mix % 2), 401 + extra + 84 * (mix / 2), 244, 67);
            }
            attachments.add(new Attachment(audio.getParameterState(), definition.id, slider));
            slider.textFromValueFunction = [i](double v) { return displayValue(i, v); };
            slider.valueFromTextFunction = [&slider, i](const juce::String& s) {
                return parseValue(i, s, slider.getValue());
            };
            slider.updateText();
            slider.onValueChange = [this] { syncControls(); };
        }

        for (int i = 0; i < roomCount; ++i)
            preset.addItem(rooms[i].name, i + 1);
        preset.setTextWhenNothingSelected("Custom room");
        preset.setTitle("Room preset");
        preset.setTooltip("Change room size, decay and HF ratio. Mix levels stay unchanged.");
        preset.setComponentID("roomPreset");
        preset.setBounds(390, 13, 220, 38);
        preset.onChange = [this] { applyRoom(preset.getSelectedItemIndex()); };
        addAndMakeVisible(preset);

        for (auto* button : { &back, &forward, &wet }) {
            addAndMakeVisible(button);
            button->setMouseCursor(juce::MouseCursor::PointingHandCursor);
        }
        back.setBounds(348, 13, 38, 38);
        forward.setBounds(614, 13, 38, 38);
        back.setComponentID("previousRoom");
        forward.setComponentID("nextRoom");
        back.setTitle("Previous room");
        forward.setTitle("Next room");
        back.setTooltip("Previous room");
        forward.setTooltip("Next room");
        back.onClick = [this] {
            const int i = preset.getSelectedItemIndex();
            applyRoom(i <= 0 ? roomCount - 1 : i - 1);
        };
        forward.onClick = [this] { applyRoom((preset.getSelectedItemIndex() + 1) % roomCount); };

        wet.setComponentID("wetOnly");
        wet.setBounds(539, 401 + extra, 71, 27);
        wet.setTooltip("Mute the direct path for use on a send. Click again to restore distance.");
        wet.onClick = [this] { setParameter(distanceIndex, wet.getToggleState() ? dryDistance : 1.0f); };

        syncControls();
        audio.enablePathMeter(true);
        updateMeters();
        startTimerHz(30);
    }

    ~Panel() override
    {
        stopTimer();
        audio.enablePathMeter(false);
        setLookAndFeel(nullptr);
    }

    void paint(juce::Graphics& g) override
    {
        using namespace ambverb::ui;
        g.fillAll(background);
        g.setColour(surface);
        g.fillRect(0, 390 + extra, panelWidth, footerY - (390 + extra));
        g.setColour(border);
        g.drawHorizontalLine(footerY, 0.0f, panelWidth);
        g.drawVerticalLine(dividerX, 405.0f + extra, 558.0f + extra);

        if (g.getClipBounds().getY() < headerHeight) {
            drawLogo(g);
           #if defined(AMBVERB_SPATIAL_STEREO)
            text(g, "Spatial Stereo", mint, 18, { 198, 14, 147, 36 }, juce::Justification::centredLeft, true);
            text(g, changing ? "Blending..." : "7th / 64 ch", changing ? gold : secondary, 16,
                 { 656, 14, 118, 36 }, juce::Justification::centred, true);
           #else
           #if defined(AMBVERB_STEREO_COMPATIBILITY)
            const juce::String format("Stereo I/O");
            const juce::String detail("3rd order core");
           #else
            const juce::String suffix = order == 1 ? "st" : order == 2 ? "nd" : order == 3 ? "rd" : "th";
            const auto format = juce::String(order) + suffix + " order  /  "
                              + juce::String(channelCountForOrder(order)) + " ch";
            const juce::String detail("ACN / SN3D");
           #endif
            text(g, format, mint, 17.0f, { 670, 14, 162, 36 }, juce::Justification::centredRight, true);
            g.setColour(border);
            g.drawVerticalLine(851, 22.0f, 42.0f);
            text(g, changing ? "Blending..." : detail, changing ? gold : secondary, 15.0f,
                 { 871, 14, 111, 36 });
           #endif
        }

       #if defined(AMBVERB_SPATIAL_STEREO)
        if (view.isVisible()) {
            text(g, "Room response", mint, 17, { 30, 66, 300, 41 }, juce::Justification::centredLeft, true);
            text(g, "Reference timing before source travel and microphone spacing", secondary, 15,
                 { 350, 66, 620, 41 }, juce::Justification::centredRight);
            text(g, "Use Scene to place your sources and aim the microphones.", secondary, 15,
                 { 20, 433, 960, 42 }, juce::Justification::centred);
        }
       #endif
        if (g.getClipBounds().intersects(juce::Rectangle<int> { 0, 390 + extra, panelWidth, footerY - (390 + extra) })) {
            for (int i = 0; i < distanceIndex; ++i)
                text(g, controls[i].title, ink, 16.5f, { 17 + 139 * i, 396 + extra, 139, 25 },
                     juce::Justification::centred, true);

            for (int i = distanceIndex; i < static_cast<int>(std::size(controls)); ++i) {
                const auto& slider = sliders[static_cast<size_t>(i)];
                text(g, controls[i].title, ink, 16.5f, { slider.getX(), slider.getY(), 149, 27 },
                     juce::Justification::centredLeft, true);
            }
        }
        if (g.getClipBounds().getBottom() > footerY)
            drawMeters(g);
    }

private:
   #if defined(AMBVERB_SPATIAL_STEREO)
    void showScene(bool visible)
    {
        sceneTab.setToggleState(visible, juce::dontSendNotification);
        responseTab.setToggleState(!visible, juce::dontSendNotification);
        stage.setVisible(visible);
        view.setVisible(!visible);
        repaint();
    }
   #endif
    void setParameter(int index, float value)
    {
        if (auto* param = audio.getParameterState().getParameter(controls[index].id)) {
            param->beginChangeGesture();
            param->setValueNotifyingHost(param->convertTo0to1(value));
            param->endChangeGesture();
        }
    }

    void applyRoom(int index)
    {
        if (!juce::isPositiveAndBelow(index, roomCount))
            return;
        for (int i = 0; i < distanceIndex; ++i)
            setParameter(i, rooms[index].parameters[static_cast<size_t>(i)]);
        syncControls();
    }

    void syncControls()
    {
        int match = 0;
        for (int i = 0; i < roomCount; ++i) {
            const auto& p = rooms[i].parameters;
            if (std::abs(sliders[0].getValue() - p[0]) < 0.5
                && std::abs(sliders[1].getValue() - p[1]) < 0.005
                && std::abs(sliders[2].getValue() - p[2]) < 0.0005)
                match = i + 1;
        }
        preset.setSelectedId(match, juce::dontSendNotification);
        const auto distance = static_cast<float>(sliders[distanceIndex].getValue());
        if (distance < 1.0f)
            dryDistance = distance;
        wet.setToggleState(distance >= 1.0f, juce::dontSendNotification);
        updateRoomTip(sampleRate);
        updateResponse();
    }

    void updateResponse()
    {
        const auto value = [this](size_t i) { return static_cast<float>(sliders[i].getValue()); };
        const auto gains = AmbVerbAudioProcessor::mixGains(value(distanceIndex), value(earlyIndex),
                                                         value(lateIndex), value(reverbIndex));
        view.update({ { value(roomIndex), value(decayIndex), value(ratioIndex) },
                      sampleRate > 0.0 ? sampleRate : 48000.0, order },
                    gains, sampleRate <= 0.0);
    }

    void updateRoomTip(double rate)
    {
        juce::String tip(controls[roomIndex].help);
        if (rate > 0.0) {
            const int onset = wetOnset(static_cast<float>(sliders[roomIndex].getValue()));
            tip += "\nDirect delay " + juce::String(1000.0 * (onset - DirectLead) / rate, 1)
                 + " ms, reverb pre-delay " + juce::String(1000.0 * onset / rate, 1) + " ms.";
        }
        sliders[roomIndex].setTooltip(tip + " Double-click to reset.");
    }

    void updateMeters()
    {
        const auto currentOrder = audio.getProcessingOrder();
        const auto rate = audio.getProcessingRate();
        const bool updating = audio.isRoomChanging();
        bool needsPaint = currentOrder != order || !juce::approximatelyEqual(rate, sampleRate);
        if (needsPaint || updating != changing)
            repaint(600, 0, panelWidth - 600, headerHeight);

        order = currentOrder;
        sampleRate = rate;
        if (needsPaint) {
            updateResponse();
            meter.fill(0.0f);
            updateRoomTip(rate);
        }
        changing = updating;
       #if defined(AMBVERB_STEREO_COMPATIBILITY) || defined(AMBVERB_SPATIAL_STEREO)
        const int channels = 2;
       #else
        const int channels = channelCountForOrder(order);
       #endif
        for (int ch = 0; ch < channels; ++ch) {
            auto& level = meter[static_cast<size_t>(ch)];
            const float peak = audio.takePeak(ch);
            const float value = std::max(peak, level * 0.90f);
            needsPaint = needsPaint || value > 0.0001f || level > 0.0001f;
            level = value > 0.0001f ? value : 0.0f;
        }
        int focus = wet.isMouseOver() ? distanceIndex : -1;
        for (size_t i = 0; i < sliders.size(); ++i)
            if (sliders[i].isMouseOverOrDragging(true))
                focus = static_cast<int>(i);
       #if defined(AMBVERB_SPATIAL_STEREO)
        if (stage.isVisible())
            stage.tick(meter[0], meter[1]);
       #endif
        view.tick(*std::max_element(meter.begin(), meter.end()), focus, audio.takePathPeaks());
        if (needsPaint)
            repaint(0, footerY, panelWidth, panelHeight - footerY);
    }

    void timerCallback() override { updateMeters(); }

    void mouseMove(const juce::MouseEvent& event) override
    {
        const int x = event.y >= 580 + extra && event.y < 634 + extra && event.x >= 154 && event.x < 798
                    ? event.x : -1;
        if (hoverX != x || (x >= 0 && hoverY != event.y - extra)) {
            hoverY = event.y - extra;
            hoverX = x;
            repaint(0, footerY, panelWidth, panelHeight - footerY);
        }
    }

    void mouseExit(const juce::MouseEvent&) override
    {
        if (hoverX >= 0) {
            hoverX = -1;
            repaint(0, footerY, panelWidth, panelHeight - footerY);
        }
    }

    void drawMeters(juce::Graphics& g) const
    {
        using namespace ambverb::ui;
        g.addTransform(juce::AffineTransform::translation(0.0f, extra));
        float peak = *std::max_element(meter.begin(), meter.end());
        juce::String caption("OUTPUT");

       #if defined(AMBVERB_STEREO_COMPATIBILITY) || defined(AMBVERB_SPATIAL_STEREO)
        for (size_t i = 0; i < 2; ++i) {
            const int y = 588 + 19 * static_cast<int>(i);
            text(g, i == 0 ? "L" : "R", secondary, 13.0f, { 158, y - 6, 18, 19 }, juce::Justification::centred, true);
            const auto db = juce::Decibels::gainToDecibels(meter[i], -60.0f);
            const float length = juce::jlimit(0.0f, 1.0f, (db + 60.0f) / 60.0f) * 610.0f;
            g.setColour(border);
            g.fillRect(186, y, 610, 8);
            if (length > 0.0f) {
                juce::ColourGradient level(mint.darker(0.28f), 186.0f, 0.0f, hot, 796.0f, 0.0f, false);
                level.addColour(0.82, mint);
                level.addColour(0.92, gold);
                g.setGradientFill(level);
                g.fillRect(186.0f, static_cast<float>(y), length, 8.0f);
            }
            if (hoverX >= 0 && hoverY >= y - 5 && hoverY < y + 13) {
                peak = meter[i];
                caption = i == 0 ? "LEFT" : "RIGHT";
                g.setColour(ink);
                g.drawRect(185, y - 1, 612, 10);
            }
        }
        for (int d : { -60, -48, -36, -24, -12, -6, 0 }) {
            const int x = 186 + juce::roundToInt(610.0f * static_cast<float>(d + 60) / 60.0f);
            g.setColour(background);
            for (int y : { 588, 607 })
                g.drawVerticalLine(x, static_cast<float>(y), static_cast<float>(y + 8));
            text(g, juce::String(d), secondary, 12.5f, { x - 20, 617, 40, 18 }, juce::Justification::centred);
        }
       #else
        const int channels = channelCountForOrder(order);
        const float spacing = static_cast<float>(644 - order * 9) / static_cast<float>(channels);
        float x = 154.0f;
        int ch = 0;
        for (int degree = 0; degree <= order; ++degree) {
            const int count = 2 * degree + 1;
            const auto label = degree == 0 ? juce::String("0")
                : juce::String(ch) + "-" + juce::String(ch + count - 1);
            const auto start = x;
            for (int i = 0; i < count; ++i, ++ch) {
                const auto db = juce::Decibels::gainToDecibels(meter[static_cast<size_t>(ch)], -60.0f);
                const auto height = juce::jlimit(0.0f, 1.0f, (db + 60.0f) / 60.0f) * 32.0f;
                const auto width = spacing - 2.0f;
                g.setColour(border);
                g.fillRect(x, 584.0f, width, 32.0f);
                if (height > 0.0f) {
                    g.setColour(db >= 0.0f ? hot : db > -6.0f ? gold : mint);
                    g.fillRect(x, 616.0f - height, width, height);
                }
                const float cursor = static_cast<float>(hoverX);
                if (cursor >= x && cursor < x + spacing) {
                    peak = meter[static_cast<size_t>(ch)];
                    const int m = ch - degree * (degree + 1);
                    caption = "ACN " + juce::String(ch) + "  (" + juce::String(degree)
                            + ", " + (m > 0 ? "+" : "") + juce::String(m) + ")";
                    g.setColour(ink);
                    g.drawRect(juce::Rectangle<float>(x, 584.0f, width, 32.0f).expanded(1.0f));
                }
                x += spacing;
            }
            const auto centre = juce::roundToInt((start + x) * 0.5f - 1.0f);
            text(g, label, secondary, 13.0f, { centre - 28, 618, 56, 20 }, juce::Justification::centred);
            x += 9.0f;
        }
       #endif
        const auto value = peak > 0.0001f ? juce::String(juce::Decibels::gainToDecibels(peak), 1)
                                         : juce::String("-inf");
        text(g, caption, secondary, 13.5f, { 25, 584, 121, 21 }, juce::Justification::centredLeft, true);
        text(g, value + " dBFS", peak >= 1.0f ? hot : ink, 17.0f, { 25, 605, 121, 23 });
        g.setColour(border);
        g.drawVerticalLine(828, 587.0f, 626.0f);
        const auto rate = sampleRate > 0.0 ? juce::String(sampleRate / 1000.0, 1) + " kHz"
                                           : juce::String("Idle");
        text(g, rate, ink, 16.0f, { 840, 584, 132, 22 }, juce::Justification::centredRight, true);
        text(g, juce::String(delayLineCount(channelCountForOrder(order))) + " delay lines", secondary,
             14.5f, { 840, 606, 132, 21 }, juce::Justification::centredRight);
    }

    using Attachment = juce::AudioProcessorValueTreeState::SliderAttachment;
    AmbVerbAudioProcessor& audio;
    ambverb::ui::Controls skin;
    ambverb::ui::ResponseView view;
   #if defined(AMBVERB_SPATIAL_STEREO)
    ambverb::ui::SpatialView stage { audio.getParameterState() };
    juce::TextButton sceneTab { "Scene" }, responseTab { "Response" };
   #endif
    std::array<ParameterSlider, std::size(controls)> sliders;
    juce::OwnedArray<Attachment> attachments;
    juce::ComboBox preset;
    juce::TextButton back { juce::String::charToString(0x2039) };
    juce::TextButton forward { juce::String::charToString(0x203a) };
    juce::TextButton wet { "Wet only" };
    juce::TooltipWindow tips { this, 600 };
    std::array<float, MaxAmbisonicsChannels> meter {};
    float dryDistance = 0.1f;
    double sampleRate = 0.0;
    int order = DefaultAmbisonicsOrder, hoverX = -1, hoverY = -1;
    bool changing = false;
};

AmbVerbAudioProcessorEditor::AmbVerbAudioProcessorEditor(AmbVerbAudioProcessor& owner)
    : AudioProcessorEditor(&owner), panel(std::make_unique<Panel>(owner))
{
    addAndMakeVisible(*panel);
    setResizable(true, true);
    setResizeLimits(800, panelHeight * 4 / 5, 1600, panelHeight * 8 / 5);
    if (auto* limits = getConstrainer())
        limits->setFixedAspectRatio(static_cast<double>(panelWidth) / panelHeight);
    setSize(panelWidth, panelHeight);
}

AmbVerbAudioProcessorEditor::~AmbVerbAudioProcessorEditor() = default;

void AmbVerbAudioProcessorEditor::paint(juce::Graphics& g)
{
    g.fillAll(ambverb::ui::background);
}

void AmbVerbAudioProcessorEditor::resized()
{
    const auto area = getLocalBounds().toFloat();
    const float scale = std::min(area.getWidth() / panelWidth, area.getHeight() / panelHeight);
    if (scale > 0.0f) {
        panel->setTransform(juce::AffineTransform::scale(scale).translated(
            0.5f * (area.getWidth() - panelWidth * scale),
            0.5f * (area.getHeight() - panelHeight * scale)));
    }
}
