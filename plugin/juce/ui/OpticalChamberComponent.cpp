#include "OpticalChamberComponent.h"
#include "LumniVibeTheme.h"

namespace lumnivibe::ui {

OpticalChamberComponent::OpticalChamberComponent() {
    setComponentID("optical_chamber");
    setName("Optical Chamber");
    setTitle("Optical chamber");
    setDescription("Static inspection window showing central incandescent lamp and four photoresistors");
    setWantsKeyboardFocus(false);
    setAccessible(true);
}

void OpticalChamberComponent::setLayerImage(LayerSlot slot, juce::Image image) {
    const size_t idx = static_cast<size_t>(slot);
    if (idx < layers.size()) {
        layers[idx] = std::move(image);
        repaint();
    }
}

void OpticalChamberComponent::clearLayerImages() {
    for (auto& img : layers) {
        img = {};
    }
    repaint();
}

void OpticalChamberComponent::setVisualState(const OpticalVisualState& state) noexcept {
    visualState = state;
}

void OpticalChamberComponent::resized() {
    rebuildGeometry();
}

void OpticalChamberComponent::rebuildGeometry() {
    const auto bounds = getLocalBounds().toFloat();
    if (bounds.isEmpty()) return;

    bezelBounds = bounds.reduced(3.0f, 2.0f);
    cavityBounds = bezelBounds.reduced(9.0f, 9.0f);

    const float cw = cavityBounds.getWidth();
    const float ch = cavityBounds.getHeight();
    const float cx = cavityBounds.getCentreX();
    const float cy = cavityBounds.getCentreY();

    lampCentre = { cx, cy + ch * 0.02f };
    ldrRadius = juce::jlimit(18.0f, 34.0f, juce::jmin(cw, ch) * 0.145f);
    bulbWidth = juce::jlimit(32.0f, 52.0f, cw * 0.125f);
    bulbHeight = juce::jlimit(64.0f, 108.0f, ch * 0.46f);

    const float ldrOffsetX = cw * 0.255f;
    const float ldrOffsetY = ch * 0.235f;
    ldrCentres = {
        juce::Point<float>(cx - ldrOffsetX, cy - ldrOffsetY),
        juce::Point<float>(cx - ldrOffsetX, cy + ldrOffsetY),
        juce::Point<float>(cx + ldrOffsetX, cy - ldrOffsetY),
        juce::Point<float>(cx + ldrOffsetX, cy + ldrOffsetY)
    };

    // Build bulb glass silhouette.
    bulbGlassPath.clear();
    const float halfW = bulbWidth * 0.5f;
    const float topY = lampCentre.y - bulbHeight * 0.52f;
    const float baseTopY = lampCentre.y + bulbHeight * 0.28f;
    bulbGlassPath.startNewSubPath(cx - halfW * 0.78f, baseTopY);
    bulbGlassPath.lineTo(cx - halfW, lampCentre.y - bulbHeight * 0.18f);
    bulbGlassPath.cubicTo(cx - halfW, topY,
                          cx + halfW, topY,
                          cx + halfW, lampCentre.y - bulbHeight * 0.18f);
    bulbGlassPath.lineTo(cx + halfW * 0.78f, baseTopY);
    bulbGlassPath.closeSubPath();

    // Build coiled filament helix inside glass dome.
    filamentPath.clear();
    const float filTop = lampCentre.y - bulbHeight * 0.26f;
    const float filBottom = lampCentre.y + bulbHeight * 0.04f;
    const float filHalfW = bulbWidth * 0.22f;
    constexpr int coils = 6;
    const float stepY = (filBottom - filTop) / static_cast<float>(coils * 2);
    filamentPath.startNewSubPath(cx - filHalfW * 0.55f, baseTopY - 2.0f);
    filamentPath.lineTo(cx - filHalfW * 0.55f, filBottom);
    for (int i = 0; i < coils; ++i) {
        const float y1 = filBottom - static_cast<float>(i * 2 + 1) * stepY;
        const float y2 = filBottom - static_cast<float>(i * 2 + 2) * stepY;
        filamentPath.cubicTo(cx + filHalfW, y1 + stepY * 0.25f,
                             cx + filHalfW, y1 - stepY * 0.25f,
                             cx - filHalfW * 0.85f, y2);
    }
    filamentPath.lineTo(cx + filHalfW * 0.55f, filTop);
    filamentPath.lineTo(cx + filHalfW * 0.55f, baseTopY - 2.0f);

    // Curved specular glare near top of the inspection glass window.
    glassGlarePath.clear();
    const float gx = cavityBounds.getX() + 14.0f;
    const float gw = cavityBounds.getWidth() - 28.0f;
    const float gy = cavityBounds.getY() + 7.0f;
    glassGlarePath.startNewSubPath(gx, gy + 8.0f);
    glassGlarePath.quadraticTo(gx + gw * 0.5f, gy - 4.0f, gx + gw, gy + 8.0f);

    // Build serpentine CdS photoresistor tracks for all 4 cells.
    for (size_t idx = 0; idx < ldrCentres.size(); ++idx) {
        auto& path = ldrSerpentinePaths[idx];
        path.clear();
        const auto c = ldrCentres[idx];
        const float r = ldrRadius * 0.70f;
        constexpr int tracks = 7;
        const float trackStep = (r * 1.48f) / static_cast<float>(tracks - 1);
        const float startY = c.y - r * 0.74f;
        for (int row = 0; row < tracks; ++row) {
            const float y = startY + static_cast<float>(row) * trackStep;
            const float dy = y - c.y;
            const float halfChord = std::sqrt(juce::jmax(1.0f, r * r - dy * dy)) * 0.88f;
            const float xLeft = c.x - halfChord;
            const float xRight = c.x + halfChord;
            if (row == 0) {
                path.startNewSubPath(xLeft, y);
                path.lineTo(xRight, y);
            } else if (row % 2 == 1) {
                path.lineTo(xRight, y);
                path.lineTo(xLeft, y);
            } else {
                path.lineTo(xLeft, y);
                path.lineTo(xRight, y);
            }
        }
    }
}

void OpticalChamberComponent::paint(juce::Graphics& g) {
    if (bezelBounds.isEmpty()) return;

    // UI-2 hook: if raster assets are attached, compose layers in order; otherwise render procedural placeholder.
    bool hasAnyLayer = false;
    for (const auto& img : layers) {
        if (img.isValid()) {
            hasAnyLayer = true;
            break;
        }
    }

    if (!hasAnyLayer) {
        paintProceduralChamber(g);
        return;
    }

    g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
    for (size_t i = 0; i < layers.size(); ++i) {
        if (layers[i].isValid()) {
            g.drawImage(layers[i], cavityBounds, juce::RectanglePlacement::stretchToFit);
        }
    }
}

void OpticalChamberComponent::paintProceduralChamber(juce::Graphics& g) const {
    // Recessed metallic outer bezel frame.
    constexpr float outerCorner = 11.0f;
    g.setColour(colour(0xFF10100Fu));
    g.fillRoundedRectangle(bezelBounds, outerCorner);

    juce::ColourGradient bezelGrad(colour(0xFF3E3D39u), 0.0f, bezelBounds.getY(),
                                   colour(0xFF181816u), 0.0f, bezelBounds.getBottom(), false);
    g.setGradientFill(bezelGrad);
    g.fillRoundedRectangle(bezelBounds.reduced(1.0f), outerCorner - 1.0f);

    g.setColour(colour(0xFF56534Cu));
    g.drawRoundedRectangle(bezelBounds.reduced(1.2f), outerCorner - 1.0f, 1.0f);

    // Interior recessed dark optical cavity.
    constexpr float innerCorner = 7.0f;
    g.setColour(colour(0xFF0A0908u));
    g.fillRoundedRectangle(cavityBounds, innerCorner);

    {
        juce::Graphics::ScopedSaveState clipState(g);
        juce::Path clipPath;
        clipPath.addRoundedRectangle(cavityBounds, innerCorner);
        g.reduceClipRegion(clipPath);

        // Subtle dark PCB substrate & static warm optical ambience centered on the bulb.
        const float glowRadius = juce::jmax(cavityBounds.getWidth(), cavityBounds.getHeight()) * 0.56f;
        const float brightness = visualState.bypassed ? 0.25f : visualState.lampBrightness;
        juce::ColourGradient chamberGlow(
            colour(ThemeTokens::kAccent).withAlpha(0.24f * brightness),
            lampCentre.x, lampCentre.y - 6.0f,
            colour(0xFF0B0A09u),
            lampCentre.x + glowRadius, lampCentre.y + glowRadius * 0.6f,
            true);
        g.setGradientFill(chamberGlow);
        g.fillRect(cavityBounds);

        // Discreet vintage PCB trace lines connecting the central lamp to the four LDRs.
        g.setColour(colour(0xFF352819u));
        for (const auto& centre : ldrCentres) {
            const float midX = (lampCentre.x + centre.x) * 0.5f;
            g.drawLine(lampCentre.x, centre.y, midX, centre.y, 1.4f);
            g.drawLine(midX, centre.y, centre.x, centre.y, 1.4f);
            g.fillEllipse(midX - 2.2f, centre.y - 2.2f, 4.4f, 4.4f);
        }

        // Static discrete axial resistors flanking the lamp (industrial optical module detail).
        auto drawResistor = [&](juce::Point<float> pos) {
            const auto body = juce::Rectangle<float>(pos.x - 3.5f, pos.y - 9.0f, 7.0f, 18.0f);
            g.setColour(colour(0xFF6B655Cu));
            g.drawLine(pos.x, pos.y - 14.0f, pos.x, pos.y + 14.0f, 1.2f);
            g.setColour(colour(0xFF7D5838u));
            g.fillRoundedRectangle(body, 2.5f);
            g.setColour(colour(ThemeTokens::kAccent));
            g.fillRect(body.getX(), body.getY() + 3.5f, body.getWidth(), 2.0f);
            g.setColour(colour(0xFF282019u));
            g.fillRect(body.getX(), body.getY() + 8.0f, body.getWidth(), 2.0f);
            g.setColour(colour(ThemeTokens::kBrassLight));
            g.fillRect(body.getX(), body.getY() + 12.5f, body.getWidth(), 2.0f);
        };
        const float resOffsetX = cavityBounds.getWidth() * 0.135f;
        const float resOffsetY = cavityBounds.getHeight() * 0.18f;
        drawResistor({ lampCentre.x - resOffsetX, lampCentre.y - resOffsetY });
        drawResistor({ lampCentre.x + resOffsetX, lampCentre.y - resOffsetY });

        // Four CdS LDR cells surrounding the central bulb.
        for (size_t i = 0; i < ldrCentres.size(); ++i) {
            paintLdrCell(g, i);
        }

        // Central incandescent bulb + brass base.
        paintCentralLamp(g);

        // Glass window specular highlight & perimeter shadow vignette.
        g.setColour(colour(0x28FFF8EEu));
        g.strokePath(glassGlarePath, juce::PathStrokeType(2.2f, juce::PathStrokeType::curved,
                                                          juce::PathStrokeType::rounded));
        g.setColour(colour(0x88040404u));
        g.drawRoundedRectangle(cavityBounds.reduced(0.5f), innerCorner, 3.0f);
    }

    // Inner glass bezel rim & four small inspection bezel screws.
    g.setColour(colour(0xFF1A1917u));
    g.drawRoundedRectangle(cavityBounds, innerCorner, 1.5f);

    const float bx1 = bezelBounds.getX() + 6.0f;
    const float bx2 = bezelBounds.getRight() - 6.0f;
    const float by1 = bezelBounds.getY() + 6.0f;
    const float by2 = bezelBounds.getBottom() - 6.0f;
    for (const auto pt : { juce::Point<float>(bx1, by1), juce::Point<float>(bx2, by1),
                           juce::Point<float>(bx1, by2), juce::Point<float>(bx2, by2) }) {
        drawRackScrew(g, pt, 2.7f);
    }
}

void OpticalChamberComponent::paintLdrCell(juce::Graphics& g, size_t index) const {
    const auto c = ldrCentres[index];
    const float r = ldrRadius;

    // Grounded mounting shadow.
    g.setColour(colour(0xAA050404u));
    g.fillEllipse(c.x - r - 1.5f, c.y - r + 1.5f, (r + 1.5f) * 2.0f, (r + 1.5f) * 2.0f);

    // Machined brass housing collar.
    juce::ColourGradient collarGrad(colour(ThemeTokens::kBrassLight), c.x - r, c.y - r,
                                    colour(ThemeTokens::kBrassDark), c.x + r, c.y + r, false);
    g.setGradientFill(collarGrad);
    g.fillEllipse(c.x - r, c.y - r, r * 2.0f, r * 2.0f);

    // Warm ceramic substrate disc.
    const float waferR = r * 0.80f;
    g.setColour(colour(0xFF281D13u));
    g.fillEllipse(c.x - waferR, c.y - waferR, waferR * 2.0f, waferR * 2.0f);
    g.setColour(colour(0xFF473523u));
    g.drawEllipse(c.x - waferR, c.y - waferR, waferR * 2.0f, waferR * 2.0f, 1.0f);

    // Serpentine CdS photoresistor trace + solder terminal pads.
    g.setColour(colour(ThemeTokens::kLdrCopper));
    g.strokePath(ldrSerpentinePaths[index],
                 juce::PathStrokeType(1.7f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour(colour(0xFF6B5338u));
    g.fillEllipse(c.x - waferR * 0.72f, c.y - waferR * 0.14f, 4.0f, 4.0f);
    g.fillEllipse(c.x + waferR * 0.72f - 4.0f, c.y - waferR * 0.14f, 4.0f, 4.0f);
}

void OpticalChamberComponent::paintCentralLamp(juce::Graphics& g) const {
    const float cx = lampCentre.x;
    const float cy = lampCentre.y;
    const float brightness = visualState.bypassed ? 0.25f : visualState.lampBrightness;

    // Static soft warm amber filament halo (no animation in UI-1).
    const float haloR = bulbWidth * 1.45f;
    juce::ColourGradient halo(colour(ThemeTokens::kOpticalAmber).withAlpha(0.32f * brightness),
                              cx, cy - bulbHeight * 0.10f,
                              colour(0x00E98632u),
                              cx + haloR, cy + haloR * 0.7f, true);
    g.setGradientFill(halo);
    g.fillEllipse(cx - haloR, cy - bulbHeight * 0.10f - haloR, haloR * 2.0f, haloR * 2.0f);

    // Glass dome silhouette.
    g.setColour(colour(0x28FFCC88u));
    g.fillPath(bulbGlassPath);

    // Filament stem leads & coiled filament.
    g.setColour(colour(0xFF8C7D6Cu));
    g.drawLine(cx - bulbWidth * 0.12f, cy + bulbHeight * 0.04f,
               cx - bulbWidth * 0.12f, cy + bulbHeight * 0.28f, 1.3f);
    g.drawLine(cx + bulbWidth * 0.12f, cy - bulbHeight * 0.26f,
               cx + bulbWidth * 0.12f, cy + bulbHeight * 0.28f, 1.3f);

    // Warm filament glow stroke + bright core stroke.
    g.setColour(colour(ThemeTokens::kAccent).withAlpha(0.85f * brightness));
    g.strokePath(filamentPath, juce::PathStrokeType(4.2f, juce::PathStrokeType::curved,
                                                    juce::PathStrokeType::rounded));
    g.setColour(colour(ThemeTokens::kFilamentCore).withAlpha(0.95f * brightness));
    g.strokePath(filamentPath, juce::PathStrokeType(1.7f, juce::PathStrokeType::curved,
                                                    juce::PathStrokeType::rounded));

    // Glass envelope highlight rim.
    g.setColour(colour(0x70FFEBD0u));
    g.strokePath(bulbGlassPath, juce::PathStrokeType(1.3f));

    // Machined brass lamp socket collar & mounting flange.
    const float baseTopY = cy + bulbHeight * 0.26f;
    const auto socketRect = juce::Rectangle<float>(
        cx - bulbWidth * 0.44f, baseTopY, bulbWidth * 0.88f, bulbHeight * 0.17f);
    juce::ColourGradient socketGrad(colour(ThemeTokens::kBrassLight), socketRect.getX(), socketRect.getY(),
                                    colour(ThemeTokens::kBrassDark), socketRect.getRight(), socketRect.getBottom(),
                                    false);
    g.setGradientFill(socketGrad);
    g.fillRoundedRectangle(socketRect, 2.5f);
    g.setColour(colour(0xFF332613u));
    g.drawRoundedRectangle(socketRect, 2.5f, 1.0f);

    const auto flangeRect = juce::Rectangle<float>(
        cx - bulbWidth * 0.62f, socketRect.getBottom() - 1.0f, bulbWidth * 1.24f, bulbHeight * 0.12f);
    g.setGradientFill(socketGrad);
    g.fillRoundedRectangle(flangeRect, 3.0f);
    g.setColour(colour(0xFF2B2010u));
    g.drawRoundedRectangle(flangeRect, 3.0f, 1.0f);
}

}  // namespace lumnivibe::ui
