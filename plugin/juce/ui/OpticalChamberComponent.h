#pragma once

#include <array>
#include <cstdint>

#include <JuceHeader.h>

namespace lumnivibe::ui {

class OpticalChamberComponent final : public juce::Component {
public:
    // Strictly observational UI-3 contract.
    // The DSP/processor remains the sole owner of optical model evolution;
    // this component only renders the latest snapshot passed on the message thread.
    struct OpticalVisualState {
        float lampBrightness = 0.0f;
        std::array<float, 4> ldrConductance { 0.0f, 0.0f, 0.0f, 0.0f };
        bool bypassed = false;
    };

    OpticalChamberComponent();
    ~OpticalChamberComponent() override = default;

    // Normalized lamp brightness API [0.0, 1.0]. Non-finite values map to 0.0.
    // Triggers a repaint only when the effective compositing alpha changes meaningfully.
    void setLampBrightness(float brightness);
    float getLampBrightness() const noexcept { return visualState.lampBrightness; }
    float getEffectiveLampBrightness() const noexcept;

    void setBypassed(bool bypassed);
    bool isBypassed() const noexcept { return visualState.bypassed; }

    void setVisualState(const OpticalVisualState& state);
    const OpticalVisualState& getVisualState() const noexcept { return visualState; }

    bool hasValidAssets() const noexcept;
    juce::Point<int> getAssetDimensions() const noexcept;
    juce::Rectangle<float> getRenderedChamberBounds() const noexcept { return targetBounds; }

    // Diagnostic/test hooks for inspecting custom layers or reloading embedded assets.
    void setChamberImages(juce::Image offLayer, juce::Image onLayer);
    void reloadEmbeddedAssets();
    uint64_t getRepaintRequestCountForTesting() const noexcept { return repaintRequestCount; }
    float getLastPaintedAlphaForTesting() const noexcept { return lastPaintedAlpha; }
    float getLastRequestedRepaintAlphaForTesting() const noexcept { return lastRequestedRepaintAlpha; }

    void resized() override;
    void paint(juce::Graphics& g) override;

private:
    static float sanitizeNormalizedValue(float value) noexcept;
    static bool shouldRepaintForAlphaChange(float previousAlpha, float nextAlpha) noexcept;

    void loadEmbeddedAssets();
    void rebuildGeometry();
    void requestVisualRepaint(float nextEffectiveAlpha);

    juce::Image offImage;
    juce::Image onImage;
    OpticalVisualState visualState {};

    // Track the last alpha for which a repaint was requested/painted so
    // sequences of sub-threshold (< 1/512) increments accumulate properly.
    float lastRequestedRepaintAlpha = 0.0f;
    float lastPaintedAlpha = 0.0f;
    uint64_t repaintRequestCount = 0u;

    // Cached placement and clip path rebuilt only on resize or asset change
    // for zero-allocation rendering in paint().
    juce::Rectangle<float> targetBounds;
    juce::Path windowClipPath;
    float bezelCornerRadius = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OpticalChamberComponent)
};

}  // namespace lumnivibe::ui
