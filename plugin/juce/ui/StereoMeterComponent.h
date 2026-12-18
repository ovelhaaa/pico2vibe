#pragma once

#include <JuceHeader.h>

namespace lumnivibe::ui {

class StereoMeterComponent final : public juce::Component {
public:
    StereoMeterComponent();
    ~StereoMeterComponent() override = default;

    void updateLevels(float rawLeft, float rawRight);

    float getLeftLevel() const noexcept { return meterLeft; }
    float getRightLevel() const noexcept { return meterRight; }

    void resized() override;
    void paint(juce::Graphics& g) override;

private:
    float meterLeft = 0.0f;
    float meterRight = 0.0f;
    float lastNotifiedLeft = 0.0f;
    float lastNotifiedRight = 0.0f;
    juce::Label meterLeftLabel;
    juce::Label meterRightLabel;
    juce::Rectangle<int> leftBarBounds;
    juce::Rectangle<int> rightBarBounds;

    void drawSegmentedBar(juce::Graphics& g,
                          const juce::Rectangle<int>& bounds,
                          float level,
                          const juce::String& channelText) const;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(StereoMeterComponent)
};

}  // namespace lumnivibe::ui
