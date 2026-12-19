#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <memory>

#include <JuceHeader.h>

#include "OpticalTelemetry.h"
#include "RuntimeSync.h"

class Pico2VibeAudioProcessor final : public juce::AudioProcessor,
                                      private juce::AudioProcessorValueTreeState::Listener {
public:
    using ValueTreeState = juce::AudioProcessorValueTreeState;

    Pico2VibeAudioProcessor();
    ~Pico2VibeAudioProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    using juce::AudioProcessor::processBlock;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    const juce::String getName() const override;
    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;
    juce::AudioProcessorParameter* getBypassParameter() const override;

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    void selectProgramFromEditor(int index);
    const juce::String getProgramName(int index) override;
    void changeProgramName(int index, const juce::String& newName) override;

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    ValueTreeState parameters;

    static ValueTreeState::ParameterLayout createParameterLayout();
    static juce::StringArray factoryPresetNames();
    static int customProgramIndex();
    static juce::StringArray voicingChoices();
    static juce::StringArray qualityChoices();
    static std::size_t dspStateSizeBytes();

    float getOutputMeterLeft() const;
    float getOutputMeterRight() const;
    float getHostTempoBpm() const;
    float getTransportPhase() const;
    bool tryGetOpticalTelemetry(pico2vibe::runtime::OpticalTelemetrySnapshot& destination) const noexcept;
    // Isolated wait-free atomic read of primary lamp brightness in [0.0f, 1.0f].
    // Not synchronized with other snapshot fields; use tryGetOpticalTelemetry()
    // whenever cross-field coherence is required.
    float getLampBrightness() const noexcept;
    pico2vibe::runtime::OpticalTelemetryChannel::ScopedWriteTransactionForTesting
    createOpticalTelemetryContentionScopeForTesting() noexcept;
    int getComparisonSlot() const;
    void selectComparisonSlot(int slot);
    float getActiveDspPhaseForTesting() const noexcept;
    float getIncomingDspPhaseForTesting() const noexcept;
    double getActiveHostBasePhaseForTesting() const noexcept;
    double getLastPhaseErrorForTesting() const noexcept;
    uint64_t getHostPhaseSnapCountForTesting() const noexcept;
    static const char* getProductionCalibrationId() noexcept;
    static const char* getProductionDspFreezeId() noexcept;
    uint64_t getOpticalCalibrationFingerprintForTesting(int slot = 0, int lane = 0) const noexcept;
    bool isProductionOpticalCalibrationActiveForTesting() const noexcept;

private:
    struct DspState;
    struct HostTransportInfo {
        float bpm = 0.0f;
        double ppq = 0.0;
        bool hasPosition = false;
        bool hasPpq = false;
        bool isPlaying = false;
    };

    HostTransportInfo queryHostTransport() const;
    pico2vibe::runtime::AudioParamSnapshot buildRawSnapshot() const noexcept;
    pico2vibe::runtime::AudioParamSnapshot readCoherentSnapshot() noexcept;
    void applyFactoryPreset(int index);
    void setParamValue(const char* id, float value);
    void setProgramTrackingEnabled(bool enabled);
    void publishOpticalTelemetry(bool bypassed,
                                 bool tempoSynced,
                                 bool phaseLocked,
                                 bool updateCellMaxOhms = false) noexcept;
    void parameterChanged(const juce::String& parameterID, float newValue) override;
    juce::ValueTree createSoundState();
    juce::MemoryBlock serializeSoundState();
    bool restoreSoundState(const juce::ValueTree& state, bool preserveGlobalControls);

    // Cached raw APVTS atomic pointers (immutable after construction; wait-free reads on audio thread).
    std::atomic<float>* voicingParamPtr = nullptr;
    std::atomic<float>* qualityParamPtr = nullptr;
    std::atomic<float>* bypassParamPtr = nullptr;
    std::atomic<float>* phaseLockParamPtr = nullptr;
    std::array<std::atomic<float>*, pico2vibe::runtime::kVibeParamCount> vibeParamPtrs {};

    // Exclusively owned by audio thread while processing is active (plus prepareToPlay/constructor).
    std::unique_ptr<DspState> dsp;

    // Non-RT state/preset/comparison synchronization (never locked on audio thread).
    mutable juce::CriticalSection stateControlLock;
    pico2vibe::runtime::CoherentParamSync paramSync;
    std::array<juce::MemoryBlock, 2> comparisonStates;
    std::atomic<int> currentComparisonSlot { 0 };
    std::atomic<int> currentProgram { 0 };
    std::atomic<int> suppressProgramTrackingCount { 0 };

    // Audio-thread -> GUI telemetry atomics.
    std::atomic<float> outputMeterLeft { 0.0f };
    std::atomic<float> outputMeterRight { 0.0f };
    std::atomic<float> hostTempoBpm { 0.0f };
    std::atomic<float> transportPhase { -1.0f };
    std::atomic<float> activeDspPhase { 0.0f };
    std::atomic<float> incomingDspPhase { -1.0f };
    std::atomic<double> activeHostBasePhase { 0.0 };
    std::atomic<double> lastPhaseError { 0.0 };
    std::atomic<uint64_t> hostPhaseSnapCount { 0u };
    pico2vibe::runtime::OpticalTelemetryChannel opticalTelemetry;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Pico2VibeAudioProcessor)
};
