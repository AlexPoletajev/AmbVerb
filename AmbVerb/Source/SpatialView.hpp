#pragma once

#include "PluginLookAndFeel.hpp"
#include "SpatialScene.hpp"

namespace ambverb::ui
{
class SpatialView final : public juce::Component, public juce::SettableTooltipClient
{
    using Point = juce::Point<float>;
    using Attachment = juce::AudioProcessorValueTreeState::SliderAttachment;
    static constexpr int split = 620;
    static constexpr float scale = 80.f;
    static constexpr Point origin { 310.f, 203.f };
    static juce::Colour colour(size_t index) { return index < 2 ? gold : mint; }
    static juce::String channel(size_t index) { return index%2 == 0 ? "L" : "R"; }

public:
    explicit SpatialView(juce::AudioProcessorValueTreeState& params) : state(params)
    {
        setComponentID("spatialRoom");
        setTitle("Spatial Stereo");
        setDescription("Drag a source or microphone. Drag a ring grip to resize, or an arrow to aim.");
        for (size_t i = 0; i < parameters.size(); ++i)
            parameters[i] = state.getParameter(spatial::controls[i].id);

        for (size_t i = 0; i < selectors.size(); ++i) {
            auto& btn = selectors[i];
            btn.setButtonText((i < 2 ? "Src " : "Mic ") + channel(i));
            btn.setTitle((i < 2 ? "Source " : "Microphone ") + channel(i));
            btn.setComponentID("selectObject" + juce::String(i));
            btn.onClick = [this, i] { select(i); };
            btn.setBounds(638 + 78*static_cast<int>(i), 16, 73, 32);
            btn.setMouseCursor(juce::MouseCursor::PointingHandCursor);
            addAndMakeVisible(btn);
        }
        for (size_t i = 0; i < sliders.size(); ++i) {
            auto& slider = sliders[i];
            slider.setSliderStyle(juce::Slider::LinearHorizontal);
            slider.setBounds(640, 101+62*static_cast<int>(i), 302, 56);
            slider.setWantsKeyboardFocus(true);
            addAndMakeVisible(slider);
        }
        reset.setBounds(845, 61, 99, 27);
        reset.setComponentID("resetScene");
        reset.setTooltip("Restore both sources and both microphones. Room and mix are preserved.");
        reset.onClick = [this] {
            for (size_t i = 0; i < parameters.size(); ++i) {
                parameters[i]->beginChangeGesture();
                set(i, spatial::controls[i].initial);
                parameters[i]->endChangeGesture();
            }
            refresh();
        };
        addAndMakeVisible(reset);
        refresh();
    }

    void parentHierarchyChanged() override
    {
        if (getParentComponent() != nullptr && attachments[0] == nullptr)
            select(0);
    }

    ~SpatialView() override { endDrag(); }

    void tick(float left, float right)
    {
        refresh();
        for (size_t i = 0; i < 2; ++i) {
            const float next = std::min(1.f, std::sqrt(i == 0 ? left : right));
            if (std::abs(levels[i]-next) > .015f || (next == 0.f && levels[i] > 0.f)) {
                levels[i] = next;
                repaint(0, 0, split, getHeight());
            }
        }
    }

