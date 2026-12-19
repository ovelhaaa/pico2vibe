#include "PluginEditor.h"
#include "ui/LumniVibeTheme.h"

namespace {
constexpr const char* kToggleStyleProperty = "lumnivibe.toggleStyle";

using lumnivibe::ui::RotaryControlComponent;
using lumnivibe::ui::ThemeTokens;
using lumnivibe::ui::colour;
using lumnivibe::ui::makeFont;
}  // namespace

class Pico2VibeAudioProcessorEditor::ChassisContentComponent final : public juce::Component {
public:
    ChassisContentComponent() {
        setInterceptsMouseClicks(false, true);
        setFocusContainerType(juce::Component::FocusContainerType::keyboardFocusContainer);
    }

    void paint(juce::Graphics& g) override {
        const auto bounds = getLocalBounds().toFloat();

        // Off-white painted metal rack chassis.
        juce::ColourGradient chassisGrad(colour(ThemeTokens::kChassisTop), 0.0f, 0.0f,
                                         colour(ThemeTokens::kChassisBottom), 0.0f, bounds.getBottom(),
                                         false);
        g.setGradientFill(chassisGrad);
        g.fillRect(bounds);

        // Subtle machined top specular chamfer and bottom shadow edge.
        g.setColour(colour(ThemeTokens::kChassisHighlight));
        g.fillRect(0.0f, 0.0f, bounds.getWidth(), 1.5f);
        g.setColour(colour(ThemeTokens::kChassisShadow));
        g.fillRect(0.0f, bounds.getBottom() - 2.0f, bounds.getWidth(), 2.0f);

        // Header horizontal groove separator.
        const float headerY = static_cast<float>(ThemeTokens::kHeaderHeight);
        g.setColour(colour(ThemeTokens::kHeaderGrooveDark));
        g.fillRect(0.0f, headerY - 1.0f, bounds.getWidth(), 1.0f);
        g.setColour(colour(ThemeTokens::kChassisHighlight));
        g.fillRect(0.0f, headerY, bounds.getWidth(), 1.0f);

        // Subtle vertical header section dividers.
        g.setColour(colour(ThemeTokens::kHeaderDivider));
        for (const float divX : { 268.0f, 560.0f, 762.0f, 890.0f }) {
            g.fillRect(divX, 11.0f, 1.0f, 38.0f);
        }

        // Vertically centered LumniVibe brand logo (without "Optical Modulation" subtitle).
        lumnivibe::ui::drawLumniVibeLogo(g, juce::Rectangle<float>(16.0f, 8.0f, 244.0f, 44.0f));

        // Recessed non-interactive footer badge reserved for UI-4 Optical Lab.
        const juce::Rectangle<float> labRect(385.0f, 453.0f, 230.0f, 22.0f);
        g.setColour(colour(0xFFDDD7C9u));
        g.fillRoundedRectangle(labRect, 4.0f);
        g.setColour(colour(0xFFBDB6A7u));
        g.drawRoundedRectangle(labRect, 4.0f, 1.0f);
    }

private:
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ChassisContentComponent)
};

