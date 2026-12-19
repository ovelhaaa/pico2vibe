#pragma once

#include <cstdint>
#include <memory>

#include <JuceHeader.h>

#include "PluginProcessor.h"
#include "ui/LumniVibeLookAndFeel.h"
#include "ui/OpticalChamberComponent.h"
#include "ui/RackPanelComponent.h"
#include "ui/RotaryControlComponent.h"
#include "ui/StereoMeterComponent.h"

class Pico2VibeAudioProcessorEditor final : public juce::AudioProcessorEditor,
                                            private juce::Timer {
public:
    explicit Pico2VibeAudioProcessorEditor(Pico2VibeAudioProcessor& owner);
    ~Pico2VibeAudioProcessorEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void syncUiFromProcessorNow();
    const pico2vibe::runtime::OpticalTelemetrySnapshot& getLastValidOpticalSnapshotForTesting() const noexcept {
        return lastValidOpticalSnapshot;
    }
    bool hasValidOpticalSnapshotForTesting() const noexcept { return hasValidOpticalSnapshot; }
    uint32_t getTimerTickCountForTesting() const noexcept { return uiTickCounter; }

private:
    static constexpr int kOpticalTimerIntervalMs = 16;  // ~60 Hz optical telemetry refresh
    class ChassisContentComponent;
    using ComboAttachment = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
    using ButtonAttachment = juce::AudioProcessorValueTreeState::ButtonAttachment;

    Pico2VibeAudioProcessor& audioProcessor;
    std::unique_ptr<lumnivibe::ui::LumniVibeLookAndFeel> lookAndFeel;
    std::unique_ptr<ChassisContentComponent> content;
    juce::TooltipWindow tooltipWindow { this, 650 };

    // Header controls.
    juce::Label presetHeaderLabel;
    juce::Label voicingHeaderLabel;
    juce::Label qualityHeaderLabel;
    juce::Label bypassHeaderLabel;
    juce::ComboBox presetBox;
    juce::TextButton comparisonAButton { "A" };
    juce::TextButton comparisonBButton { "B" };
    juce::ComboBox voicingBox;
    juce::ComboBox qualityBox;
    juce::ToggleButton bypassButton;

    // Rack modules.
    lumnivibe::ui::RackPanelComponent modulationPanel { "MODULATION", 28 };
    lumnivibe::ui::RackPanelComponent opticalChamberPanel { "OPTICAL CHAMBER", 28 };
    lumnivibe::ui::RackPanelComponent characterPanel { "CHARACTER", 28 };
    lumnivibe::ui::RackPanelComponent tempoPanel { "TEMPO", 24 };
    lumnivibe::ui::RackPanelComponent outputPanel { "OUTPUT", 24 };

    // Central chamber & meters.
    lumnivibe::ui::OpticalChamberComponent opticalChamber;
    lumnivibe::ui::StereoMeterComponent stereoMeter;

    // Modulation 2x2 controls.
    std::unique_ptr<lumnivibe::ui::RotaryControlComponent> rateControl;
    std::unique_ptr<lumnivibe::ui::RotaryControlComponent> depthControl;
    std::unique_ptr<lumnivibe::ui::RotaryControlComponent> mixControl;
    std::unique_ptr<lumnivibe::ui::RotaryControlComponent> feedbackControl;

    // Character 2x2 controls.
    std::unique_ptr<lumnivibe::ui::RotaryControlComponent> driveControl;
    std::unique_ptr<lumnivibe::ui::RotaryControlComponent> toneControl;
    std::unique_ptr<lumnivibe::ui::RotaryControlComponent> widthControl;
    std::unique_ptr<lumnivibe::ui::RotaryControlComponent> noiseControl;

    // Tempo controls.
    juce::TextButton tempoSyncButton { "SYNC" };
    juce::Label tempoModeLabel;
    juce::ToggleButton phaseLockButton;
    std::unique_ptr<lumnivibe::ui::RotaryControlComponent> tempoBpmControl;
    std::unique_ptr<lumnivibe::ui::RotaryControlComponent> tempoDivisionControl;

    // Output control.
    std::unique_ptr<lumnivibe::ui::RotaryControlComponent> outputGainControl;

    // Discreet non-interactive placeholder badge for future UI-4 Optical Lab.
    juce::Label opticalLabBadge;

    // APVTS attachments.
    std::unique_ptr<ComboAttachment> voicingAttachment;
    std::unique_ptr<ComboAttachment> qualityAttachment;
    std::unique_ptr<ButtonAttachment> tempoSyncAttachment;
    std::unique_ptr<ButtonAttachment> phaseLockAttachment;
    std::unique_ptr<ButtonAttachment> bypassAttachment;

    juce::AffineTransform layoutTransform;

    // Cached state to avoid unnecessary repaints on timer ticks.
    pico2vibe::runtime::OpticalTelemetrySnapshot lastValidOpticalSnapshot {};
    bool hasValidOpticalSnapshot = false;
    bool stateInitialized = false;
    bool lastSyncEnabled = false;
    float lastHostBpm = -1.0f;
    bool lastBypassed = false;
    uint32_t uiTickCounter = 0u;

    void configureHeaderLabel(juce::Label& label, const juce::String& text);
    void timerCallback() override;
    void updateOpticalTelemetryVisuals();
    void updateControlStates(bool updateMeter);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Pico2VibeAudioProcessorEditor)
};
