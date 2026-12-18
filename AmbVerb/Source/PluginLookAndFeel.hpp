#pragma once

#include <JuceHeader.h>

namespace ambverb::ui
{
// Editor order only. The original host parameter order is unchanged.
enum ControlIndex { roomIndex, decayIndex, ratioIndex, distanceIndex, earlyIndex, lateIndex, reverbIndex };

inline const juce::Colour background { 0xff141923 };
inline const juce::Colour surface { 0xff1a212d };
inline const juce::Colour inset { 0xff0d121b };
inline const juce::Colour border { 0xff303c4c };
inline const juce::Colour ink { 0xffeff5fb };
inline const juce::Colour secondary { 0xffa5b4ca };
inline const juce::Colour mint { 0xff57ebc8 };
inline const juce::Colour gold { 0xffffb566 };
inline const juce::Colour ice { 0xff86c9ff };
inline const juce::Colour iris { 0xffc19bff };
inline const juce::Colour silver { 0xffc8dfef };
inline const juce::Colour hot { 0xffff7774 };

inline juce::Font font(float height, bool bold = false)
{
    return juce::Font(juce::FontOptions(height, bold ? juce::Font::bold : juce::Font::plain));
}

inline void text(juce::Graphics& g, const juce::String& value, juce::Colour colour,
                 float height, juce::Rectangle<int> bounds,
                 juce::Justification align = juce::Justification::centredLeft,
                 bool bold = false)
{
    g.setColour(colour);
    g.setFont(font(height, bold));
    g.drawText(value, bounds, align, false);
}

class Controls final : public juce::LookAndFeel_V4
{
public:
    Controls()
    {
        setColour(juce::PopupMenu::backgroundColourId, surface);
        setColour(juce::PopupMenu::textColourId, ink);
        setColour(juce::PopupMenu::highlightedBackgroundColourId, mint);
        setColour(juce::PopupMenu::highlightedTextColourId, inset);
        setColour(juce::ComboBox::textColourId, ink);
        setColour(juce::Slider::textBoxBackgroundColourId, inset);
        setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        setColour(juce::Slider::textBoxTextColourId, ink);
        setColour(juce::TextEditor::backgroundColourId, inset);
        setColour(juce::TextEditor::focusedOutlineColourId, mint);
        setColour(juce::TextButton::textColourOffId, secondary);
        setColour(juce::TextButton::textColourOnId, inset);
        setColour(juce::TooltipWindow::backgroundColourId, surface);
        setColour(juce::TooltipWindow::textColourId, ink);
        setColour(juce::TooltipWindow::outlineColourId, border);
    }

    juce::Slider::SliderLayout getSliderLayout(juce::Slider& slider) override
    {
        auto bounds = slider.getLocalBounds();
        juce::Slider::SliderLayout layout;
        if (slider.isRotary()) {
            layout.textBoxBounds = bounds.removeFromBottom(27).withSizeKeepingCentre(116, 27);
            layout.sliderBounds = bounds.reduced(0, 3);
        } else {
            layout.textBoxBounds = bounds.removeFromTop(27).removeFromRight(89);
            layout.sliderBounds = bounds.reduced(9, 0);
        }
        return layout;
    }

    juce::Label* createSliderTextBox(juce::Slider& slider) override
    {
        auto* box = LookAndFeel_V4::createSliderTextBox(slider);
        box->setFont(font(15.5f));
        box->setColour(juce::Label::textColourId, slider.isRotary()
            ? slider.findColour(juce::Slider::rotarySliderFillColourId) : ink);
        box->setJustificationType(juce::Justification::centred);
        return box;
    }

    void drawRotarySlider(juce::Graphics& g, int x, int y, int w, int h,
                          float fraction, float start, float end, juce::Slider& slider) override
    {
        const auto centre = juce::Rectangle<int>(x, y, w, h).toFloat().getCentre();
        const float radius = static_cast<float>(std::min(w, h)) * 0.5f - 10.0f;
        const float angle = start + fraction * (end - start);
        const auto colour = slider.findColour(juce::Slider::rotarySliderFillColourId);

        for (int tick = 0; tick <= 20; ++tick) {
            const float theta = start + static_cast<float>(tick) * (end - start) / 20.0f;
            g.setColour(tick % 5 == 0 ? secondary : border.brighter(0.2f));
            g.drawLine({ centre.getPointOnCircumference(radius + 5.0f, theta),
                         centre.getPointOnCircumference(radius + (tick % 5 == 0 ? 10.0f : 7.0f), theta) },
                       1.15f);
        }

        const auto arc = [&](float finish, juce::Colour c) {
            juce::Path path;
            path.addCentredArc(centre.x, centre.y, radius, radius, 0.0f, start, finish, true);
            g.setColour(c);
            g.strokePath(path, juce::PathStrokeType(4.0f, juce::PathStrokeType::curved,
                                                   juce::PathStrokeType::rounded));
        };
        arc(end, border.brighter(0.1f));
        if (fraction > 0.0f)
            arc(angle, colour);

        const auto disc = juce::Rectangle<float>(2.0f * radius, 2.0f * radius)
                              .withCentre(centre).reduced(6.5f);
        g.setColour(inset);
        g.fillEllipse(disc.translated(0.0f, 3.0f).expanded(1.0f));
        g.setGradientFill({ juce::Colour(0xff3d4854), centre.x, disc.getY(),
                            juce::Colour(0xff242b33), centre.x, disc.getBottom(), false });
        g.fillEllipse(disc);
        g.setColour(slider.isMouseOverOrDragging() || slider.hasKeyboardFocus(true)
                        ? colour : juce::Colour(0xff4b5662));
        g.drawEllipse(disc, 1.2f);
        g.setColour(colour);
        g.drawLine({ centre.getPointOnCircumference(radius - 23.0f, angle),
                     centre.getPointOnCircumference(radius - 11.0f, angle) }, 3.0f);
    }