Pico2VibeAudioProcessorEditor::Pico2VibeAudioProcessorEditor(Pico2VibeAudioProcessor& owner)
    : AudioProcessorEditor(&owner),
      audioProcessor(owner),
      lookAndFeel(std::make_unique<lumnivibe::ui::LumniVibeLookAndFeel>()),
      content(std::make_unique<ChassisContentComponent>()) {
    setLookAndFeel(lookAndFeel.get());
    setTitle("LumniVibe optical phase chorus / vibrato");
    addAndMakeVisible(*content);

    // Header micro-labels.
    configureHeaderLabel(presetHeaderLabel, "PRESET");
    configureHeaderLabel(voicingHeaderLabel, "VOICING");
    configureHeaderLabel(qualityHeaderLabel, "QUALITY");
    configureHeaderLabel(bypassHeaderLabel, "BYPASS");
    bypassHeaderLabel.setJustificationType(juce::Justification::centred);

    // Factory preset selector + A/B comparison slots.
    presetBox.addItemList(Pico2VibeAudioProcessor::factoryPresetNames(), 1);
    presetBox.addItem("Custom", Pico2VibeAudioProcessor::customProgramIndex() + 1);
    presetBox.setSelectedItemIndex(audioProcessor.getCurrentProgram(), juce::dontSendNotification);
    presetBox.onChange = [this] {
        const int selected = presetBox.getSelectedItemIndex();
        if (selected >= 0) audioProcessor.selectProgramFromEditor(selected);
    };
    presetBox.setTitle("Factory preset");
    presetBox.setComponentID("preset");
    presetBox.setTooltip("Recall a factory preset; sound edits select Custom");
    presetBox.setWantsKeyboardFocus(true);
    presetBox.setExplicitFocusOrder(1);
    content->addAndMakeVisible(presetBox);

    for (auto* button : { &comparisonAButton, &comparisonBButton }) {
        button->setClickingTogglesState(false);
        button->setColour(juce::TextButton::buttonColourId, colour(0xFF282826u));
        button->setColour(juce::TextButton::buttonOnColourId, colour(ThemeTokens::kAccent));
        button->setColour(juce::TextButton::textColourOffId, colour(ThemeTokens::kTextSecondary));
        button->setColour(juce::TextButton::textColourOnId, colour(0xFF1A1917u));
        button->setWantsKeyboardFocus(true);
        content->addAndMakeVisible(button);
    }
    comparisonAButton.setTitle("Comparison slot A");
    comparisonAButton.setComponentID("comparison_a");
    comparisonAButton.setTooltip("Recall comparison slot A");
    comparisonAButton.setExplicitFocusOrder(2);
    comparisonAButton.onClick = [this] { audioProcessor.selectComparisonSlot(0); };

    comparisonBButton.setTitle("Comparison slot B");
    comparisonBButton.setComponentID("comparison_b");
    comparisonBButton.setTooltip("Recall comparison slot B");
    comparisonBButton.setExplicitFocusOrder(3);
    comparisonBButton.onClick = [this] { audioProcessor.selectComparisonSlot(1); };

    // Voicing & Quality selectors.
    voicingBox.addItemList(Pico2VibeAudioProcessor::voicingChoices(), 1);
    voicingBox.setTitle("Voicing");
    voicingBox.setComponentID("voicing");
    voicingBox.setTooltip("Optical circuit voicing");
    voicingBox.setWantsKeyboardFocus(true);
    voicingBox.setExplicitFocusOrder(4);
    content->addAndMakeVisible(voicingBox);
    voicingAttachment = std::make_unique<ComboAttachment>(audioProcessor.parameters, "voicing", voicingBox);

    qualityBox.addItemList(Pico2VibeAudioProcessor::qualityChoices(), 1);
    qualityBox.setTitle("Quality");
    qualityBox.setComponentID("quality");
    qualityBox.setTooltip("Processing quality: Eco, Standard or High");
    qualityBox.setWantsKeyboardFocus(true);
    qualityBox.setExplicitFocusOrder(5);
    content->addAndMakeVisible(qualityBox);
    qualityAttachment = std::make_unique<ComboAttachment>(audioProcessor.parameters, "quality", qualityBox);

    // Header Bypass toggle switch.
    bypassButton.setButtonText("");
    bypassButton.getProperties().set(kToggleStyleProperty, "bypass");
    bypassButton.setTitle("Bypass");
    bypassButton.setComponentID("bypass");
    bypassButton.setTooltip("Bypass the effect");
    bypassButton.setWantsKeyboardFocus(true);
    bypassButton.setExplicitFocusOrder(6);
    content->addAndMakeVisible(bypassButton);
    bypassAttachment = std::make_unique<ButtonAttachment>(audioProcessor.parameters, "bypass", bypassButton);

    // Rack panels.
    content->addAndMakeVisible(modulationPanel);
    content->addAndMakeVisible(opticalChamberPanel);
    content->addAndMakeVisible(characterPanel);
    tempoPanel.setVerticalDividers(122, 244);
    content->addAndMakeVisible(tempoPanel);
    outputPanel.setVerticalDividers(192);
    content->addAndMakeVisible(outputPanel);

    // Optical Chamber (photorealistic two-layer inspection window).
    opticalChamberPanel.addAndMakeVisible(opticalChamber);

    // Modulation 2x2 controls (Rate, Depth, Mix, Feedback).
    rateControl = std::make_unique<RotaryControlComponent>(
        audioProcessor.parameters,
        RotaryControlComponent::Config { "lfo_rate_hz", "RATE", " Hz", 2, 84, 7 });
    depthControl = std::make_unique<RotaryControlComponent>(
        audioProcessor.parameters,
        RotaryControlComponent::Config { "depth", "DEPTH", "", 2, 84, 8 });
    mixControl = std::make_unique<RotaryControlComponent>(
        audioProcessor.parameters,
        RotaryControlComponent::Config { "mix", "MIX", "", 2, 84, 9 });
    feedbackControl = std::make_unique<RotaryControlComponent>(
        audioProcessor.parameters,
        RotaryControlComponent::Config { "feedback", "FEEDBACK", "", 2, 84, 10 });
    for (auto* ctrl : { rateControl.get(), depthControl.get(), mixControl.get(), feedbackControl.get() }) {
        modulationPanel.addAndMakeVisible(*ctrl);
    }

    // Character 2x2 controls (Drive, Tone, Width, Noise).
    driveControl = std::make_unique<RotaryControlComponent>(
        audioProcessor.parameters,
        RotaryControlComponent::Config { "input_drive", "DRIVE", "x", 2, 84, 11 });
    toneControl = std::make_unique<RotaryControlComponent>(
        audioProcessor.parameters,
        RotaryControlComponent::Config { "tone_tilt", "TONE", "", 2, 84, 12 });
    widthControl = std::make_unique<RotaryControlComponent>(
        audioProcessor.parameters,
        RotaryControlComponent::Config { "stereo_width", "WIDTH", "", 2, 84, 13 });
    noiseControl = std::make_unique<RotaryControlComponent>(
        audioProcessor.parameters,
        RotaryControlComponent::Config { "noise_amount", "NOISE", "", 2, 84, 14 });
    for (auto* ctrl : { driveControl.get(), toneControl.get(), widthControl.get(), noiseControl.get() }) {
        characterPanel.addAndMakeVisible(*ctrl);
    }

    // Tempo module controls.
    tempoSyncButton.setButtonText("SYNC");
    tempoSyncButton.setClickingTogglesState(true);
    tempoSyncButton.setTitle("Tempo sync");
    tempoSyncButton.setComponentID("tempo_sync");
    tempoSyncButton.setTooltip("Use the DAW tempo when available");
    tempoSyncButton.setColour(juce::TextButton::buttonColourId, colour(0xFF282826u));
    tempoSyncButton.setColour(juce::TextButton::buttonOnColourId, colour(ThemeTokens::kAccent));
    tempoSyncButton.setColour(juce::TextButton::textColourOffId, colour(ThemeTokens::kTextOnDark));
    tempoSyncButton.setColour(juce::TextButton::textColourOnId, colour(0xFF1A1917u));
    tempoSyncButton.setWantsKeyboardFocus(true);
    tempoSyncButton.setExplicitFocusOrder(15);
    tempoPanel.addAndMakeVisible(tempoSyncButton);
    tempoSyncAttachment = std::make_unique<ButtonAttachment>(audioProcessor.parameters, "tempo_sync", tempoSyncButton);

    tempoModeLabel.setText("MANUAL Hz", juce::dontSendNotification);
    tempoModeLabel.setJustificationType(juce::Justification::centred);
    tempoModeLabel.setColour(juce::Label::textColourId, colour(ThemeTokens::kTextSecondary));
    tempoModeLabel.setFont(makeFont(10.0f, true));
    tempoModeLabel.setAccessible(false);
    tempoPanel.addAndMakeVisible(tempoModeLabel);

    phaseLockButton.setButtonText("PHASE\nLOCK");
    phaseLockButton.getProperties().set(kToggleStyleProperty, "phase_lock");
    phaseLockButton.setTitle("Transport phase lock");
    phaseLockButton.setComponentID("phase_lock");
    phaseLockButton.setTooltip("Align the LFO cycle to the DAW timeline");
    phaseLockButton.setWantsKeyboardFocus(true);
    phaseLockButton.setExplicitFocusOrder(16);
    tempoPanel.addAndMakeVisible(phaseLockButton);
    phaseLockAttachment = std::make_unique<ButtonAttachment>(audioProcessor.parameters, "phase_lock", phaseLockButton);

    tempoBpmControl = std::make_unique<RotaryControlComponent>(
        audioProcessor.parameters,
        RotaryControlComponent::Config { "tempo_bpm", "BPM FALLBACK", " BPM", 0, 86, 17 });
    tempoDivisionControl = std::make_unique<RotaryControlComponent>(
        audioProcessor.parameters,
        RotaryControlComponent::Config { "tempo_division_beats", "BEATS / CYCLE", " beats", 2, 90, 18 });
    tempoPanel.addAndMakeVisible(*tempoBpmControl);
    tempoPanel.addAndMakeVisible(*tempoDivisionControl);

    // Output module controls & segmented stereo peak meters.
    outputGainControl = std::make_unique<RotaryControlComponent>(
        audioProcessor.parameters,
        RotaryControlComponent::Config {
            "output_gain", "OUTPUT", "x", 2, 82, 19,
            RotaryControlComponent::LayoutMode::LeftLabel
        });
    outputPanel.addAndMakeVisible(*outputGainControl);
    outputPanel.addAndMakeVisible(stereoMeter);

    // Discreet non-interactive Optical Lab badge (explicitly indicates future availability).
    opticalLabBadge.setText(juce::String::fromUTF8("OPTICAL LAB  \xC2\xB7  COMING SOON"), juce::dontSendNotification);
    opticalLabBadge.setJustificationType(juce::Justification::centred);
    opticalLabBadge.setColour(juce::Label::textColourId, colour(0xFF6E695Fu));
    opticalLabBadge.setFont(makeFont(9.5f, true).withExtraKerningFactor(0.06f));
    opticalLabBadge.setTitle("Optical Lab (Coming Soon)");
    opticalLabBadge.setDescription("Optical Lab is planned for a future update and is not yet available.");
    opticalLabBadge.setTooltip("Optical Lab (advanced optical inspection) is planned for a future update.");
    opticalLabBadge.setWantsKeyboardFocus(false);
    opticalLabBadge.setInterceptsMouseClicks(true, false);
    content->addAndMakeVisible(opticalLabBadge);

    // Ensure every child slider/combo/button rebuilds its internal LookAndFeel widgets (e.g. pill text boxes).
    sendLookAndFeelChange();

    setResizable(true, true);
    setResizeLimits(ThemeTokens::kDesignWidth,
                    ThemeTokens::kDesignHeight,
                    ThemeTokens::kDesignWidth * 2,
                    ThemeTokens::kDesignHeight * 2);
    getConstrainer()->setFixedAspectRatio(
        static_cast<double>(ThemeTokens::kDesignWidth) / ThemeTokens::kDesignHeight);
    setSize(ThemeTokens::kDesignWidth, ThemeTokens::kDesignHeight);

    syncUiFromProcessorNow();  // Sync optical telemetry, disabled, A/B, and bypass visual states before first paint.
    startTimer(kOpticalTimerIntervalMs);
}

