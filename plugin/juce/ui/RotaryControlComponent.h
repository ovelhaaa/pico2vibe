#pragma once

#include <memory>

#include <JuceHeader.h>

namespace lumnivibe::ui {

class RotaryControlComponent final : public juce::Component {
public:
    enum class LayoutMode {
        TopLabel = 0,
        LeftLabel
    };

    struct Config {
        const char* paramId = "";
        const char* label = "";
        const char* suffix = "";
        int decimals = 2;
        int textBoxWidth = 84;
        int focusOrder = 1;
        LayoutMode layoutMode = LayoutMode::TopLabel;
    };

    RotaryControlComponent(juce::AudioProcessorValueTreeState& apvts, const Config& config);
    ~RotaryControlComponent() override = default;

    juce::Slider& slider() noexcept { return rotarySlider; }
    const juce::Slider& slider() const noexcept { return rotarySlider; }
    juce::Label& caption() noexcept { return captionLabel; }

    void setControlEnabled(bool enabled);
    void setTooltipText(const juce::String& text);

    void resized() override;

private:
    juce::Slider rotarySlider;
    juce::Label captionLabel;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    LayoutMode layoutMode = LayoutMode::TopLabel;
    bool controlEnabled = true;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(RotaryControlComponent)
};

}  // namespace lumnivibe::ui
