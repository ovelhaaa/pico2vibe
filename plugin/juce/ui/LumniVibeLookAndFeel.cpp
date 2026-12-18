#include "LumniVibeLookAndFeel.h"
#include "LumniVibeTheme.h"

namespace lumnivibe::ui {
namespace {
constexpr const char* kPillReadoutProperty = "lumnivibe.pillReadout";
constexpr const char* kToggleStyleProperty = "lumnivibe.toggleStyle";
}  // namespace

LumniVibeLookAndFeel::LumniVibeLookAndFeel() {
    setDefaultSansSerifTypefaceName("Segoe UI");

    setColour(juce::ComboBox::backgroundColourId, colour(ThemeTokens::kPanelBottom));
    setColour(juce::ComboBox::textColourId, colour(ThemeTokens::kTextOnDark));
    setColour(juce::ComboBox::outlineColourId, colour(0xFF3E3D3Au));

    setColour(juce::PopupMenu::backgroundColourId, colour(ThemeTokens::kPanel));
    setColour(juce::PopupMenu::textColourId, colour(ThemeTokens::kTextOnDark));
    setColour(juce::PopupMenu::highlightedBackgroundColourId, colour(ThemeTokens::kAccent));
    setColour(juce::PopupMenu::highlightedTextColourId, colour(0xFF1A1A19u));

    setColour(juce::TextEditor::backgroundColourId, colour(ThemeTokens::kRecessWell));
    setColour(juce::TextEditor::textColourId, colour(ThemeTokens::kTextOnDark));
    setColour(juce::TextEditor::highlightColourId, colour(ThemeTokens::kAccentDark));
    setColour(juce::TextEditor::focusedOutlineColourId, colour(ThemeTokens::kOpticalAmber));

    setColour(juce::TooltipWindow::backgroundColourId, colour(ThemeTokens::kPanelBottom));
    setColour(juce::TooltipWindow::textColourId, colour(ThemeTokens::kTextOnDark));
    setColour(juce::TooltipWindow::outlineColourId, colour(ThemeTokens::kAccent));
}

void LumniVibeLookAndFeel::drawRotarySlider(juce::Graphics& g,
                                            int x, int y, int width, int height,
                                            float sliderPosProportional,
                                            float rotaryStartAngle,
                                            float rotaryEndAngle,
                                            juce::Slider& slider) {
    const auto bounds = juce::Rectangle<float>(
        static_cast<float>(x), static_cast<float>(y),
        static_cast<float>(width), static_cast<float>(height));
    const auto centre = bounds.getCentre();
    const float minDim = juce::jmin(bounds.getWidth(), bounds.getHeight());
    const float outerTickRadius = juce::jmax(14.0f, minDim * 0.472f);
    const float knobRadius = juce::jmax(10.0f, outerTickRadius - 6.2f);
    const float capRadius = knobRadius * 0.80f;
    const bool enabled = slider.isEnabled();
    const float pos = juce::jlimit(0.0f, 1.0f, sliderPosProportional);
    const float angle = rotaryStartAngle + pos * (rotaryEndAngle - rotaryStartAngle);

    // Radial graduation ticks around the control dial.
    constexpr int kTickCount = 21;
    for (int i = 0; i < kTickCount; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kTickCount - 1);
        const float tickAngle = rotaryStartAngle + t * (rotaryEndAngle - rotaryStartAngle);
        const bool isMajor = (i % 2 == 0);
        const float innerR = knobRadius + 2.4f;
        const float outerR = outerTickRadius - (isMajor ? 0.0f : 1.7f);
        const auto p1 = centre.getPointOnCircumference(innerR, tickAngle);
        const auto p2 = centre.getPointOnCircumference(outerR, tickAngle);

        if (isMajor) {
            g.setColour(colour(enabled ? ThemeTokens::kTickMajor : ThemeTokens::kInactiveControl));
        } else {
            g.setColour(colour(enabled ? ThemeTokens::kTickMinor : ThemeTokens::kInactiveControl));
        }
        g.drawLine(p1.x, p1.y, p2.x, p2.y, isMajor ? 1.25f : 0.9f);
    }

