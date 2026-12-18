#include "RackPanelComponent.h"
#include "LumniVibeTheme.h"

namespace lumnivibe::ui {

RackPanelComponent::RackPanelComponent(const juce::String& title, int headerBarHeight)
    : titleText(title.toUpperCase()),
      headerHeight(headerBarHeight) {
    setInterceptsMouseClicks(false, true);
    setWantsKeyboardFocus(false);
    setAccessible(false);
}

void RackPanelComponent::setTitleText(const juce::String& newTitle) {
    const auto upper = newTitle.toUpperCase();
    if (titleText != upper) {
        titleText = upper;
        repaint();
    }
}

void RackPanelComponent::setVerticalDividers(int x1, int x2) {
    dividerXs = { x1, x2 };
    repaint();
}

juce::Rectangle<int> RackPanelComponent::getContentBounds() const noexcept {
    return getLocalBounds()
        .withTrimmedTop(headerHeight)
        .reduced(10, 6);
}

void RackPanelComponent::paint(juce::Graphics& g) {
    const auto outer = getLocalBounds().toFloat();
    if (outer.isEmpty()) return;

    // Subtle recessed bezel highlight/shadow against off-white chassis.
    g.setColour(colour(0x38000000u));
    g.fillRoundedRectangle(outer.translated(0.0f, 1.0f), ThemeTokens::kPanelCornerRadius);

    const auto panelRect = outer.reduced(0.5f);
    juce::ColourGradient panelGrad(colour(ThemeTokens::kPanelTop), 0.0f, panelRect.getY(),
                                   colour(ThemeTokens::kPanelBottom), 0.0f, panelRect.getBottom(),
                                   false);
    g.setGradientFill(panelGrad);
    g.fillRoundedRectangle(panelRect, ThemeTokens::kPanelCornerRadius);

    // Inner industrial border rim.
    g.setColour(colour(ThemeTokens::kPanelBorder));
    g.drawRoundedRectangle(panelRect, ThemeTokens::kPanelCornerRadius, 1.1f);

    // Four discreet corner rack screws.
    constexpr float screwInset = 10.5f;
    constexpr float screwRadius = 3.9f;
    drawRackScrew(g, { screwInset, screwInset }, screwRadius);
    drawRackScrew(g, { outer.getRight() - screwInset, screwInset }, screwRadius);
    drawRackScrew(g, { screwInset, outer.getBottom() - screwInset }, screwRadius);
    drawRackScrew(g, { outer.getRight() - screwInset, outer.getBottom() - screwInset }, screwRadius);

    // Module title + crisp orange accent rule in the panel header.
    const auto titleFont = makeFont(11.5f, true).withExtraKerningFactor(0.08f);
    g.setFont(titleFont);
    const float titleLeft = 22.0f;
    const float titleWidth = titleFont.getStringWidthFloat(titleText);
    const float headerMidY = 14.5f;

    g.setColour(colour(ThemeTokens::kTextOnDark));
    g.drawText(titleText,
               juce::Rectangle<float>(titleLeft, 5.0f, titleWidth + 6.0f, 19.0f),
               juce::Justification::centredLeft, false);

    const float lineStartX = titleLeft + titleWidth + 10.0f;
    const float lineEndX = outer.getRight() - 22.0f;
    if (lineEndX > lineStartX + 8.0f) {
        g.setColour(colour(ThemeTokens::kAccent));
        g.fillRect(lineStartX, headerMidY - 0.8f, lineEndX - lineStartX, 1.8f);
    }

    // Optional interior vertical section dividers.
    const float divTop = static_cast<float>(headerHeight) + 6.0f;
    const float divBottom = outer.getBottom() - 10.0f;
    if (divBottom > divTop) {
        g.setColour(colour(ThemeTokens::kPanelDivider));
        for (const int dx : dividerXs) {
            if (dx > 0 && static_cast<float>(dx) < outer.getWidth() - 1.0f) {
                g.fillRect(static_cast<float>(dx), divTop, 1.0f, divBottom - divTop);
            }
        }
    }
}

}  // namespace lumnivibe::ui