    void paint(juce::Graphics& g) override
    {
        const auto bounds = getLocalBounds().toFloat().reduced(.6f);
        g.setColour(inset);
        g.fillRoundedRectangle(bounds, 12.f);
        drawRoom(g);
        g.setColour(border);
        g.drawVerticalLine(split, 0, bounds.getBottom());
        g.drawRoundedRectangle(bounds, 12.f, 1.2f);
        const bool source = selected < 2;
        text(g, (source ? "Source " : "Microphone ") + channel(selected), colour(selected), 21,
             { 640, 57, 193, 34 }, juce::Justification::centredLeft, true);
        const char* labels[] = { "X    Left / right", "Y    Back / front", source ? "Radius" : "Bearing",
                                 source ? "Height" : "Focus" };
        for (int i = 0; i < 4; ++i)
            text(g, labels[i], ink, 16, { 642, 101+i*62, 172, 27 }, juce::Justification::centredLeft, true);
        g.setColour(border);
        g.drawHorizontalLine(351, 640, 943);
        if (source) {
            text(g, "Travel time to microphones", secondary, 14, { 642, 358, 295, 20 });
            for (size_t i = 0; i < 2; ++i) {
                const float d = centre(selected).getDistanceFrom(centre(2+i)) / scale;
                const float h = values[4*selected+3];
                const auto t = juce::String(1000.f*std::hypot(d,h)/343.f, 2);
                text(g, channel(i)+"    "+t+" ms", mint, 16,
                     { 642+static_cast<int>(i)*160, 379, 142, 24 }, juce::Justification::centredLeft, true);
            }
        } else {
            const float d = centre(2).getDistanceFrom(centre(3))/scale;
            text(g, "Focus     0 omni    /    1 cardioid    /    7 narrow", secondary, 14,
                 { 642, 358, 302, 20 });
            text(g, "Mic spacing     "+juce::String(d, 2)+" m", mint, 16,
                 { 642, 379, 302, 24 }, juce::Justification::centredLeft, true);
        }
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (!e.mods.isLeftButtonDown())
            return;
        const auto hit = target(e.position);
        if (hit.index >= 4)
            return;
        endDrag();
        select(hit.index);
        anchor = centre(selected)-e.position;
        drag = hit.grip ? 1 : 2;
        radiusOffset = values[4*selected+2] - centre(selected).getDistanceFrom(e.position)/scale;
        for (size_t i = 0; i < drag; ++i)
            parameters[dragStart()+i]->beginChangeGesture();
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (drag == 0)
            return;
        const auto i = selected*4;
        if (drag == 2) {
            const auto v = (e.position + anchor - origin)/scale;
            set(i, v.x);
            set(i+1, -v.y);
        } else if (selected < 2) {
            set(i+2, centre(selected).getDistanceFrom(e.position)/scale + radiusOffset);
        } else {
            const auto delta = e.position-centre(selected);
            if (delta.getDistanceFromOrigin() > 5.f)
                set(i+2, juce::radiansToDegrees(std::atan2(delta.x, -delta.y)));
        }
        refresh();
    }
    void mouseUp(const juce::MouseEvent&) override { endDrag(); }
    void mouseMove(const juce::MouseEvent& e) override
    {
        const auto hit = target(e.position);
        setMouseCursor(hit.index == 4 ? juce::MouseCursor::NormalCursor
                       : hit.grip ? juce::MouseCursor::PointingHandCursor
                                  : juce::MouseCursor::DraggingHandCursor);
        setTooltip(hit.index == 4 ? "" : hit.grip ? (hit.index < 2 ? "Drag to change radius" : "Drag to aim")
                                                  : "Drag to move");
    }

private:
    void select(size_t index)
    {
        endDrag();
        selected = index;
        for (size_t i = 0; i < 4; ++i) {
            selectors[i].setToggleState(i == index, juce::dontSendNotification);
            const auto& c = spatial::controls[4*index+i];
            auto& slider = sliders[i];
            attachments[i].reset();
            slider.setTitle(c.name);
            slider.setTooltip(juce::String(c.name) + ". Double-click to reset.");
            slider.setComponentID(c.id);
            slider.setColour(juce::Slider::trackColourId, colour(index));
            slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 89, 27);
            attachments[i] = std::make_unique<Attachment>(state, c.id, slider);
            slider.textFromValueFunction = [unit = juce::String(c.unit)](double v) {
                if (unit == "deg")
                    return juce::String(juce::roundToInt(v)) + juce::String::charToString(0xb0);
                return juce::String(v, 2)+(unit.isEmpty() ? "" : " "+unit);
            };
            slider.updateText();
        }
        repaint();
    }

    size_t dragStart() const { return selected*4 + (drag == 1 ? 2 : 0); }
    void endDrag()
    {
        for (size_t i = 0; i < drag; ++i)
            parameters[dragStart()+i]->endChangeGesture();
        drag = 0;
    }
    void set(size_t i, float v)
    {
        const auto& c = spatial::controls[i];
        auto* p = parameters[i];
        p->setValueNotifyingHost(p->convertTo0to1(juce::jlimit(c.low, c.high, v)));
    }
    void refresh()
    {
        spatial::Scene current;
        for (size_t i = 0; i < current.size(); ++i)
            current[i] = parameters[i]->convertFrom0to1(parameters[i]->getValue());
        if (current != values) {
            values = current;
            repaint();
        }
    }

    Point centre(size_t i) const { return origin+Point { values[i*4]*scale, -values[i*4+1]*scale }; }
    Point grip(size_t i) const
    {
        const auto c = centre(i);
        const float amount = values[i*4+2];
        if (i < 2) {
            const float length = std::max(26.f, amount*scale);
            const bool right = i == 0 ? c.x+length < split-10.f : c.x-length < 10.f;
            return c.translated(right ? length : -length, 0.f);
        }
        const auto a = juce::degreesToRadians(amount);
        return c.getPointOnCircumference(52.f, a);
    }
    struct Hit { size_t index; bool grip; };
    Hit target(Point p) const
    {
        if (p.x >= split)
            return { 4, false };
        for (size_t n = 0; n < 4; ++n) {
            const size_t i = (selected+n)%4;
            if (p.getDistanceFrom(centre(i)) < 17.f)
                return { i, false };
            if (p.getDistanceFrom(grip(i)) < 11.f)
                return { i, true };
        }
        for (size_t i = 0; i < 2; ++i) {
            const float r = values[4*i+2]*scale;
            if (r > 20.f && std::abs(p.getDistanceFrom(centre(i))-r) < 6.f)
                return { i, true };
        }
        return { 4, false };
    }

