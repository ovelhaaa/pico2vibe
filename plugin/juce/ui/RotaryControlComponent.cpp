#include "RotaryControlComponent.h"
#include "LumniVibeTheme.h"

namespace lumnivibe::ui {

RotaryControlComponent::RotaryControlComponent(juce::AudioProcessorValueTreeState& apvts,
                                               const Config& config)
    : layoutMode(config.layoutMode) {
    setInterceptsMouseClicks(false, true);
    setWantsKeyboardFocus(false);

    captionLabel.setText(config.label, juce::dontSendNotification);
    captionLabel.setJustificationType(
        layoutMode == LayoutMode::LeftLabel ? juce::Justification::centredRight
                                            : juce::Justification::centred);
    captionLabel.setColour(juce::Label::textColourId, colour(ThemeTokens::kTextOnDarkBright));
    captionLabel.setFont(makeFont(11.0f, true).withExtraKerningFactor(0.04f));
    captionLabel.setAccessible(false);
    addAndMakeVisible(captionLabel);

    rotarySlider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    rotarySlider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, config.textBoxWidth, 19);
    rotarySlider.setTextValueSuffix(config.suffix);
    rotarySlider.setRotaryParameters(juce::MathConstants<float>::pi * 1.25f,
                                     juce::MathConstants<float>::pi * 2.75f,
                                     true);

    rotarySlider.setColour(juce::Slider::textBoxBackgroundColourId, colour(ThemeTokens::kRecessWell));
    rotarySlider.setColour(juce::Slider::rotarySliderFillColourId, colour(ThemeTokens::kAccent));
    rotarySlider.setColour(juce::Slider::rotarySliderOutlineColourId, colour(ThemeTokens::kKnob));
    rotarySlider.setColour(juce::Slider::thumbColourId, colour(ThemeTokens::kKnobPointer));
    rotarySlider.setColour(juce::Slider::textBoxTextColourId, colour(ThemeTokens::kTextOnDarkBright));
    rotarySlider.setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);

    rotarySlider.setComponentID(config.paramId);
    rotarySlider.setName(config.label);
    rotarySlider.setTitle(config.label);
    rotarySlider.setDescription("Drag or use arrow keys; edit the value directly; double-click to reset");
    rotarySlider.setTooltip(juce::String(config.label) + " - double-click to reset to default");
    rotarySlider.setWantsKeyboardFocus(true);
    rotarySlider.setExplicitFocusOrder(config.focusOrder);
    addAndMakeVisible(rotarySlider);

    attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts, config.paramId, rotarySlider);

    // Apply compact precision after attachment creation so the attachment's range/listeners
    // are intact while retaining clean display precision and suffix formatting.
    rotarySlider.setNumDecimalPlacesToDisplay(config.decimals);
    rotarySlider.textFromValueFunction = [decimals = config.decimals](double value) {
        return juce::String(value, decimals);
    };
    rotarySlider.updateText();

    if (auto* parameter = apvts.getParameter(config.paramId)) {
        rotarySlider.setDoubleClickReturnValue(
            true, parameter->convertFrom0to1(parameter->getDefaultValue()));
    }
}

void RotaryControlComponent::setControlEnabled(bool enabled) {
    if (controlEnabled == enabled) return;
    controlEnabled = enabled;
    rotarySlider.setEnabled(enabled);
    rotarySlider.setAlpha(enabled ? 1.0f : ThemeTokens::kDisabledAlpha);
    captionLabel.setAlpha(enabled ? 1.0f : ThemeTokens::kDisabledAlpha);
}

void RotaryControlComponent::setTooltipText(const juce::String& text) {
    if (rotarySlider.getTooltip() != text) {
        rotarySlider.setTooltip(text);
    }
}

void RotaryControlComponent::resized() {
    auto area = getLocalBounds();
    if (area.isEmpty()) return;

    if (layoutMode == LayoutMode::LeftLabel) {
        constexpr int kLabelWidth = 58;
        constexpr int kGap = 6;
        captionLabel.setBounds(area.removeFromLeft(kLabelWidth).withTrimmedBottom(14));
        area.removeFromLeft(kGap);
        rotarySlider.setBounds(area);
    } else {
        constexpr int kLabelHeight = 15;
        captionLabel.setBounds(area.removeFromTop(kLabelHeight));
        rotarySlider.setBounds(area);
    }
}

}  // namespace lumnivibe::ui
