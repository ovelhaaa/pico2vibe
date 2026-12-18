#pragma once

#include <JuceHeader.h>

namespace lumnivibe::ui {

struct ThemeTokens {
    // Core Section 6 palette tokens.
    static constexpr juce::uint32 kChassis = 0xFFE8E3D7u;
    static constexpr juce::uint32 kPanel = 0xFF222222u;
    static constexpr juce::uint32 kKnob = 0xFF3A3A38u;
    static constexpr juce::uint32 kAccent = 0xFFE98632u;
    static constexpr juce::uint32 kOpticalAmber = 0xFFFFBC65u;
    static constexpr juce::uint32 kTextOnDark = 0xFFE8E3D7u;
    static constexpr juce::uint32 kTextOnDarkBright = 0xFFF2EEE4u;
    static constexpr juce::uint32 kTextOnLight = 0xFF242424u;
    static constexpr juce::uint32 kTextSecondary = 0xFFA9A49Au;
    static constexpr juce::uint32 kInactiveControl = 0xFF545454u;

    // Complementary warm neutral / industrial tones (no green, blue, or cyan).
    static constexpr juce::uint32 kChassisTop = 0xFFEDE8DCu;
    static constexpr juce::uint32 kChassisBottom = 0xFFE0DACDu;
    static constexpr juce::uint32 kChassisHighlight = 0xFFF7F4ECu;
    static constexpr juce::uint32 kChassisShadow = 0xFFB8B0A0u;
    static constexpr juce::uint32 kHeaderGrooveDark = 0xFFC2BBABu;
    static constexpr juce::uint32 kHeaderDivider = 0xFFC4BDB0u;
    static constexpr juce::uint32 kLetterboxBg = 0xFF1A1A19u;

    static constexpr juce::uint32 kPanelTop = 0xFF262625u;
    static constexpr juce::uint32 kPanelBottom = 0xFF1D1D1Cu;
    static constexpr juce::uint32 kPanelBorder = 0xFF343432u;
    static constexpr juce::uint32 kPanelDivider = 0xFF323230u;
    static constexpr juce::uint32 kRecessWell = 0xFF141413u;

    static constexpr juce::uint32 kKnobSkirt = 0xFF1A1A19u;
    static constexpr juce::uint32 kKnobCapHighlight = 0xFF474744u;
    static constexpr juce::uint32 kKnobCapShadow = 0xFF282826u;
    static constexpr juce::uint32 kKnobPointer = 0xFFF0EBE0u;
    static constexpr juce::uint32 kTickMajor = 0xFF9C968Bu;
    static constexpr juce::uint32 kTickMinor = 0xFF5E5B54u;

    static constexpr juce::uint32 kAccentLight = 0xFFF39C4Fu;
    static constexpr juce::uint32 kAccentDark = 0xFFC4681Eu;
    static constexpr juce::uint32 kPillBorder = 0xFFE08332u;
    static constexpr juce::uint32 kMeterHot = 0xFFD95826u;
    static constexpr juce::uint32 kFilamentCore = 0xFFFFE2A8u;
    static constexpr juce::uint32 kBrassLight = 0xFFA68754u;
    static constexpr juce::uint32 kBrassDark = 0xFF4D3B20u;
    static constexpr juce::uint32 kLdrCopper = 0xFFB5864Du;
    static constexpr juce::uint32 kBypassLabelActive = 0xFFC45B18u;

    static constexpr juce::uint32 kSteelLight = 0xFFD6D1C7u;
    static constexpr juce::uint32 kSteelMid = 0xFF7D7971u;
    static constexpr juce::uint32 kSteelDark = 0xFF2E2D2Au;