Pico2VibeAudioProcessorEditor::~Pico2VibeAudioProcessorEditor() {
    stopTimer();
    setLookAndFeel(nullptr);
}

void Pico2VibeAudioProcessorEditor::configureHeaderLabel(juce::Label& label, const juce::String& text) {
    label.setText(text, juce::dontSendNotification);
    label.setJustificationType(juce::Justification::centredLeft);
    label.setColour(juce::Label::textColourId, colour(ThemeTokens::kTextOnLight));
    label.setFont(makeFont(10.0f, true).withExtraKerningFactor(0.08f));
    label.setAccessible(false);
    content->addAndMakeVisible(label);
}

void Pico2VibeAudioProcessorEditor::paint(juce::Graphics& g) {
    g.fillAll(colour(ThemeTokens::kLetterboxBg));
}

void Pico2VibeAudioProcessorEditor::resized() {
    const float w = static_cast<float>(getWidth());
    const float h = static_cast<float>(getHeight());
    const float dw = static_cast<float>(ThemeTokens::kDesignWidth);
    const float dh = static_cast<float>(ThemeTokens::kDesignHeight);

    // Fit proportionally and center cleanly even if host ignores aspect ratio constraints.
    const float scale = juce::jmin(w / dw, h / dh);
    layoutTransform = juce::AffineTransform::scale(scale).translated(
        (w - dw * scale) * 0.5f,
        (h - dh * scale) * 0.5f);

    content->setBounds(0, 0, ThemeTokens::kDesignWidth, ThemeTokens::kDesignHeight);
    content->setTransform(layoutTransform);

    // Header controls (y = 0..60).
    presetHeaderLabel.setBounds(278, 7, 192, 13);
    presetBox.setBounds(278, 22, 192, 28);
    comparisonAButton.setBounds(480, 22, 32, 28);
    comparisonBButton.setBounds(518, 22, 32, 28);

    voicingHeaderLabel.setBounds(570, 7, 182, 13);
    voicingBox.setBounds(570, 22, 182, 28);

    qualityHeaderLabel.setBounds(772, 7, 108, 13);
    qualityBox.setBounds(772, 22, 108, 28);

    bypassHeaderLabel.setBounds(900, 7, 84, 13);
    bypassButton.setBounds(900, 20, 84, 32);

    // Middle row rack panels (y = 68..324, h = 256).
    modulationPanel.setBounds(16, 68, 272, 256);
    opticalChamberPanel.setBounds(300, 68, 400, 256);
    characterPanel.setBounds(712, 68, 272, 256);

    opticalChamber.setBounds(
        opticalChamberPanel.getLocalBounds().withTrimmedTop(27).withTrimmedBottom(5).reduced(7, 0));

    auto layoutGrid2x2 = [](const juce::Rectangle<int>& area,
                            RotaryControlComponent& topLeft,
                            RotaryControlComponent& topRight,
                            RotaryControlComponent& bottomLeft,
                            RotaryControlComponent& bottomRight) {
        constexpr int colGap = 6;
        constexpr int rowGap = 4;
        const int cellW = (area.getWidth() - colGap) / 2;
        const int cellH = (area.getHeight() - rowGap) / 2;
        topLeft.setBounds(area.getX(), area.getY(), cellW, cellH);
        topRight.setBounds(area.getX() + cellW + colGap, area.getY(), cellW, cellH);
        bottomLeft.setBounds(area.getX(), area.getY() + cellH + rowGap, cellW, cellH);
        bottomRight.setBounds(area.getX() + cellW + colGap, area.getY() + cellH + rowGap, cellW, cellH);
    };

    const auto modArea = modulationPanel.getLocalBounds().withTrimmedTop(26).withTrimmedBottom(6).reduced(8, 0);
    const auto charArea = characterPanel.getLocalBounds().withTrimmedTop(26).withTrimmedBottom(6).reduced(8, 0);
    layoutGrid2x2(modArea,
                  *rateControl, *depthControl, *mixControl, *feedbackControl);
    layoutGrid2x2(charArea,
                  *driveControl, *toneControl, *widthControl, *noiseControl);

    // Bottom row rack panels (y = 334..448, h = 114).
    tempoPanel.setBounds(16, 334, 478, 114);
    outputPanel.setBounds(506, 334, 478, 114);

    tempoSyncButton.setBounds(16, 34, 98, 34);
    tempoModeLabel.setBounds(14, 73, 102, 14);
    phaseLockButton.setBounds(132, 28, 104, 76);
    tempoBpmControl->setBounds(252, 26, 102, 82);
    tempoDivisionControl->setBounds(360, 26, 106, 82);

    outputGainControl->setBounds(14, 25, 170, 84);
    stereoMeter.setBounds(202, 28, 262, 76);

    // Discreet footer Optical Lab badge (y = 448..480).
    opticalLabBadge.setBounds(385, 453, 230, 22);
}

