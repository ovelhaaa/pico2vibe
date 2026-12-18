#pragma once

#include <array>

#include <JuceHeader.h>

namespace lumnivibe::ui {

class OpticalChamberComponent final : public juce::Component {
public:
    enum class LayerSlot {
        Background = 0,
        LdrCells,
        LampBase,
        LampBulb,
        GlowOverlay,
        GlassOverlay,
        Count
    };

    // Strictly observational UI-3 contract; remains static in UI-1.
    struct OpticalVisualState {
        float lampBrightness = 0.72f;
        std::array<float, 4> ldrConductance { 0.5f, 0.5f, 0.5f, 0.5f };
        bool bypassed = false;
    };

    OpticalChamberComponent();
    ~OpticalChamberComponent() override = default;

    void setLayerImage(LayerSlot slot, juce::Image image);
    void clearLayerImages();
    void setVisualState(const OpticalVisualState& state) noexcept;
    const OpticalVisualState& getVisualState() const noexcept { return visualState; }

    void resized() override;
    void paint(juce::Graphics& g) override;

private:
    std::array<juce::Image, static_cast<size_t>(LayerSlot::Count)> layers;
    OpticalVisualState visualState {};

    // Cached static vector geometry rebuilt only on resize for zero-allocation painting.
    juce::Rectangle<float> bezelBounds;
    juce::Rectangle<float> cavityBounds;
    juce::Point<float> lampCentre;
    std::array<juce::Point<float>, 4> ldrCentres;
    float ldrRadius = 26.0f;
    float bulbWidth = 42.0f;
    float bulbHeight = 84.0f;
    juce::Path bulbGlassPath;
    juce::Path filamentPath;
    juce::Path glassGlarePath;
    std::array<juce::Path, 4> ldrSerpentinePaths;

    void rebuildGeometry();
    void paintProceduralChamber(juce::Graphics& g) const;
    void paintLdrCell(juce::Graphics& g, size_t index) const;
    void paintCentralLamp(juce::Graphics& g) const;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OpticalChamberComponent)
};

}  // namespace lumnivibe::ui