    // Logical layout dimensions and geometry tokens.
    static constexpr int kDesignWidth = 1000;
    static constexpr int kDesignHeight = 480;
    static constexpr int kHeaderHeight = 60;
    static constexpr int kFooterHeight = 32;
    static constexpr float kDisabledAlpha = 0.38f;
    static constexpr float kPanelCornerRadius = 6.0f;
    static constexpr float kControlCornerRadius = 4.0f;
};

inline juce::Colour colour(juce::uint32 argb) noexcept {
    return juce::Colour(argb);
}

inline juce::Font makeFont(float height, bool bold = false) {
    return juce::Font("Segoe UI", height, bold ? juce::Font::bold : juce::Font::plain);
}

inline void drawRackScrew(juce::Graphics& g, juce::Point<float> centre, float radius) {
    // Recessed bezel shadow around screw head.
    g.setColour(colour(0xFF121211u));
    g.fillEllipse(centre.x - radius - 1.0f, centre.y - radius - 1.0f,
                  (radius + 1.0f) * 2.0f, (radius + 1.0f) * 2.0f);

    juce::ColourGradient grad(colour(ThemeTokens::kSteelLight),
                              centre.x - radius * 0.6f, centre.y - radius * 0.6f,
                              colour(ThemeTokens::kSteelDark),
                              centre.x + radius * 0.8f, centre.y + radius * 0.8f,
                              false);
    g.setGradientFill(grad);
    g.fillEllipse(centre.x - radius, centre.y - radius, radius * 2.0f, radius * 2.0f);

    g.setColour(colour(0xFF56534Cu));
    g.drawEllipse(centre.x - radius, centre.y - radius, radius * 2.0f, radius * 2.0f, 0.8f);

    // Angled slotted screwdriver groove.
    const float slotLen = radius * 0.68f;
    const float dx = slotLen * 0.7071f;
    const float dy = -slotLen * 0.7071f;
    g.setColour(colour(0xFF1E1D1Bu));
    g.drawLine(centre.x - dx, centre.y - dy, centre.x + dx, centre.y + dy, 1.3f);
    g.setColour(colour(0x55FFFDF8u));
    g.drawLine(centre.x - dx + 0.5f, centre.y - dy + 0.8f,
               centre.x + dx + 0.5f, centre.y + dy + 0.8f, 0.6f);
}

inline void drawLumniVibeLogo(juce::Graphics& g, juce::Rectangle<float> bounds) {
    juce::Graphics::ScopedSaveState state(g);

    // Three slanted orange parallel bars ("///") on the left, matching the optical ray motif.
    const float cy = bounds.getCentreY();
    const float barHeight = 23.0f;
    const float barTop = cy - barHeight * 0.5f + 0.5f;
    const float barBottom = barTop + barHeight;
    const float barSlant = 6.0f;
    const float barWidth = 4.6f;
    const float barPitch = 8.0f;
    const float barsStartX = bounds.getX() + 1.0f;

    auto drawBars = [&](float ox, float oy) {
        for (int i = 0; i < 3; ++i) {
            const float bx = barsStartX + static_cast<float>(i) * barPitch + ox;
            juce::Path bar;
            bar.startNewSubPath(bx + barSlant, barTop + oy);
            bar.lineTo(bx + barSlant + barWidth, barTop + oy);
            bar.lineTo(bx + barWidth, barBottom + oy);
            bar.lineTo(bx, barBottom + oy);
            bar.closeSubPath();
            g.fillPath(bar);
        }
    };

    g.setColour(colour(0x22000000u));
    drawBars(0.6f, 0.9f);
    g.setColour(colour(ThemeTokens::kAccent));
    drawBars(0.0f, 0.0f);

    // Heavy lowercase italicized wordmark: "lumni" (dark graphite) + "vibe" (orange).
    auto logoFont = makeFont(34.5f, true).withExtraKerningFactor(-0.045f);
    const juce::String leftPart = "lumni";
    const juce::String rightPart = "vibe";
    const float leftWidth = logoFont.getStringWidthFloat(leftPart);
    const float rightWidth = logoFont.getStringWidthFloat(rightPart);

    const float textOriginX = barsStartX + barPitch * 2.0f + barSlant + barWidth + 7.5f;
    const float textHeight = 40.0f;
    const float textTop = cy - textHeight * 0.5f - 1.5f;

    // Apply subtle forward italic shear around the wordmark baseline centre.
    g.addTransform(juce::AffineTransform::shear(-0.16f, 0.0f)
                       .translated(textOriginX + 5.5f, textTop));

    g.setFont(logoFont);
    g.setColour(colour(0x22000000u));
    g.drawText(leftPart + rightPart,
               juce::Rectangle<float>(0.6f, 0.9f, leftWidth + rightWidth + 4.0f, textHeight),
               juce::Justification::centredLeft, false);

    g.setColour(colour(ThemeTokens::kTextOnLight));
    g.drawText(leftPart,
               juce::Rectangle<float>(0.0f, 0.0f, leftWidth + 2.0f, textHeight),
               juce::Justification::centredLeft, false);

    g.setColour(colour(ThemeTokens::kAccent));
    g.drawText(rightPart,
               juce::Rectangle<float>(leftWidth - 1.5f, 0.0f, rightWidth + 4.0f, textHeight),
               juce::Justification::centredLeft, false);
}

}  // namespace lumnivibe::ui