    void drawRoom(juce::Graphics& g) const
    {
        juce::Graphics::ScopedSaveState save(g);
        g.reduceClipRegion(1, 1, split-2, getHeight()-2);
        const juce::Rectangle<float> area { 70, 59, 480, 288 };
        g.setGradientFill(juce::ColourGradient(surface, origin, inset, { 32, 29 }, true));
        g.fillRect(area);
        for (int i = -5; i <= 5; ++i) {
            g.setColour(i == 0 ? border : border.withAlpha(.46f));
            g.drawVerticalLine(310+40*i, 59, 347);
        }
        for (int i = -3; i <= 3; ++i) {
            g.setColour(i == 0 ? border : border.withAlpha(.46f));
            g.drawHorizontalLine(203+40*i, 70, 550);
        }
        g.setColour(border.brighter(.22f));
        g.drawRect(area, 1.2f);
        for (int i = -3; i <= 3; ++i) {
            const int x = 310+80*i;
            text(g, juce::String(i)+" m", secondary, 12.5f, { x-25, 350, 50, 20 }, juce::Justification::centred);
        }
        for (int i = -1; i <= 1; ++i)
            text(g, juce::String(i)+" m", secondary, 12.5f, { 12, 193-i*80, 46, 20 }, juce::Justification::centredRight);
        text(g, "TOP VIEW", silver, 13, { 20, 10, 104, 22 }, juce::Justification::centredLeft, true);
        text(g, "FRONT", secondary, 13, { 245, 10, 130, 22 }, juce::Justification::centred, true);
        text(g, "6.0 x 3.6 m", secondary, 13, { 490, 10, 110, 22 }, juce::Justification::centredRight);

        for (size_t m = 2; m < 4; ++m) {
            const auto c = centre(m);
            const auto angle = juce::degreesToRadians(values[4*m+2]);
            const float level = levels[m-2];
            juce::Path lobe;
            for (int i = 0; i <= 100; ++i) {
                const float a = static_cast<float>(i)*juce::MathConstants<float>::twoPi/100.f;
                const auto p = c.getPointOnCircumference(105.f*spatial::pickup(std::cos(a), values[4*m+3]), angle+a);
                if (i == 0) lobe.startNewSubPath(p);
                else lobe.lineTo(p);
            }
            lobe.closeSubPath();
            g.setGradientFill(juce::ColourGradient(mint.withAlpha(.24f+level*.24f), c,
                              mint.withAlpha(.04f), c.translated(105,0), true));
            g.fillPath(lobe);
            g.setColour(mint.withAlpha(.52f));
            g.strokePath(lobe, juce::PathStrokeType(1.f));
            for (size_t s = 0; s < 2; ++s) {
                const bool highlight = (selected == m || selected == s);
                g.setColour(silver.withAlpha(highlight ? .42f : .12f));
                const float dash[] { 4.f, 5.f };
                g.drawDashedLine({ centre(s), c }, dash, 2, highlight ? 1.3f : 1.f);
            }
        }
        for (size_t i = 0; i < 2; ++i) {
            const auto c = centre(i);
            const float r = values[4*i+2]*scale;
            if (r > .5f) {
                g.setGradientFill(juce::ColourGradient(gold.withAlpha(.40f), c, gold.withAlpha(.07f),
                                                      c.translated(r,0), true));
                g.fillEllipse(c.x-r, c.y-r, 2*r, 2*r);
                g.setColour(gold.withAlpha(.85f));
                g.drawEllipse(c.x-r, c.y-r, 2*r, 2*r, 1.4f);
            }
        }
        for (size_t n = 1; n <= 4; ++n) {
            const size_t i = (selected+n)%4;
            const auto c = centre(i);
            const auto h = grip(i);
            const auto tint = colour(i);
            g.setColour(tint);
            if (i < 2) {
                g.drawLine({ c, h }, 1.4f);
                g.fillEllipse(h.x-5, h.y-5, 10, 10);
            } else {
                g.drawArrow({ c, h }, 2.f, 14.f, 13.f);
            }
            const auto box = juce::Rectangle<float>(28, 28).withCentre(c);
            const float radius = i < 2 ? 14.f : 7.f;
            g.setColour(inset);
            g.fillRoundedRectangle(box.expanded(2), radius+2);
            if (i == selected) {
                g.setColour(ink);
                g.drawRoundedRectangle(box.expanded(4), radius+4, 1.6f);
            }
            g.setColour(tint);
            g.fillRoundedRectangle(box, radius);
            text(g, channel(i), inset, 18, box.toNearestInt(), juce::Justification::centred, true);
        }
        text(g, "Drag a source or mic to move it.   Drag a ring to resize or an arrow to aim.",
             secondary, 14.5f, { 8, 377, 604, 26 }, juce::Justification::centred);
    }

    juce::AudioProcessorValueTreeState& state;
    std::array<juce::RangedAudioParameter*, spatial::controls.size()> parameters {};
    spatial::Scene values {};
    std::array<float, 2> levels {};
    std::array<juce::TextButton, 4> selectors;
    juce::TextButton reset { "Reset scene" };
    std::array<juce::Slider, 4> sliders;
    std::array<std::unique_ptr<Attachment>, 4> attachments;
    size_t selected = 0, drag = 0;
    Point anchor;
    float radiusOffset = 0;
};
}
