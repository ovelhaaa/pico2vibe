#include "StereoMeterComponent.h"
#include "LumniVibeTheme.h"

namespace lumnivibe::ui {

StereoMeterComponent::StereoMeterComponent() {
    setInterceptsMouseClicks(false, false);
    setWantsKeyboardFocus(false);

    for (auto* label : { &meterLeftLabel, &meterRightLabel }) {
        label->setText("", juce::dontSendNotification);
        label->setJustificationType(juce::Justification::centredLeft);
        label->setColour(juce::Label::textColourId, colour(ThemeTokens::kTextOnDark));
        label->setFont(makeFont(11.0f, true));
        addAndMakeVisible(label);
    }
    meterLeftLabel.setTitle("Left output peak");
    meterRightLabel.setTitle("Right output peak");
    meterLeftLabel.setDescription("Peak -100.0 dBFS");
    meterRightLabel.setDescription("Peak -100.0 dBFS");
}

void StereoMeterComponent::updateLevels(float rawLeft, float rawRight) {
    constexpr float kDecay = 0.82f;
    float nextLeft = juce::jlimit(0.0f, 1.0f, juce::jmax(rawLeft, meterLeft * kDecay));
    float nextRight = juce::jlimit(0.0f, 1.0f, juce::jmax(rawRight, meterRight * kDecay));
    if (nextLeft < 1.0e-5f) nextLeft = 0.0f;
    if (nextRight < 1.0e-5f) nextRight = 0.0f;

    const bool changed = std::abs(nextLeft - lastNotifiedLeft) > 1.0e-4f
                      || std::abs(nextRight - lastNotifiedRight) > 1.0e-4f;
    meterLeft = nextLeft;
    meterRight = nextRight;

    if (changed) {
        lastNotifiedLeft = meterLeft;
        lastNotifiedRight = meterRight;
        meterLeftLabel.setDescription(
            "Peak " + juce::String(juce::Decibels::gainToDecibels(meterLeft, -100.0f), 1) + " dBFS");
        meterRightLabel.setDescription(
            "Peak " + juce::String(juce::Decibels::gainToDecibels(meterRight, -100.0f), 1) + " dBFS");
        repaint();
    }
}

void StereoMeterComponent::resized() {
    auto area = getLocalBounds().reduced(2, 4);
    const int midY = area.getCentreY();
    constexpr int barHeight = 18;
    constexpr int gap = 8;

    leftBarBounds = area.withY(midY - gap / 2 - barHeight).withHeight(barHeight);
    rightBarBounds = area.withY(midY + gap / 2).withHeight(barHeight);

    meterLeftLabel.setBounds(leftBarBounds.getX(), leftBarBounds.getY(), 16, barHeight);
    meterRightLabel.setBounds(rightBarBounds.getX(), rightBarBounds.getY(), 16, barHeight);
}

void StereoMeterComponent::paint(juce::Graphics& g) {
    drawSegmentedBar(g, leftBarBounds, meterLeft, "L");
    drawSegmentedBar(g, rightBarBounds, meterRight, "R");
}

void StereoMeterComponent::drawSegmentedBar(juce::Graphics& g,
                                            const juce::Rectangle<int>& bounds,
                                            float level,
                                            const juce::String& channelText) const {
    if (bounds.isEmpty()) return;

    auto row = bounds;
    const auto labelArea = row.removeFromLeft(18);
    g.setColour(colour(ThemeTokens::kTextOnDark));
    g.setFont(makeFont(11.0f, true));
    g.drawText(channelText, labelArea, juce::Justification::centredLeft);

    const auto meterWell = row.toFloat().reduced(0.0f, 1.5f);
    g.setColour(colour(ThemeTokens::kRecessWell));
    g.fillRoundedRectangle(meterWell, 2.5f);
    g.setColour(colour(0xFF353430u));
    g.drawRoundedRectangle(meterWell, 2.5f, 1.0f);

    const auto inner = meterWell.reduced(3.0f, 2.5f);
    constexpr int kSegments = 28;
    constexpr float kSegmentGap = 2.0f;
    const float segWidth = (inner.getWidth() - kSegmentGap * static_cast<float>(kSegments - 1))
                         / static_cast<float>(kSegments);
    if (segWidth <= 1.0f) return;

    const int litCount = juce::roundToInt(
        juce::jlimit(0.0f, 1.0f, level) * static_cast<float>(kSegments));

    for (int i = 0; i < kSegments; ++i) {
        const float sx = inner.getX() + static_cast<float>(i) * (segWidth + kSegmentGap);
        const auto segRect = juce::Rectangle<float>(sx, inner.getY(), segWidth, inner.getHeight());
        const bool isLit = (i < litCount);

        if (!isLit) {
            g.setColour(colour(0xFF2B2A27u));
            g.fillRoundedRectangle(segRect, 1.0f);
            continue;
        }

        const float frac = static_cast<float>(i + 1) / static_cast<float>(kSegments);
        juce::Colour segColour = colour(ThemeTokens::kOpticalAmber);
        if (frac > 0.90f) {
            segColour = colour(ThemeTokens::kMeterHot);
        } else if (frac > 0.72f) {
            segColour = colour(ThemeTokens::kAccent);
        }
        g.setColour(segColour);
        g.fillRoundedRectangle(segRect, 1.0f);
    }
}

}  // namespace lumnivibe::ui