void Pico2VibeAudioProcessorEditor::syncUiFromProcessorNow() {
    updateOpticalTelemetryVisuals();
    updateControlStates(true);
}

void Pico2VibeAudioProcessorEditor::timerCallback() {
    updateOpticalTelemetryVisuals();
    // Preserve exact 30 Hz stereo meter decay ballistics while checking
    // lightweight atomic control-state guards with zero redundant repaints.
    const bool updateMeter = ((uiTickCounter++ & 1u) == 0u);
    updateControlStates(updateMeter);
}

void Pico2VibeAudioProcessorEditor::updateOpticalTelemetryVisuals() {
    pico2vibe::runtime::OpticalTelemetrySnapshot candidate;
    if (audioProcessor.tryGetOpticalTelemetry(candidate)) {
        lastValidOpticalSnapshot = candidate;
        hasValidOpticalSnapshot = true;
    }

    const auto* bypassValue = audioProcessor.parameters.getRawParameterValue("bypass");
    const bool bypassed = bypassValue != nullptr && bypassValue->load(std::memory_order_relaxed) >= 0.5f;

    if (!stateInitialized || bypassed != lastBypassed) {
        bypassHeaderLabel.setColour(
            juce::Label::textColourId,
            colour(bypassed ? ThemeTokens::kBypassLabelActive : ThemeTokens::kTextOnLight));
        lastBypassed = bypassed;
    }

    lumnivibe::ui::OpticalChamberComponent::OpticalVisualState visualState;
    visualState.lampBrightness = lastValidOpticalSnapshot.lampBrightness;
    visualState.ldrConductance = lastValidOpticalSnapshot.ldrConductance;
    visualState.bypassed = bypassed;
    opticalChamber.setVisualState(visualState);
}