    void drawLinearSlider(juce::Graphics& g, int x, int y, int w, int h, float position,
                          float, float, juce::Slider::SliderStyle, juce::Slider& slider) override
    {
        const auto c = slider.findColour(juce::Slider::trackColourId);
        const float left = static_cast<float>(x), mid = static_cast<float>(y + h / 2);
        g.setColour(border.brighter(0.14f));
        g.fillRoundedRectangle(left, mid - 2.0f, static_cast<float>(w), 4.0f, 2.0f);
        g.setColour(c);
        g.fillRoundedRectangle(left, mid - 2.0f, std::max(0.0f, position - left), 4.0f, 2.0f);
        for (int i = 0; i <= 10; ++i) {
            const float dx = left + static_cast<float>(i * w) / 10.0f;
            g.setColour(i % 5 == 0 ? secondary : border.brighter(0.2f));
            g.drawLine(dx, mid + 9.0f, dx, mid + (i % 5 == 0 ? 14.0f : 11.0f), 1.0f);
        }
        g.setColour(inset);
        g.fillRoundedRectangle(position - 7.0f, mid - 10.0f, 14.0f, 21.0f, 4.0f);
        g.setColour(slider.isMouseOverOrDragging() || slider.hasKeyboardFocus(true) ? ink : c);
        g.fillRoundedRectangle(position - 5.0f, mid - 9.0f, 10.0f, 17.0f, 3.0f);
        g.setColour(inset);
        g.fillRect(position - 0.75f, mid - 4.0f, 1.5f, 7.0f);
    }

    juce::Font getComboBoxFont(juce::ComboBox&) override { return font(17.0f, true); }
    juce::Font getTextButtonFont(juce::TextButton&, int) override { return font(15.0f, true); }

    void positionComboBoxText(juce::ComboBox& box, juce::Label& label) override
    {
        label.setBounds(12, 0, box.getWidth() - 42, box.getHeight());
        label.setJustificationType(juce::Justification::centred);
        label.setFont(getComboBoxFont(box));
    }

    void drawComboBox(juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& box) override
    {
        g.setColour(inset);
        g.fillRoundedRectangle(0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 6.0f);
        g.setColour(box.isMouseOver(true) || box.hasKeyboardFocus(true) ? mint : secondary);
        const float right = static_cast<float>(w - 17), mid = static_cast<float>(h / 2);
        g.drawLine(right - 5.0f, mid - 2.0f, right, mid + 3.0f, 1.6f);
        g.drawLine(right, mid + 3.0f, right + 5.0f, mid - 2.0f, 1.6f);
    }

    void drawButtonText(juce::Graphics& g, juce::TextButton& button, bool hover, bool down) override
    {
        const auto id = button.getComponentID();
        if (id == "traceRoom") {
            const bool active = button.getToggleState();
            const auto c = active ? inset : hover ? mint : ink;
            const auto mid = button.getHeight() / 2;
            g.setColour(c);
            if (active) {
                g.fillRoundedRectangle(15.0f, static_cast<float>(mid) - 4.0f, 8.0f, 8.0f, 1.0f);
            } else {
                const auto y = static_cast<float>(mid);
                juce::Path play;
                play.addTriangle(15.0f, y - 5.0f, 15.0f, y + 5.0f, 23.0f, y);
                g.fillPath(play);
            }
            text(g, button.getButtonText(), c, 15.0f, { 31, 0, 51, button.getHeight() },
                 juce::Justification::centredLeft, true);
            return;
        }
        if (id != "previousRoom" && id != "nextRoom") {
            LookAndFeel_V4::drawButtonText(g, button, hover, down);
            return;
        }
        const float direction = id == "previousRoom" ? -1.0f : 1.0f;
        const auto centre = button.getLocalBounds().toFloat().getCentre();
        juce::Path chevron;
        chevron.startNewSubPath(centre.x - direction * 2.5f, centre.y - 5.0f);
        chevron.lineTo(centre.x + direction * 2.5f, centre.y);
        chevron.lineTo(centre.x - direction * 2.5f, centre.y + 5.0f);
        g.setColour(hover ? mint : ink);
        g.strokePath(chevron, juce::PathStrokeType(1.8f, juce::PathStrokeType::curved,
                                                   juce::PathStrokeType::rounded));
    }

    void drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour&,
                              bool hover, bool down) override
    {
        auto bounds = button.getLocalBounds().toFloat().reduced(0.5f);
        g.setColour(button.getToggleState() ? mint : down ? border : inset);
        g.fillRoundedRectangle(bounds, 6.0f);
        g.setColour(hover || button.hasKeyboardFocus(true) ? mint : button.getToggleState() ? mint.withAlpha(0.55f) : border);
        g.drawRoundedRectangle(bounds, 6.0f, 1.0f);
    }
};
}
