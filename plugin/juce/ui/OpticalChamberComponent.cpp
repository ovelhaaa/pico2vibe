#include "OpticalChamberComponent.h"
#include "LumniVibeBinaryData.h"
#include "LumniVibeTheme.h"

#include <cmath>

namespace lumnivibe::ui {
namespace {

// Measured circular corner radius of the photorealistic outer bezel (172 px / 936 px).
constexpr float kBezelCornerRadiusRatio = 0.184f;

// Minimum alpha delta that justifies scheduling a repaint (~half an 8-bit quantization step).
constexpr float kMinRepaintAlphaDelta = 1.0f / 512.0f;

}  // namespace

OpticalChamberComponent::OpticalChamberComponent() {
    setComponentID("optical_chamber");
    setName("Optical Chamber");
    setTitle("Optical chamber");
    setDescription("Photorealistic inspection window showing central incandescent lamp and four CdS photoresistors");
    setOpaque(false);
    setWantsKeyboardFocus(false);
    setAccessible(true);

    loadEmbeddedAssets();
}

float OpticalChamberComponent::sanitizeNormalizedValue(float value) noexcept {
    if (!std::isfinite(value)) {
        return 0.0f;
    }
    return juce::jlimit(0.0f, 1.0f, value);
}

bool OpticalChamberComponent::shouldRepaintForAlphaChange(float previousAlpha, float nextAlpha) noexcept {
    const float delta = std::abs(nextAlpha - previousAlpha);
    if (delta >= kMinRepaintAlphaDelta) {
        return true;
    }
    // Always repaint when snapping to or leaving exact endpoints 0.0 or 1.0.
    const bool prevEndpoint = (previousAlpha <= 0.0f || previousAlpha >= 1.0f);
    const bool nextEndpoint = (nextAlpha <= 0.0f || nextAlpha >= 1.0f);
    return (prevEndpoint != nextEndpoint) && (delta > 0.0f);
}

void OpticalChamberComponent::loadEmbeddedAssets() {
    offImage = juce::ImageCache::getFromMemory(
        lumnivibe::assets::optical_chamber_off_png,
        lumnivibe::assets::optical_chamber_off_pngSize);
    onImage = juce::ImageCache::getFromMemory(
        lumnivibe::assets::optical_chamber_on_png,
        lumnivibe::assets::optical_chamber_on_pngSize);
    rebuildGeometry();
}

void OpticalChamberComponent::requestVisualRepaint(float nextEffectiveAlpha) {
    lastRequestedRepaintAlpha = nextEffectiveAlpha;
    ++repaintRequestCount;
    repaint();
}

void OpticalChamberComponent::reloadEmbeddedAssets() {
    jassert(juce::MessageManager::existsAndIsCurrentThread());
    loadEmbeddedAssets();
    requestVisualRepaint(getEffectiveLampBrightness());
}

void OpticalChamberComponent::setChamberImages(juce::Image offLayer, juce::Image onLayer) {
    jassert(juce::MessageManager::existsAndIsCurrentThread());
    offImage = std::move(offLayer);
    onImage = std::move(onLayer);
    rebuildGeometry();
    requestVisualRepaint(getEffectiveLampBrightness());
}

bool OpticalChamberComponent::hasValidAssets() const noexcept {
    return offImage.isValid()
        && onImage.isValid()
        && offImage.getWidth() > 0
        && offImage.getHeight() > 0
        && offImage.getWidth() == onImage.getWidth()
        && offImage.getHeight() == onImage.getHeight();
}

juce::Point<int> OpticalChamberComponent::getAssetDimensions() const noexcept {
    if (!hasValidAssets()) {
        return {};
    }
    return { offImage.getWidth(), offImage.getHeight() };
}

float OpticalChamberComponent::getEffectiveLampBrightness() const noexcept {
    return visualState.bypassed ? 0.0f : visualState.lampBrightness;
}

void OpticalChamberComponent::setLampBrightness(float brightness) {
    jassert(juce::MessageManager::existsAndIsCurrentThread());
    visualState.lampBrightness = sanitizeNormalizedValue(brightness);
    const float nextEffective = getEffectiveLampBrightness();

    if (shouldRepaintForAlphaChange(lastRequestedRepaintAlpha, nextEffective)) {
        requestVisualRepaint(nextEffective);
    }
}

void OpticalChamberComponent::setBypassed(bool bypassed) {
    jassert(juce::MessageManager::existsAndIsCurrentThread());
    if (visualState.bypassed == bypassed) {
        return;
    }
    visualState.bypassed = bypassed;
    const float nextEffective = getEffectiveLampBrightness();

    if (shouldRepaintForAlphaChange(lastRequestedRepaintAlpha, nextEffective)) {
        requestVisualRepaint(nextEffective);
    }
}

void OpticalChamberComponent::setVisualState(const OpticalVisualState& state) {
    jassert(juce::MessageManager::existsAndIsCurrentThread());

    OpticalVisualState sanitized;
    sanitized.lampBrightness = sanitizeNormalizedValue(state.lampBrightness);
    for (size_t i = 0; i < sanitized.ldrConductance.size(); ++i) {
        sanitized.ldrConductance[i] = sanitizeNormalizedValue(state.ldrConductance[i]);
    }
    sanitized.bypassed = state.bypassed;
    visualState = sanitized;

    const float nextEffective = getEffectiveLampBrightness();
    if (shouldRepaintForAlphaChange(lastRequestedRepaintAlpha, nextEffective)) {
        requestVisualRepaint(nextEffective);
    }
}

void OpticalChamberComponent::resized() {
    rebuildGeometry();
}

void OpticalChamberComponent::rebuildGeometry() {
    targetBounds = {};
    windowClipPath.clear();
    bezelCornerRadius = 0.0f;

    const auto bounds = getLocalBounds().toFloat().reduced(1.0f);
    if (bounds.isEmpty()) {
        return;
    }

    if (!hasValidAssets()) {
        targetBounds = bounds;
        bezelCornerRadius = 10.0f;
        windowClipPath.addRoundedRectangle(targetBounds, bezelCornerRadius);
        return;
    }

    const float imgW = static_cast<float>(offImage.getWidth());
    const float imgH = static_cast<float>(offImage.getHeight());
    const float scale = juce::jmin(bounds.getWidth() / imgW, bounds.getHeight() / imgH);
    const float fitW = imgW * scale;
    const float fitH = imgH * scale;

    targetBounds = juce::Rectangle<float>(
        bounds.getCentreX() - fitW * 0.5f,
        bounds.getCentreY() - fitH * 0.5f,
        fitW,
        fitH);

    // Clip to the photorealistic bezel silhouette so the four black corner pixels
    // of the raster images blend cleanly into the matte rack panel without a second frame.
    bezelCornerRadius = fitH * kBezelCornerRadiusRatio;
    windowClipPath.addRoundedRectangle(targetBounds.reduced(0.5f), bezelCornerRadius);
}

void OpticalChamberComponent::paint(juce::Graphics& g) {
    if (targetBounds.isEmpty()) {
        return;
    }

    if (!hasValidAssets()) {
        g.setColour(colour(ThemeTokens::kRecessWell));
        g.fillRoundedRectangle(targetBounds, bezelCornerRadius);
        g.setColour(colour(ThemeTokens::kPanelBorder));
        g.drawRoundedRectangle(targetBounds.reduced(0.5f), bezelCornerRadius, 1.0f);
        return;
    }

    // Subtle grounded contact shadow beneath the photorealistic metallic bezel.
    g.setColour(colour(0x70050504u));
    g.fillRoundedRectangle(targetBounds.translated(0.0f, 1.0f), bezelCornerRadius);

    juce::Graphics::ScopedSaveState clipState(g);
    g.reduceClipRegion(windowClipPath);
    g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);

    // Lower layer: OFF image always drawn at 100% opacity.
    g.setOpacity(1.0f);
    g.drawImage(offImage, targetBounds, juce::RectanglePlacement::centred);

    // Upper layer: ON image linearly alpha-blended using identical geometry.
    const float alpha = getEffectiveLampBrightness();
    lastPaintedAlpha = alpha;
    lastRequestedRepaintAlpha = alpha;
    if (alpha > 0.0f) {
        g.setOpacity(alpha);
        g.drawImage(onImage, targetBounds, juce::RectanglePlacement::centred);
    }

    g.setOpacity(1.0f);
}

}  // namespace lumnivibe::ui