    // Crisp orange position arc inside the tick ring so normalized rotation is unmistakable.
    const float arcRadius = knobRadius + 1.4f;
    if (pos > 0.002f) {
        juce::Path arc;
        arc.addCentredArc(centre.x, centre.y, arcRadius, arcRadius, 0.0f,
                          rotaryStartAngle, angle, true);
        g.setColour(enabled ? colour(ThemeTokens::kAccentLight).withAlpha(0.94f)
                            : colour(ThemeTokens::kInactiveControl));
        g.strokePath(arc, juce::PathStrokeType(
                              2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // Grounded contact shadow beneath the dark metal knob skirt.
    g.setColour(colour(0xAA080807u));
    g.fillEllipse(centre.x - knobRadius + 0.8f, centre.y - knobRadius + 2.4f,
                  knobRadius * 2.0f, knobRadius * 2.0f);

    // Machined outer dark skirt.
    juce::ColourGradient skirtGrad(colour(0xFF2D2D2Bu),
                                   centre.x - knobRadius * 0.6f, centre.y - knobRadius * 0.7f,
                                   colour(ThemeTokens::kKnobSkirt),
                                   centre.x + knobRadius * 0.8f, centre.y + knobRadius * 0.9f,
                                   false);
    g.setGradientFill(skirtGrad);
    g.fillEllipse(centre.x - knobRadius, centre.y - knobRadius,
                  knobRadius * 2.0f, knobRadius * 2.0f);

    g.setColour(colour(0xFF141413u));
    g.drawEllipse(centre.x - knobRadius, centre.y - knobRadius,
                  knobRadius * 2.0f, knobRadius * 2.0f, 1.0f);

    // Top brushed metallic cap.
    juce::ColourGradient capGrad(colour(ThemeTokens::kKnobCapHighlight),
                                 centre.x - capRadius * 0.7f, centre.y - capRadius * 0.7f,
                                 colour(ThemeTokens::kKnobCapShadow),
                                 centre.x + capRadius * 0.8f, centre.y + capRadius * 0.8f,
                                 false);
    g.setGradientFill(capGrad);
    g.fillEllipse(centre.x - capRadius, centre.y - capRadius,
                  capRadius * 2.0f, capRadius * 2.0f);

    // Specular rim highlight on top cap.
    g.setColour(colour(0x38FFFFFFu));
    g.drawEllipse(centre.x - capRadius + 0.5f, centre.y - capRadius + 0.5f,
                  (capRadius - 0.5f) * 2.0f, (capRadius - 0.5f) * 2.0f, 0.9f);

    // Light pointer line from near-centre to cap edge.
    const float pointerInner = capRadius * 0.16f;
    const float pointerOuter = capRadius * 0.92f;
    const auto pStart = centre.getPointOnCircumference(pointerInner, angle);
    const auto pEnd = centre.getPointOnCircumference(pointerOuter, angle);

    g.setColour(colour(0x990C0C0Bu));
    g.drawLine(pStart.x + 0.6f, pStart.y + 0.8f, pEnd.x + 0.6f, pEnd.y + 0.8f, 3.0f);

    g.setColour(colour(enabled ? 0xFFF7F3EAu : ThemeTokens::kTextSecondary));
    juce::Path pointerPath;
    pointerPath.startNewSubPath(pStart);
    pointerPath.lineTo(pEnd);
    g.strokePath(pointerPath, juce::PathStrokeType(
                                  2.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    if (enabled && slider.hasKeyboardFocus(true)) {
        g.setColour(colour(ThemeTokens::kAccent));
        g.drawEllipse(centre.x - outerTickRadius - 2.0f, centre.y - outerTickRadius - 2.0f,
                      (outerTickRadius + 2.0f) * 2.0f, (outerTickRadius + 2.0f) * 2.0f, 1.4f);
    }
}

juce::Slider::SliderLayout LumniVibeLookAndFeel::getSliderLayout(juce::Slider& slider) {
    juce::Slider::SliderLayout layout;
    constexpr int kTextHeight = 19;
    constexpr int kGap = 2;
    const int boxWidth = juce::jmin(slider.getWidth() - 2, juce::jmax(56, slider.getTextBoxWidth()));
    const int boxX = (slider.getWidth() - boxWidth) / 2;
    const int boxY = juce::jmax(0, slider.getHeight() - kTextHeight);
    const int dialHeight = juce::jmax(24, boxY - kGap);

    layout.sliderBounds = { 0, 0, slider.getWidth(), dialHeight };
    layout.textBoxBounds = { boxX, boxY, boxWidth, kTextHeight };
    return layout;
}

juce::Label* LumniVibeLookAndFeel::createSliderTextBox(juce::Slider& slider) {
    auto* label = juce::LookAndFeel_V4::createSliderTextBox(slider);
    label->setFont(makeFont(11.0f, true));
    label->setTitle(slider.getTitle() + " value");
    label->setBorderSize(juce::BorderSize<int>(1, 4, 1, 4));
    label->getProperties().set(kPillReadoutProperty, true);
    return label;
}

void LumniVibeLookAndFeel::drawLabel(juce::Graphics& g, juce::Label& label) {
    const bool isPill = static_cast<bool>(label.getProperties().getWithDefault(kPillReadoutProperty, false));
    if (isPill) {
        const auto bounds = label.getLocalBounds().toFloat().reduced(0.75f);
        const float corner = bounds.getHeight() * 0.48f;
        g.setColour(colour(ThemeTokens::kRecessWell));
        g.fillRoundedRectangle(bounds, corner);

        const juce::Colour borderCol = label.isBeingEdited()
            ? colour(ThemeTokens::kOpticalAmber)
            : (label.isEnabled() ? colour(ThemeTokens::kPillBorder) : colour(ThemeTokens::kInactiveControl));
        g.setColour(borderCol);
        g.drawRoundedRectangle(bounds, corner, 1.25f);
    }

    if (!label.isBeingEdited()) {
        g.setColour(label.findColour(juce::Label::textColourId));
        g.setFont(label.getFont());
        g.drawFittedText(label.getText(),
                         label.getBorderSize().subtractedFrom(label.getLocalBounds()),
                         label.getJustificationType(), 1, 0.85f);
    }
}

juce::Font LumniVibeLookAndFeel::getComboBoxFont(juce::ComboBox&) {
    return makeFont(11.5f, false);
}

void LumniVibeLookAndFeel::positionComboBoxText(juce::ComboBox& box, juce::Label& label) {
    label.setBounds(8, 1, juce::jmax(10, box.getWidth() - 26), juce::jmax(10, box.getHeight() - 2));
    label.setFont(getComboBoxFont(box));
}

void LumniVibeLookAndFeel::drawComboBox(juce::Graphics& g, int width, int height, bool isButtonDown,
                                        int, int, int, int, juce::ComboBox& box) {
    const auto bounds = juce::Rectangle<float>(0.5f, 0.5f,
                                               static_cast<float>(width) - 1.0f,
                                               static_cast<float>(height) - 1.0f);
    const juce::Colour topCol = isButtonDown ? colour(0xFF2B2B29u) : colour(0xFF262624u);
    const juce::Colour botCol = colour(0xFF1A1A19u);
    juce::ColourGradient bgGrad(topCol, 0.0f, bounds.getY(),
                                botCol, 0.0f, bounds.getBottom(), false);
    g.setGradientFill(bgGrad);
    g.fillRoundedRectangle(bounds, ThemeTokens::kControlCornerRadius);

    g.setColour(box.hasKeyboardFocus(true) ? colour(ThemeTokens::kAccent) : colour(0xFF3E3D3Au));
    g.drawRoundedRectangle(bounds, ThemeTokens::kControlCornerRadius, box.hasKeyboardFocus(true) ? 1.4f : 1.0f);

    // Subtle downward chevron on the right.
    juce::Path arrow;
    const float cx = static_cast<float>(width) - 14.0f;
    const float cy = static_cast<float>(height) * 0.5f;
    arrow.startNewSubPath(cx - 4.0f, cy - 2.0f);
    arrow.lineTo(cx, cy + 2.5f);
    arrow.lineTo(cx + 4.0f, cy - 2.0f);
    g.setColour(colour(ThemeTokens::kTextSecondary));
    g.strokePath(arrow, juce::PathStrokeType(
                            1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void LumniVibeLookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& button,
                                                const juce::Colour&,
                                                bool shouldDrawButtonAsHighlighted,
                                                bool shouldDrawButtonAsDown) {
    const auto bounds = button.getLocalBounds().toFloat().reduced(0.5f);
    const bool isOn = button.getToggleState();

    if (isOn) {
        juce::Colour top = colour(0xFFF6A252u);
        juce::Colour bottom = colour(0xFFCE6A1Eu);
        if (shouldDrawButtonAsDown) {
            top = top.darker(0.08f);
            bottom = bottom.darker(0.08f);
        } else if (shouldDrawButtonAsHighlighted) {
            top = top.brighter(0.08f);
            bottom = bottom.brighter(0.06f);
        }
        juce::ColourGradient grad(top, 0.0f, bounds.getY(),
                                  bottom, 0.0f, bounds.getBottom(), false);
        g.setGradientFill(grad);
        g.fillRoundedRectangle(bounds, ThemeTokens::kControlCornerRadius);

        // Subtle warm inner glow & specular top edge.
        g.setColour(colour(0x40FFF0D8u));
        g.drawHorizontalLine(static_cast<int>(bounds.getY()) + 1,
                             bounds.getX() + 2.0f, bounds.getRight() - 2.0f);

        g.setColour(button.hasKeyboardFocus(true) ? colour(ThemeTokens::kOpticalAmber) : colour(0xFF9E4E12u));
        g.drawRoundedRectangle(bounds, ThemeTokens::kControlCornerRadius, 1.1f);
    } else {
        juce::Colour top = colour(0xFF2E2E2Cu);
        juce::Colour bottom = colour(0xFF20201Eu);
        if (shouldDrawButtonAsDown) {
            top = top.brighter(0.12f);
        } else if (shouldDrawButtonAsHighlighted) {
            top = top.brighter(0.06f);
        }
        juce::ColourGradient grad(top, 0.0f, bounds.getY(),
                                  bottom, 0.0f, bounds.getBottom(), false);
        g.setGradientFill(grad);
        g.fillRoundedRectangle(bounds, ThemeTokens::kControlCornerRadius);

        g.setColour(button.hasKeyboardFocus(true) ? colour(ThemeTokens::kAccent) : colour(0xFF43423Eu));
        g.drawRoundedRectangle(bounds, ThemeTokens::kControlCornerRadius,
                               button.hasKeyboardFocus(true) ? 1.4f : 1.0f);
    }
}

void LumniVibeLookAndFeel::drawButtonText(juce::Graphics& g, juce::TextButton& button,
                                          bool, bool) {
    const bool isOn = button.getToggleState();
    g.setColour(isOn ? colour(0xFF161513u)
                     : button.findColour(juce::TextButton::textColourOffId));
    g.setFont(makeFont(11.0f, true));
    g.drawFittedText(button.getButtonText(), button.getLocalBounds().reduced(4, 2),
                     juce::Justification::centred, 1, 0.85f);
}

void LumniVibeLookAndFeel::drawToggleButton(juce::Graphics& g, juce::ToggleButton& button,
                                            bool shouldDrawButtonAsHighlighted,
                                            bool shouldDrawButtonAsDown) {
    const auto style = button.getProperties().getWithDefault(kToggleStyleProperty, "phase_lock").toString();
    const bool isBypass = (style == "bypass");
    const bool isOn = button.getToggleState();
    const bool enabled = button.isEnabled();
    const auto bounds = button.getLocalBounds().toFloat();

    if (isBypass) {
        const juce::Point<float> switchCentre(bounds.getCentreX() - 9.0f, bounds.getCentreY());
        drawMetallicToggleSwitch(g, switchCentre, isOn, enabled,
                                 shouldDrawButtonAsHighlighted, shouldDrawButtonAsDown);

        // Amber status jewel next to the bypass switch.
        const juce::Point<float> ledCentre(switchCentre.x + 22.0f, switchCentre.y);
        constexpr float ledRadius = 3.8f;
        g.setColour(colour(0xFF2B2A27u));
        g.fillEllipse(ledCentre.x - ledRadius - 1.2f, ledCentre.y - ledRadius - 1.2f,
                      (ledRadius + 1.2f) * 2.0f, (ledRadius + 1.2f) * 2.0f);
        if (isOn && enabled) {
            g.setColour(colour(ThemeTokens::kAccent).withAlpha(0.45f));
            g.fillEllipse(ledCentre.x - 8.5f, ledCentre.y - 8.5f, 17.0f, 17.0f);
            g.setColour(colour(ThemeTokens::kOpticalAmber));
            g.fillEllipse(ledCentre.x - ledRadius, ledCentre.y - ledRadius,
                          ledRadius * 2.0f, ledRadius * 2.0f);
            g.setColour(colour(0xFFFFE5A8u));
            g.fillEllipse(ledCentre.x - ledRadius * 0.48f, ledCentre.y - ledRadius * 0.56f,
                          ledRadius * 0.85f, ledRadius * 0.85f);
        } else {
            g.setColour(colour(0xFF4F4C46u));
            g.fillEllipse(ledCentre.x - ledRadius, ledCentre.y - ledRadius,
                          ledRadius * 2.0f, ledRadius * 2.0f);
        }

        if (enabled && button.hasKeyboardFocus(true)) {
            g.setColour(colour(ThemeTokens::kAccent));
            g.drawRoundedRectangle(bounds.reduced(1.5f), 4.0f, 1.3f);
        }
        return;
    }

    // "phase_lock" inside the Tempo rack module: horizontal switch + label.
    const juce::Point<float> switchCentre(bounds.getX() + 18.0f, bounds.getCentreY() + 6.0f);
    drawMetallicToggleSwitch(g, switchCentre, isOn, enabled,
                             shouldDrawButtonAsHighlighted, shouldDrawButtonAsDown);

    // Small status jewel above the switch bushing.
    const juce::Point<float> ledCentre(switchCentre.x, switchCentre.y - 17.5f);
    constexpr float ledR = 3.2f;
    g.setColour(colour(0xFF121211u));
    g.fillEllipse(ledCentre.x - ledR - 1.0f, ledCentre.y - ledR - 1.0f,
                  (ledR + 1.0f) * 2.0f, (ledR + 1.0f) * 2.0f);
    if (isOn && enabled) {
        g.setColour(colour(ThemeTokens::kAccent).withAlpha(0.40f));
        g.fillEllipse(ledCentre.x - 7.0f, ledCentre.y - 7.0f, 14.0f, 14.0f);
        g.setColour(colour(ThemeTokens::kOpticalAmber));
        g.fillEllipse(ledCentre.x - ledR, ledCentre.y - ledR, ledR * 2.0f, ledR * 2.0f);
        g.setColour(colour(0xFFFFE5A8u));
        g.fillEllipse(ledCentre.x - ledR * 0.48f, ledCentre.y - ledR * 0.56f,
                      ledR * 0.85f, ledR * 0.85f);
    } else {
        g.setColour(colour(0xFF3E3C38u));
        g.fillEllipse(ledCentre.x - ledR, ledCentre.y - ledR, ledR * 2.0f, ledR * 2.0f);
    }

    const auto textArea = bounds.withTrimmedLeft(38.0f);
    g.setColour(colour(enabled ? ThemeTokens::kTextOnDarkBright : ThemeTokens::kTextSecondary));
    g.setFont(makeFont(11.0f, true));
    g.drawFittedText(button.getButtonText(), textArea.toNearestInt(),
                     juce::Justification::centredLeft, 2, 0.9f);

    if (enabled && button.hasKeyboardFocus(true)) {
        g.setColour(colour(ThemeTokens::kAccent));
        g.drawRoundedRectangle(bounds.reduced(1.0f), 4.0f, 1.3f);
    }
}

void LumniVibeLookAndFeel::drawMetallicToggleSwitch(juce::Graphics& g,
                                                    juce::Point<float> switchCentre,
                                                    bool isOn,
                                                    bool isEnabled,
                                                    bool highlighted,
                                                    bool isDown) const {
    constexpr float washerRadius = 11.5f;
    constexpr float nutRadius = 7.8f;

    // Outer recessed collar shadow.
    g.setColour(colour(0x990A0A09u));
    g.fillEllipse(switchCentre.x - washerRadius - 1.0f, switchCentre.y - washerRadius + 0.8f,
                  (washerRadius + 1.0f) * 2.0f, (washerRadius + 1.0f) * 2.0f);

    // Brushed outer washer ring.
    juce::ColourGradient washerGrad(colour(ThemeTokens::kSteelLight),
                                    switchCentre.x - washerRadius, switchCentre.y - washerRadius,
                                    colour(ThemeTokens::kSteelDark),
                                    switchCentre.x + washerRadius, switchCentre.y + washerRadius,
                                    false);
    g.setGradientFill(washerGrad);
    g.fillEllipse(switchCentre.x - washerRadius, switchCentre.y - washerRadius,
                  washerRadius * 2.0f, washerRadius * 2.0f);
    g.setColour(colour(0xFF4F4C46u));
    g.drawEllipse(switchCentre.x - washerRadius, switchCentre.y - washerRadius,
                  washerRadius * 2.0f, washerRadius * 2.0f, 0.8f);

    // Hexagonal mounting nut silhouette.
    juce::Path hex;
    for (int i = 0; i < 6; ++i) {
        const float a = juce::MathConstants<float>::pi / 6.0f
                      + static_cast<float>(i) * (juce::MathConstants<float>::twoPi / 6.0f);
        const auto pt = switchCentre.getPointOnCircumference(nutRadius, a);
        if (i == 0) hex.startNewSubPath(pt);
        else hex.lineTo(pt);
    }
    hex.closeSubPath();
    g.setColour(colour(0xFF5D5A53u));
    g.fillPath(hex);
    g.setColour(colour(0xFF282724u));
    g.strokePath(hex, juce::PathStrokeType(0.9f));

    // Dark recessed center bushing.
    constexpr float bushingRadius = 4.6f;
    g.setColour(colour(0xFF151514u));
    g.fillEllipse(switchCentre.x - bushingRadius, switchCentre.y - bushingRadius,
                  bushingRadius * 2.0f, bushingRadius * 2.0f);

    // Chrome/steel toggle bat lever angled left (OFF) or right (ON).
    const float tipDx = isOn ? 8.8f : -8.8f;
    const float tipDy = isDown ? -3.0f : -5.2f;
    const juce::Point<float> tip(switchCentre.x + tipDx, switchCentre.y + tipDy);

    // Lever drop shadow.
    g.setColour(colour(0x88080807u));
    g.drawLine(switchCentre.x + 1.0f, switchCentre.y + 1.5f,
               tip.x + 1.2f, tip.y + 2.2f, 4.2f);

    // Metallic bat body.
    juce::Colour leverTop = colour(highlighted ? 0xFFF2EDE4u : ThemeTokens::kSteelLight);
    if (!isEnabled) {
        leverTop = colour(ThemeTokens::kSteelMid);
    }
    juce::ColourGradient leverGrad(leverTop, switchCentre.x, switchCentre.y - 6.0f,
                                   colour(ThemeTokens::kSteelMid), tip.x, tip.y + 4.0f, false);
    g.setGradientFill(leverGrad);
    juce::Path bat;
    bat.startNewSubPath(switchCentre);
    bat.lineTo(tip);
    g.strokePath(bat, juce::PathStrokeType(
                          3.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Polished rounded bat tip cap.
    constexpr float tipCapR = 2.6f;
    g.setColour(leverTop);
    g.fillEllipse(tip.x - tipCapR, tip.y - tipCapR, tipCapR * 2.0f, tipCapR * 2.0f);
    g.setColour(colour(0xFF47453Fu));
    g.drawEllipse(tip.x - tipCapR, tip.y - tipCapR, tipCapR * 2.0f, tipCapR * 2.0f, 0.7f);
}

}  // namespace lumnivibe::ui