void Pico2VibeAudioProcessorEditor::updateControlStates(bool updateMeter) {
    if (updateMeter) {
        stereoMeter.updateLevels(audioProcessor.getOutputMeterLeft(),
                                 audioProcessor.getOutputMeterRight());
    }

    const int program = audioProcessor.getCurrentProgram();
    if (presetBox.getSelectedItemIndex() != program) {
        presetBox.setSelectedItemIndex(program, juce::dontSendNotification);
    }

    const int comparisonSlot = audioProcessor.getComparisonSlot();
    if (comparisonAButton.getToggleState() != (comparisonSlot == 0)) {
        comparisonAButton.setToggleState(comparisonSlot == 0, juce::dontSendNotification);
    }
    if (comparisonBButton.getToggleState() != (comparisonSlot == 1)) {
        comparisonBButton.setToggleState(comparisonSlot == 1, juce::dontSendNotification);
    }

    const auto* syncValue = audioProcessor.parameters.getRawParameterValue("tempo_sync");
    const bool syncEnabled = syncValue != nullptr && syncValue->load() >= 0.5f;
    const float hostBpm = audioProcessor.getHostTempoBpm();

    if (!stateInitialized || syncEnabled != lastSyncEnabled || std::abs(hostBpm - lastHostBpm) > 1.0e-3f) {
        rateControl->setControlEnabled(!syncEnabled);
        tempoBpmControl->setControlEnabled(syncEnabled && hostBpm <= 0.0f);
        tempoDivisionControl->setControlEnabled(syncEnabled);

        phaseLockButton.setEnabled(syncEnabled);
        phaseLockButton.setAlpha(syncEnabled ? 1.0f : ThemeTokens::kDisabledAlpha);

        rateControl->setTooltipText(
            syncEnabled ? "Rate follows tempo and beats per cycle while sync is on"
                        : "LFO rate in Hz - double-click to reset");
        tempoBpmControl->setTooltipText(
            !syncEnabled ? "Enable Sync to use fallback BPM"
                         : hostBpm > 0.0f ? "Host tempo is available; fallback BPM is preserved for hosts without tempo"
                                          : "Tempo in BPM used when the host does not provide tempo");
        tempoDivisionControl->setTooltipText("Beats per LFO cycle; available with Sync enabled");

        const juce::String syncButtonText = (syncEnabled && hostBpm > 0.0f)
            ? juce::String(hostBpm, 1) + " BPM"
            : "SYNC";
        if (tempoSyncButton.getButtonText() != syncButtonText) {
            tempoSyncButton.setButtonText(syncButtonText);
        }

        const juce::String modeText = !syncEnabled
            ? "MANUAL Hz"
            : (hostBpm > 0.0f ? "HOST SYNC" : "FALLBACK BPM");
        if (tempoModeLabel.getText() != modeText) {
            tempoModeLabel.setText(modeText, juce::dontSendNotification);
        }
        tempoModeLabel.setColour(
            juce::Label::textColourId,
            colour(syncEnabled ? ThemeTokens::kOpticalAmber : ThemeTokens::kTextSecondary));

        lastSyncEnabled = syncEnabled;
        lastHostBpm = hostBpm;
    }

    stateInitialized = true;
}
