#pragma once

#include <array>

#include <JuceHeader.h>

namespace lumnivibe::ui {

class RackPanelComponent final : public juce::Component {
public:
    explicit RackPanelComponent(const juce::String& title, int headerBarHeight = 28);
    ~RackPanelComponent() override = default;

    void setTitleText(const juce::String& newTitle);
    void setVerticalDividers(int x1, int x2 = -1);
    juce::Rectangle<int> getContentBounds() const noexcept;

    void paint(juce::Graphics& g) override;

private:
    juce::String titleText;
    int headerHeight = 28;
    std::array<int, 2> dividerXs { -1, -1 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(RackPanelComponent)
};

}  // namespace lumnivibe::ui
