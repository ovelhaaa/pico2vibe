#include "PluginProcessor.h"
#include "PluginEditor.h"

#include "dsp/vibe_core.hpp"
#include "dsp/factory_presets.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstring>
#include <iterator>

namespace {
constexpr const char* kVoicingParamId = "voicing";
constexpr const char* kQualityParamId = "quality";
constexpr const char* kBypassParamId = "bypass";
constexpr const char* kPhaseLockParamId = "phase_lock";
constexpr const char* kStateVersionProperty = "state_version";
constexpr const char* kComparisonSlotProperty = "comparison_slot";
constexpr const char* kComparisonStateAProperty = "comparison_state_a";
constexpr const char* kComparisonStateBProperty = "comparison_state_b";
constexpr int kCurrentStateVersion = 1;
constexpr int64_t kMaxComparisonStateBytes = 128 * 1024;
constexpr double kVoicingCrossfadeSeconds = 0.032;
constexpr double kBypassRampSeconds = 0.020;
constexpr double kHostPhaseCorrTauSeconds = 0.020;
// Conservative finite tail covering worst-case feedback + 8 Hz HPF/DC-blocker decay
// across 44.1..192 kHz (noise disabled). Continuous texture noise is separate.
constexpr double kTailLengthSeconds = 3.0;

using pico2vibe::kFactoryPresets;
using pico2vibe::runtime::AudioParamSnapshot;

struct ScopedProgramTrackingSuppress {
    explicit ScopedProgramTrackingSuppress(std::atomic<int>& counter) noexcept : c(counter) {
        c.fetch_add(1, std::memory_order_acq_rel);
    }
    ~ScopedProgramTrackingSuppress() noexcept {
        c.fetch_sub(1, std::memory_order_acq_rel);
    }
    std::atomic<int>& c;
};

double wrapUnitPhase(double x) noexcept {
    if (!std::isfinite(x)) return 0.0;
    double w = x - std::floor(x);
    if (w < 0.0 || w >= 1.0) w = 0.0;
    return w;
}

double wrapSignedHalfPhase(double x) noexcept {
    if (!std::isfinite(x)) return 0.0;
    double w = x - std::floor(x + 0.5);
    if (w >= 0.5) w -= 1.0;
    if (w < -0.5) w += 1.0;
    return w;
}

juce::NormalisableRange<float> rangeFor(VibeParamId id) {
    const VibeParamSpec spec = vibe_param_spec(id);
    juce::NormalisableRange<float> range(spec.min_value, spec.max_value);
    const auto meta = vibe_param_metadata(id);
    if ((meta.flags & VibeParamFlagLogScale) != 0 && spec.min_value > 0.0f && spec.max_value > spec.min_value) {
        range.setSkewForCentre(std::sqrt(spec.min_value * spec.max_value));
    }
    return range;
}

juce::String unitSuffix(VibeParamId id) {
    const auto meta = vibe_param_metadata(id);
    if (std::strcmp(meta.unit, "Hz") == 0) return " Hz";
    if (std::strcmp(meta.unit, "BPM") == 0) return " BPM";
    if (std::strcmp(meta.unit, "x") == 0) return "x";
    return {};
}

VibeParamId paramIdFromIndex(uint32_t i) {
    return static_cast<VibeParamId>(i);
}

float pluginDefaultFor(VibeParamId id) {
    const auto& preset = kFactoryPresets[0];
    if (id == VibeParamId::Depth) return preset.depth;
    if (id == VibeParamId::Feedback) return preset.feedback;
    if (id == VibeParamId::Mix) return preset.mix;
    if (id == VibeParamId::LfoRateHz) return preset.rateHz;
    if (id == VibeParamId::InputDrive) return preset.drive;
    if (id == VibeParamId::StereoWidth) return preset.width;
    if (id == VibeParamId::ToneTilt) return preset.tone;
    if (id == VibeParamId::NoiseAmount) return preset.noise;
    if (id == VibeParamId::OutputGain) return preset.outputGain;
    if (id == VibeParamId::SweepMin) return preset.sweepMin;
    if (id == VibeParamId::SweepMax) return preset.sweepMax;
    if (id == VibeParamId::DriftAmount) return preset.driftAmount;
    if (id == VibeParamId::DriftRateHz) return preset.driftRateHz;
    if (id == VibeParamId::PreHpfHz) return preset.preHpfHz;
    if (id == VibeParamId::SatAsymmetry) return preset.satAsymmetry;
    if (id == VibeParamId::SatOutTrim) return preset.satOutTrim;
    if (id == VibeParamId::LampLag) return preset.lampLag;
    return vibe_param_spec(id).default_value;
}

juce::ValueTree addMissingParameterDefaults(
    const juce::ValueTree& incoming,
    juce::AudioProcessorValueTreeState& parameters) {
    auto migrated = incoming.createCopy();
    const auto templateState = parameters.copyState();

    for (const auto& templateChild : templateState) {
        const auto id = templateChild.getProperty("id").toString();
        if (id.isEmpty() || migrated.getChildWithProperty("id", id).isValid()) continue;

        auto defaultChild = templateChild.createCopy();
        if (auto* parameter = parameters.getParameter(id)) {
            defaultChild.setProperty(
                "value", parameter->convertFrom0to1(parameter->getDefaultValue()), nullptr);
        }
        migrated.appendChild(defaultChild, nullptr);
    }

    // Malformed numeric values must never reach the DSP or remain in APVTS state.
    for (auto child : migrated) {
        auto* parameter = parameters.getParameter(child.getProperty("id").toString());
        if (parameter == nullptr || !child.hasProperty("value")) continue;
        const float value = static_cast<float>(child.getProperty("value"));
        const float normalized = std::isfinite(value)
            ? parameter->convertTo0to1(value) : parameter->getDefaultValue();
        child.setProperty("value", parameter->convertFrom0to1(normalized), nullptr);
    }
    return migrated;
}

void forceParameterValuesFromState(
    const juce::ValueTree& state,
    juce::AudioProcessorValueTreeState& parameters) {
    for (const auto& child : state) {
        const auto id = child.getProperty("id").toString();
        auto* parameter = parameters.getParameter(id);
        if (parameter == nullptr || !child.hasProperty("value")) continue;

        const float denormalizedValue = static_cast<float>(child.getProperty("value"));
        parameter->setValueNotifyingHost(parameter->convertTo0to1(denormalizedValue));
    }
}

AudioParamSnapshot extractSnapshotFromState(
    const juce::ValueTree& state,
    const AudioParamSnapshot& fallback,
    juce::AudioProcessorValueTreeState& parameters) {
    AudioParamSnapshot snap = fallback;
    auto readChildValue = [&](const char* id, float& outVal) -> bool {
        const auto child = state.getChildWithProperty("id", id);
        if (!child.isValid() || !child.hasProperty("value")) return false;
        if (auto* param = parameters.getParameter(id)) {
            const float raw = static_cast<float>(child.getProperty("value"));
            const float norm = std::isfinite(raw) ? param->convertTo0to1(raw) : param->getDefaultValue();
            outVal = param->convertFrom0to1(norm);
            return true;
        }
        return false;
    };

    float v = 0.0f;
    if (readChildValue(kVoicingParamId, v)) {
        snap.voicing = juce::jlimit(0, static_cast<int>(kVibeVoicingCount) - 1, juce::roundToInt(v));
    }
    if (readChildValue(kQualityParamId, v)) {
        snap.quality = juce::jlimit(0, 2, juce::roundToInt(v));
    }
    if (readChildValue(kBypassParamId, v)) {
        snap.bypass = (v >= 0.5f);
    }
    if (readChildValue(kPhaseLockParamId, v)) {
        snap.phaseLock = (v >= 0.5f);
    }
    for (uint32_t i = 0; i < vibe_param_count(); ++i) {
        const auto id = paramIdFromIndex(i);
        const auto meta = vibe_param_metadata(id);
        if (readChildValue(meta.stable_name, v)) {
            if ((meta.flags & VibeParamFlagBoolean) != 0) {
                snap.vibeParams[i] = (v >= 0.5f) ? 1.0f : 0.0f;
            } else {
                snap.vibeParams[i] = v;
            }
        }
    }
    return snap;
}

VibeUserParams makeVibeUserParams(const AudioParamSnapshot& snap, float hostTempoBpm) {
    VibeUserParams user {};
    for (uint32_t i = 0; i < vibe_param_count(); ++i) {
        const auto id = paramIdFromIndex(i);
        if (float* slot = vibe_param_slot(user, id)) {
            *slot = snap.vibeParams[i];
        }
    }
    if (user.tempo_sync >= 0.5f && hostTempoBpm > 0.0f) {
        user.tempo_bpm = hostTempoBpm;
    }
    sanitize_user_params(&user);
    return user;
}

juce::MemoryBlock serializeValueTree(const juce::ValueTree& state) {
    juce::MemoryBlock result;
    if (auto xml = state.createXml()) {
        juce::AudioProcessor::copyXmlToBinary(*xml, result);
    }
    return result;
}

juce::MemoryBlock serializeComparisonState(const juce::ValueTree& completeState) {
    auto soundState = completeState.createCopy();
    // Slots contain musical state only. Old full snapshots remain readable.
    soundState.removeChild(soundState.getChildWithProperty("id", kBypassParamId), nullptr);
    soundState.removeChild(soundState.getChildWithProperty("id", kQualityParamId), nullptr);
    return serializeValueTree(soundState);
}

bool decodeComparisonState(
    const juce::var& encodedValue,
    const juce::Identifier& expectedType,
    juce::MemoryBlock& result) {
    const auto encoded = encodedValue.toString();
    const int separator = encoded.indexOfChar('.');
    if (separator <= 0 || separator > 12) return false;

    const int64_t declaredBytes = encoded.substring(0, separator).getLargeIntValue();
    if (declaredBytes <= 0 || declaredBytes > kMaxComparisonStateBytes) return false;
    if (!result.fromBase64Encoding(encoded)
        || static_cast<int64_t>(result.getSize()) != declaredBytes) {
        result.reset();
        return false;
    }

    const auto xml = juce::AudioProcessor::getXmlFromBinary(
        result.getData(), static_cast<int>(result.getSize()));
    if (xml == nullptr || !xml->hasTagName(expectedType)) {
        result.reset();
        return false;
    }
    return true;
}
}  // namespace

struct Pico2VibeAudioProcessor::DspState {
    std::array<float, PERIOD> inL {};
    std::array<float, PERIOD> inR {};
    std::array<float, PERIOD> zeroBuf {};
    std::array<std::array<float, PERIOD>, 2> outL {};
    std::array<std::array<float, PERIOD>, 2> outR {};
    std::array<Vibe, 2> vibes {
        Vibe(outL[0].data(), outR[0].data()),
        Vibe(outL[1].data(), outR[1].data())
    };
    VibeOutputConditioner outputConditioner;

    double preparedSampleRate = kDefaultVibeSampleRateHz;
    int activeSlot = 0;
    std::array<int, 2> slotVoicing { -1, -1 };
    std::array<int, 2> slotQuality { -1, -1 };
    bool hasProcessedAudioAfterPrepare = false;

    // Click-free voicing transition state (M4.4).
    bool crossfadeActive = false;
    int crossfadePos = 0;
    int crossfadeLength = 1536;

    // Deterministic linear bypass transition state (M4.7).
    float bypassEffectLevel = 1.0f;
    float bypassRampStep = 1.0f;
    bool bypassAudioCleared = false;

    // Continuous host transport phase tracking (M4.3 / M4.1B).
    bool transportLocked = false;
    double prevPpq = 0.0;
    double prevBpm = 0.0;
    int prevFrames = 0;
    double expectedNextPpq = 0.0;
    double phaseCorrAlphaPerSample = 0.0;
};

Pico2VibeAudioProcessor::Pico2VibeAudioProcessor()
    : AudioProcessor(BusesProperties()
          .withInput("Input", juce::AudioChannelSet::stereo(), true)
          .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      parameters(*this, nullptr, "PARAMETERS", createParameterLayout()),
      dsp(std::make_unique<DspState>()) {
    voicingParamPtr = parameters.getRawParameterValue(kVoicingParamId);
    qualityParamPtr = parameters.getRawParameterValue(kQualityParamId);
    bypassParamPtr = parameters.getRawParameterValue(kBypassParamId);
    phaseLockParamPtr = parameters.getRawParameterValue(kPhaseLockParamId);
    jassert(voicingParamPtr != nullptr && qualityParamPtr != nullptr
            && bypassParamPtr != nullptr && phaseLockParamPtr != nullptr);

    for (uint32_t i = 0; i < vibe_param_count(); ++i) {
        const auto id = paramIdFromIndex(i);
        vibeParamPtrs[i] = parameters.getRawParameterValue(vibe_param_metadata(id).stable_name);
        jassert(vibeParamPtrs[i] != nullptr);
    }

    const auto initialSnap = buildRawSnapshot();
    paramSync.initialize(initialSnap);

    for (size_t s = 0; s < 2; ++s) {
        dsp->vibes[s].prepare(kDefaultVibeSampleRateHz);
        dsp->vibes[s].reseed(1u);
        dsp->vibes[s].set_voicing(static_cast<VibeVoicing>(initialSnap.voicing));
        dsp->vibes[s].set_quality_mode(static_cast<VibeQualityMode>(initialSnap.quality));
        dsp->vibes[s].set_user_params(makeVibeUserParams(initialSnap, 0.0f));
        dsp->vibes[s].snap_smoothed_params();
        dsp->slotVoicing[s] = initialSnap.voicing;
        dsp->slotQuality[s] = initialSnap.quality;
    }
    dsp->outputConditioner.reset(kDefaultVibeSampleRateHz, 0xC001C0DEu);
    dsp->phaseCorrAlphaPerSample = -std::expm1(
        -1.0 / (dsp->preparedSampleRate * kHostPhaseCorrTauSeconds));
    opticalTelemetry.initializeDark(
        kDefaultVibeSampleRateHz,
        dsp->vibes[0].optical_frame(0).resistance,
        initialSnap.bypass,
        initialSnap.vibeParams[static_cast<size_t>(VibeParamId::TempoSync)] >= 0.5f);

    setProgramTrackingEnabled(true);
    const auto initialState = serializeSoundState();
    comparisonStates[0] = initialState;
    comparisonStates[1] = initialState;
}

Pico2VibeAudioProcessor::~Pico2VibeAudioProcessor() {
    setProgramTrackingEnabled(false);
}

std::size_t Pico2VibeAudioProcessor::dspStateSizeBytes() {
    return sizeof(DspState);
}

void Pico2VibeAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock) {
    juce::ignoreUnused(samplesPerBlock);
    const float safeSampleRate = static_cast<float>(sampleRate > 1000.0 ? sampleRate : kDefaultVibeSampleRateHz);
    const auto snap = readCoherentSnapshot();
    const auto userParams = makeVibeUserParams(snap, 0.0f);

    dsp->preparedSampleRate = static_cast<double>(safeSampleRate);
    dsp->activeSlot = 0;
    dsp->crossfadeActive = false;
    dsp->crossfadePos = 0;
    dsp->crossfadeLength = std::max(1, static_cast<int>(std::lround(kVoicingCrossfadeSeconds * dsp->preparedSampleRate)));

    const int bypassSamples = std::max(1, static_cast<int>(std::lround(kBypassRampSeconds * dsp->preparedSampleRate)));
    dsp->bypassRampStep = 1.0f / static_cast<float>(bypassSamples);
    dsp->bypassEffectLevel = snap.bypass ? 0.0f : 1.0f;
    dsp->bypassAudioCleared = snap.bypass;

    dsp->hasProcessedAudioAfterPrepare = false;
    dsp->transportLocked = false;
    dsp->prevPpq = 0.0;
    dsp->prevBpm = 0.0;
    dsp->prevFrames = 0;
    dsp->expectedNextPpq = 0.0;
    dsp->phaseCorrAlphaPerSample = -std::expm1(
        -1.0 / (dsp->preparedSampleRate * kHostPhaseCorrTauSeconds));

    for (size_t s = 0; s < 2; ++s) {
        dsp->vibes[s].prepare(safeSampleRate);
        dsp->vibes[s].reseed(1u);
        dsp->vibes[s].set_voicing(static_cast<VibeVoicing>(snap.voicing));
        dsp->vibes[s].set_quality_mode(static_cast<VibeQualityMode>(snap.quality));
        dsp->vibes[s].set_user_params(userParams);
        dsp->vibes[s].snap_smoothed_params();
        dsp->slotVoicing[s] = snap.voicing;
        dsp->slotQuality[s] = snap.quality;
    }
    dsp->outputConditioner.reset(safeSampleRate, 0xC001C0DEu);

    hostTempoBpm.store(0.0f, std::memory_order_relaxed);
    transportPhase.store(-1.0f, std::memory_order_relaxed);
    activeDspPhase.store(0.0f, std::memory_order_relaxed);
    incomingDspPhase.store(-1.0f, std::memory_order_relaxed);
    activeHostBasePhase.store(0.0, std::memory_order_relaxed);
    lastPhaseError.store(0.0, std::memory_order_relaxed);
    hostPhaseSnapCount.store(0u, std::memory_order_relaxed);
    outputMeterLeft.store(0.0f, std::memory_order_relaxed);
    outputMeterRight.store(0.0f, std::memory_order_relaxed);
    publishOpticalTelemetry(
        snap.bypass,
        snap.vibeParams[static_cast<size_t>(VibeParamId::TempoSync)] >= 0.5f,
        false,
        true);
}

void Pico2VibeAudioProcessor::releaseResources() {
    if (dsp != nullptr) {
        dsp->hasProcessedAudioAfterPrepare = false;
        dsp->crossfadeActive = false;
        dsp->crossfadePos = 0;
        dsp->transportLocked = false;
        dsp->prevPpq = 0.0;
        dsp->prevBpm = 0.0;
        dsp->prevFrames = 0;
        dsp->expectedNextPpq = 0.0;
        for (size_t s = 0; s < 2; ++s) {
            dsp->vibes[s].set_host_phase_lock(false, 0.0, 0.0, false);
        }
    }
}

bool Pico2VibeAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    const auto& mainIn = layouts.getMainInputChannelSet();
    const auto& mainOut = layouts.getMainOutputChannelSet();
    return mainIn == mainOut
        && (mainOut == juce::AudioChannelSet::mono() || mainOut == juce::AudioChannelSet::stereo());
}

void Pico2VibeAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) {
    juce::ignoreUnused(midiMessages);
    juce::ScopedNoDenormals noDenormals;

    const AudioParamSnapshot snap = readCoherentSnapshot();
    const HostTransportInfo transport = queryHostTransport();
    hostTempoBpm.store(transport.bpm, std::memory_order_relaxed);

    const VibeUserParams userParams = makeVibeUserParams(snap, transport.bpm);
    const int totalFrames = buffer.getNumSamples();
    const int channels = buffer.getNumChannels();

    auto configureDirectOnSlot = [&](int slot) {
        auto& v = dsp->vibes[static_cast<size_t>(slot)];
        if (dsp->slotVoicing[static_cast<size_t>(slot)] != snap.voicing) {
            v.set_voicing(static_cast<VibeVoicing>(snap.voicing));
            dsp->slotVoicing[static_cast<size_t>(slot)] = snap.voicing;
        }
        if (dsp->slotQuality[static_cast<size_t>(slot)] != snap.quality) {
            v.set_quality_mode(static_cast<VibeQualityMode>(snap.quality));
            dsp->slotQuality[static_cast<size_t>(slot)] = snap.quality;
        }
        v.set_user_params(userParams);
        if (!dsp->hasProcessedAudioAfterPrepare) {
            v.snap_smoothed_params();
        }
    };

    const bool settledBypass = (dsp->bypassEffectLevel <= 0.0f) && snap.bypass;
    if (!dsp->hasProcessedAudioAfterPrepare || settledBypass) {
        dsp->crossfadeActive = false;
        dsp->crossfadePos = 0;
        configureDirectOnSlot(dsp->activeSlot);
    } else if (!dsp->crossfadeActive) {
        const size_t activeIdx = static_cast<size_t>(dsp->activeSlot);
        if (dsp->slotVoicing[activeIdx] != snap.voicing) {
            const int incomingSlot = 1 - dsp->activeSlot;
            const size_t incomingIdx = static_cast<size_t>(incomingSlot);
            auto& activeVibe = dsp->vibes[activeIdx];
            auto& incomingVibe = dsp->vibes[incomingIdx];

            const float prevPhase = activeVibe.lfo_phase();
            const bool prevLocked = activeVibe.is_host_phase_locked();
            const double prevHostPhase = activeVibe.host_locked_phase();
            const float prevDriftOffset = activeVibe.host_drift_phase_offset();
            const double prevCorrResidual = activeVibe.host_phase_corr_residual();
            const double prevCorrAlpha = activeVibe.host_phase_corr_alpha();

            incomingVibe.set_voicing(static_cast<VibeVoicing>(snap.voicing));
            incomingVibe.set_quality_mode(static_cast<VibeQualityMode>(snap.quality));
            incomingVibe.set_user_params(userParams);
            incomingVibe.snap_smoothed_params();
            if (prevLocked) {
                incomingVibe.set_host_phase_lock(true, prevHostPhase, 0.0, true);
                incomingVibe.set_host_phase_lock(
                    true, prevHostPhase, 0.0, false, prevCorrResidual, prevCorrAlpha);
                incomingVibe.set_host_drift_phase_offset(prevDriftOffset);
            } else {
                incomingVibe.set_host_phase_lock(false, 0.0, 0.0, false);
                incomingVibe.set_lfo_phase(prevPhase);
            }
            dsp->slotVoicing[incomingIdx] = snap.voicing;
            dsp->slotQuality[incomingIdx] = snap.quality;
            dsp->crossfadeActive = true;
            dsp->crossfadePos = 0;
        } else {
            if (dsp->slotQuality[activeIdx] != snap.quality) {
                dsp->vibes[activeIdx].set_quality_mode(static_cast<VibeQualityMode>(snap.quality));
                dsp->slotQuality[activeIdx] = snap.quality;
            }
            dsp->vibes[activeIdx].set_user_params(userParams);
        }
    } else {
        // Crossfade already in progress.
        const size_t activeIdx = static_cast<size_t>(dsp->activeSlot);
        const int incomingSlot = 1 - dsp->activeSlot;
        if (snap.voicing == dsp->slotVoicing[activeIdx]) {
            const int reversedPos = dsp->crossfadeLength - dsp->crossfadePos;
            if (reversedPos >= dsp->crossfadeLength) {
                // Zero samples of the incoming slot were mixed; cancel fade immediately.
                dsp->crossfadeActive = false;
                dsp->crossfadePos = 0;
            } else {
                // Returning mid-fade to the outgoing voicing: reverse smoothly without click.
                dsp->activeSlot = incomingSlot;
                dsp->crossfadePos = std::max(0, reversedPos);
            }
        }
        const size_t curActive = static_cast<size_t>(dsp->activeSlot);
        if (dsp->slotQuality[curActive] != snap.quality) {
            dsp->vibes[curActive].set_quality_mode(static_cast<VibeQualityMode>(snap.quality));
            dsp->slotQuality[curActive] = snap.quality;
        }
        dsp->vibes[curActive].set_user_params(userParams);
        if (dsp->crossfadeActive) {
            const size_t curIncoming = static_cast<size_t>(1 - dsp->activeSlot);
            if (dsp->slotQuality[curIncoming] != snap.quality) {
                dsp->vibes[curIncoming].set_quality_mode(static_cast<VibeQualityMode>(snap.quality));
                dsp->slotQuality[curIncoming] = snap.quality;
            }
            dsp->vibes[curIncoming].set_user_params(userParams);
        }
    }

    // Host tempo & phase synchronization (M4.3 / M4.1B).
    // Zero-length callbacks must not advance phase, consume correction time, or perturb transport state;
    // however, an explicit stopped transport report still unlocks tracking for next-block reacquisition.
    auto unlockHostPhaseLock = [&]() {
        dsp->transportLocked = false;
        transportPhase.store(-1.0f, std::memory_order_relaxed);
        dsp->vibes[static_cast<size_t>(dsp->activeSlot)].set_host_phase_lock(false, 0.0, 0.0, false);
        if (dsp->crossfadeActive) {
            dsp->vibes[static_cast<size_t>(1 - dsp->activeSlot)].set_host_phase_lock(false, 0.0, 0.0, false);
        }
    };

    const bool tempoSyncEnabled = snap.vibeParams[static_cast<size_t>(VibeParamId::TempoSync)] >= 0.5f;
    if (totalFrames > 0 && channels > 0) {
        const bool syncPhaseActive = tempoSyncEnabled && snap.phaseLock
            && transport.isPlaying && transport.bpm > 0.0f && transport.hasPpq;
        if (syncPhaseActive) {
            const double division = juce::jlimit(
                0.25, 16.0,
                static_cast<double>(snap.vibeParams[static_cast<size_t>(VibeParamId::TempoDivisionBeats)]));
            const double hostPhase = wrapUnitPhase(transport.ppq / division);
            const double baseInc = static_cast<double>(transport.bpm) / (60.0 * division * dsp->preparedSampleRate);
            transportPhase.store(static_cast<float>(hostPhase), std::memory_order_relaxed);

            const auto& activeVibe = dsp->vibes[static_cast<size_t>(dsp->activeSlot)];
            const double ppqErr = transport.ppq - dsp->expectedNextPpq;
            const double forwardTol = std::max(
                0.01,
                0.5 * static_cast<double>(std::max(1, dsp->prevFrames))
                    * std::max(dsp->prevBpm, static_cast<double>(transport.bpm))
                    / (60.0 * dsp->preparedSampleRate));
            const double phaseErr = wrapSignedHalfPhase(hostPhase - activeVibe.host_locked_phase());

            const bool snapPhase = !dsp->transportLocked
                || !activeVibe.is_host_phase_locked()
                || (transport.ppq < dsp->prevPpq - 1.0e-6)
                || (std::abs(ppqErr) > forwardTol)
                || (std::abs(phaseErr) > 0.02);

            const double corrResidual = (!snapPhase && std::abs(phaseErr) > 1.0e-12) ? phaseErr : 0.0;
            lastPhaseError.store(phaseErr, std::memory_order_relaxed);
            if (snapPhase) {
                hostPhaseSnapCount.fetch_add(1u, std::memory_order_relaxed);
            }

            dsp->vibes[static_cast<size_t>(dsp->activeSlot)].set_host_phase_lock(
                true, hostPhase, baseInc, snapPhase, corrResidual, dsp->phaseCorrAlphaPerSample);
            if (dsp->crossfadeActive) {
                dsp->vibes[static_cast<size_t>(1 - dsp->activeSlot)].set_host_phase_lock(
                    true, hostPhase, baseInc, snapPhase, corrResidual, dsp->phaseCorrAlphaPerSample);
            }

            dsp->prevPpq = transport.ppq;
            dsp->prevBpm = static_cast<double>(transport.bpm);
            dsp->prevFrames = totalFrames;
            dsp->expectedNextPpq = transport.ppq
                + static_cast<double>(totalFrames) * (static_cast<double>(transport.bpm) / (60.0 * dsp->preparedSampleRate));
            dsp->transportLocked = true;
        } else {
            unlockHostPhaseLock();
        }
    } else if (transport.hasPosition && !transport.isPlaying) {
        unlockHostPhaseLock();
    }

    auto publishPhaseTelemetry = [&]() {
        const size_t activeSlotIdx = static_cast<size_t>(dsp->activeSlot);
        activeDspPhase.store(dsp->vibes[activeSlotIdx].lfo_phase(), std::memory_order_relaxed);
        incomingDspPhase.store(
            dsp->crossfadeActive ? dsp->vibes[static_cast<size_t>(1 - dsp->activeSlot)].lfo_phase() : -1.0f,
            std::memory_order_relaxed);
        activeHostBasePhase.store(dsp->vibes[activeSlotIdx].host_locked_phase(), std::memory_order_relaxed);
    };

    if (totalFrames <= 0 || channels <= 0) {
        publishPhaseTelemetry();
        publishOpticalTelemetry(snap.bypass, tempoSyncEnabled, dsp->transportLocked);
        outputMeterLeft.store(0.0f, std::memory_order_relaxed);
        outputMeterRight.store(0.0f, std::memory_order_relaxed);
        return;
    }

    const float bypassTarget = snap.bypass ? 0.0f : 1.0f;
    auto clearBypassAudioHistory = [&]() {
        if (dsp->crossfadeActive) {
            dsp->activeSlot = 1 - dsp->activeSlot;
            dsp->crossfadeActive = false;
            dsp->crossfadePos = 0;
        }
        dsp->vibes[static_cast<size_t>(dsp->activeSlot)].clear_audio_history_keep_modulation();
        dsp->outputConditioner.reset(static_cast<float>(dsp->preparedSampleRate), 0xC001C0DEu);
        dsp->bypassAudioCleared = true;
    };

    if (dsp->bypassEffectLevel <= 0.0f && bypassTarget <= 0.0f) {
        if (!dsp->bypassAudioCleared) {
            clearBypassAudioHistory();
        }
    } else if (dsp->bypassAudioCleared && bypassTarget > 0.0f) {
        dsp->outputConditioner.reset(static_cast<float>(dsp->preparedSampleRate), 0xC001C0DEu);
        dsp->bypassAudioCleared = false;
    }

    float blockPeakL = 0.0f;
    float blockPeakR = 0.0f;

    int pos = 0;
    while (pos < totalFrames) {
        int n = juce::jmin<int>(PERIOD, totalFrames - pos);
        if (dsp->crossfadeActive && dsp->crossfadePos < dsp->crossfadeLength) {
            n = juce::jmin(n, dsp->crossfadeLength - dsp->crossfadePos);
        }

        const float* srcL = buffer.getReadPointer(0, pos);
        const float* srcR = (channels > 1) ? buffer.getReadPointer(1, pos) : srcL;
        for (int i = 0; i < n; ++i) {
            dsp->inL[static_cast<size_t>(i)] = srcL[i];
            dsp->inR[static_cast<size_t>(i)] = srcR[i];
        }
        for (int i = n; i < PERIOD; ++i) {
            dsp->inL[static_cast<size_t>(i)] = 0.0f;
            dsp->inR[static_cast<size_t>(i)] = 0.0f;
        }

        const bool inSettledBypass = (dsp->bypassEffectLevel <= 0.0f && bypassTarget <= 0.0f);
        if (inSettledBypass && !dsp->bypassAudioCleared) {
            clearBypassAudioHistory();
        }
        float* dspInL = inSettledBypass ? dsp->zeroBuf.data() : dsp->inL.data();
        float* dspInR = inSettledBypass ? dsp->zeroBuf.data() : dsp->inR.data();

        const size_t activeIdx = static_cast<size_t>(dsp->activeSlot);
        const size_t incomingIdx = static_cast<size_t>(1 - dsp->activeSlot);
        dsp->vibes[activeIdx].out(dspInL, dspInR, n);
        if (dsp->crossfadeActive) {
            dsp->vibes[incomingIdx].out(dspInL, dspInR, n);
        }

        float* dstL = buffer.getWritePointer(0, pos);
        float* dstR = (channels > 1) ? buffer.getWritePointer(1, pos) : nullptr;
        const float invFadeLen = 1.0f / static_cast<float>(std::max(1, dsp->crossfadeLength));

        for (int i = 0; i < n; ++i) {
            const size_t si = static_cast<size_t>(i);
            float wetL = dsp->outL[activeIdx][si];
            float wetR = dsp->outR[activeIdx][si];

            if (dsp->crossfadeActive) {
                const float t = static_cast<float>(dsp->crossfadePos) * invFadeLen;
                const float wIn = 0.5f - 0.5f * std::cos(kPi * t);
                const float wOut = 1.0f - wIn;
                wetL = wOut * wetL + wIn * dsp->outL[incomingIdx][si];
                wetR = wOut * wetR + wIn * dsp->outR[incomingIdx][si];
                ++dsp->crossfadePos;
            }

            if (!inSettledBypass) {
                dsp->outputConditioner.process_frame(wetL, wetR, &wetL, &wetR);
            }

            if (bypassTarget > dsp->bypassEffectLevel) {
                dsp->bypassEffectLevel = std::min(1.0f, dsp->bypassEffectLevel + dsp->bypassRampStep);
            } else if (bypassTarget < dsp->bypassEffectLevel) {
                dsp->bypassEffectLevel = std::max(0.0f, dsp->bypassEffectLevel - dsp->bypassRampStep);
            }

            const float dryL = dsp->inL[si];
            const float dryR = dsp->inR[si];
            float mixedL = dryL;
            float mixedR = dryR;
            if (dsp->bypassEffectLevel >= 1.0f) {
                mixedL = wetL;
                mixedR = wetR;
            } else if (dsp->bypassEffectLevel > 0.0f) {
                mixedL = dryL + dsp->bypassEffectLevel * (wetL - dryL);
                mixedR = dryR + dsp->bypassEffectLevel * (wetR - dryR);
            }

            dstL[i] = mixedL;
            if (dstR != nullptr) {
                dstR[i] = mixedR;
            }

            blockPeakL = juce::jmax(blockPeakL, std::abs(mixedL));
            if (channels > 1) {
                blockPeakR = juce::jmax(blockPeakR, std::abs(mixedR));
            }
        }

        if (dsp->crossfadeActive && dsp->crossfadePos >= dsp->crossfadeLength) {
            dsp->activeSlot = 1 - dsp->activeSlot;
            dsp->crossfadeActive = false;
            dsp->crossfadePos = 0;
        }

        pos += n;
    }

    if (dsp->bypassEffectLevel <= 0.0f && bypassTarget <= 0.0f && !dsp->bypassAudioCleared) {
        clearBypassAudioHistory();
    }

    dsp->hasProcessedAudioAfterPrepare = true;

    for (int ch = 2; ch < channels; ++ch) {
        buffer.clear(ch, 0, totalFrames);
    }
    if (channels == 1) {
        blockPeakR = blockPeakL;
    }

    publishPhaseTelemetry();
    publishOpticalTelemetry(snap.bypass, tempoSyncEnabled, dsp->transportLocked);
    outputMeterLeft.store(juce::jlimit(0.0f, 1.0f, blockPeakL), std::memory_order_relaxed);
    outputMeterRight.store(juce::jlimit(0.0f, 1.0f, blockPeakR), std::memory_order_relaxed);
}

juce::AudioProcessorEditor* Pico2VibeAudioProcessor::createEditor() {
    return new Pico2VibeAudioProcessorEditor(*this);
}

bool Pico2VibeAudioProcessor::hasEditor() const { return true; }
const juce::String Pico2VibeAudioProcessor::getName() const { return JucePlugin_Name; }
bool Pico2VibeAudioProcessor::acceptsMidi() const { return false; }
bool Pico2VibeAudioProcessor::producesMidi() const { return false; }
bool Pico2VibeAudioProcessor::isMidiEffect() const { return false; }
double Pico2VibeAudioProcessor::getTailLengthSeconds() const { return kTailLengthSeconds; }

juce::AudioProcessorParameter* Pico2VibeAudioProcessor::getBypassParameter() const {
    return parameters.getParameter(kBypassParamId);
}

int Pico2VibeAudioProcessor::getNumPrograms() { return customProgramIndex() + 1; }
int Pico2VibeAudioProcessor::getCurrentProgram() { return currentProgram.load(std::memory_order_relaxed); }
void Pico2VibeAudioProcessor::setCurrentProgram(int index) { applyFactoryPreset(index); }

void Pico2VibeAudioProcessor::selectProgramFromEditor(int index) {
    setCurrentProgram(index);
    updateHostDisplay(juce::AudioProcessorListener::ChangeDetails {}
                          .withProgramChanged(true)
                          .withNonParameterStateChanged(true));
}

const juce::String Pico2VibeAudioProcessor::getProgramName(int index) {
    if (index == customProgramIndex()) return "Custom";
    if (index < 0 || index >= customProgramIndex()) return {};
    return kFactoryPresets[index].name;
}

void Pico2VibeAudioProcessor::changeProgramName(int index, const juce::String& newName) {
    juce::ignoreUnused(index, newName);
}

void Pico2VibeAudioProcessor::getStateInformation(juce::MemoryBlock& destData) {
    const juce::ScopedLock lock(stateControlLock);
    if (auto state = createSoundState(); state.isValid()) {
        const int activeSlot = currentComparisonSlot.load(std::memory_order_relaxed);
        const auto currentSound = serializeComparisonState(state);
        comparisonStates[static_cast<size_t>(activeSlot)] = currentSound;
        const auto slots = comparisonStates;
        state.setProperty(kComparisonSlotProperty, activeSlot, nullptr);
        state.setProperty(kComparisonStateAProperty, slots[0].toBase64Encoding(), nullptr);
        state.setProperty(kComparisonStateBProperty, slots[1].toBase64Encoding(), nullptr);
        std::unique_ptr<juce::XmlElement> xml(state.createXml());
        copyXmlToBinary(*xml, destData);
    }
}

void Pico2VibeAudioProcessor::setStateInformation(const void* data, int sizeInBytes) {
    std::unique_ptr<juce::XmlElement> xml(getXmlFromBinary(data, sizeInBytes));
    if (xml != nullptr && xml->hasTagName(parameters.state.getType())) {
        auto restoredState = juce::ValueTree::fromXml(*xml);
        const int activeSlot = juce::jlimit(
            0, 1, static_cast<int>(restoredState.getProperty(kComparisonSlotProperty, 0)));
        std::array<juce::MemoryBlock, 2> slots;
        const bool hasSlotA = decodeComparisonState(
            restoredState.getProperty(kComparisonStateAProperty), parameters.state.getType(), slots[0]);
        const bool hasSlotB = decodeComparisonState(
            restoredState.getProperty(kComparisonStateBProperty), parameters.state.getType(), slots[1]);
        restoredState.removeProperty(kComparisonSlotProperty, nullptr);
        restoredState.removeProperty(kComparisonStateAProperty, nullptr);
        restoredState.removeProperty(kComparisonStateBProperty, nullptr);

        const juce::ScopedLock lock(stateControlLock);
        if (!restoreSoundState(restoredState, false)) return;

        const auto restoredSound = serializeSoundState();
        comparisonStates[0] = hasSlotA ? slots[0] : restoredSound;
        comparisonStates[1] = hasSlotB ? slots[1] : restoredSound;
        currentComparisonSlot.store(activeSlot, std::memory_order_relaxed);
    }
}

juce::ValueTree Pico2VibeAudioProcessor::createSoundState() {
    const juce::ScopedLock lock(stateControlLock);
    auto state = parameters.copyState();
    state.removeProperty(kComparisonSlotProperty, nullptr);
    state.removeProperty(kComparisonStateAProperty, nullptr);
    state.removeProperty(kComparisonStateBProperty, nullptr);
    state.setProperty(kStateVersionProperty, kCurrentStateVersion, nullptr);
    state.setProperty("program", currentProgram.load(std::memory_order_relaxed), nullptr);
    return state;
}

juce::MemoryBlock Pico2VibeAudioProcessor::serializeSoundState() {
    return serializeComparisonState(createSoundState());
}

bool Pico2VibeAudioProcessor::restoreSoundState(
    const juce::ValueTree& state,
    bool preserveGlobalControls) {
    if (!state.isValid() || state.getType() != parameters.state.getType()) return false;

    const juce::ScopedLock lock(stateControlLock);
    const auto fallback = buildRawSnapshot();
    const int restoredProgram = juce::jlimit(
        0, getNumPrograms() - 1,
        static_cast<int>(state.getProperty(
            "program", currentProgram.load(std::memory_order_relaxed))));
    auto restoredState = addMissingParameterDefaults(state, parameters);
    restoredState.setProperty(kStateVersionProperty, kCurrentStateVersion, nullptr);
    restoredState.setProperty("program", restoredProgram, nullptr);
    if (preserveGlobalControls) {
        restoredState.getChildWithProperty("id", kBypassParamId).setProperty(
            "value", fallback.bypass ? 1.0f : 0.0f, nullptr);
        restoredState.getChildWithProperty("id", kQualityParamId).setProperty(
            "value", static_cast<float>(fallback.quality), nullptr);
    }

    const auto nextSnap = extractSnapshotFromState(restoredState, fallback, parameters);
    auto publishedSnap = nextSnap;
    publishedSnap.preserveLiveGlobals = preserveGlobalControls;
    ScopedProgramTrackingSuppress suppress(suppressProgramTrackingCount);
    pico2vibe::runtime::CoherentParamSync::ScopedBatchPublish batch(paramSync, publishedSnap);
    if (preserveGlobalControls) {
        // Update only musical parameters via APVTS so concurrent host automation on
        // global Quality and Bypass is never overwritten by a stale fallback snapshot.
        auto setMusicalParam = [&](const char* id, float val) {
            if (auto* param = parameters.getParameter(id)) {
                param->setValueNotifyingHost(param->convertTo0to1(val));
            }
        };
        setMusicalParam(kVoicingParamId, static_cast<float>(nextSnap.voicing));
        setMusicalParam(kPhaseLockParamId, nextSnap.phaseLock ? 1.0f : 0.0f);
        for (uint32_t i = 0; i < vibe_param_count(); ++i) {
            const auto id = paramIdFromIndex(i);
            setMusicalParam(vibe_param_metadata(id).stable_name, nextSnap.vibeParams[i]);
        }
    } else {
        parameters.replaceState(restoredState);
        forceParameterValuesFromState(restoredState, parameters);
    }
    currentProgram.store(restoredProgram, std::memory_order_relaxed);
    return true;
}

Pico2VibeAudioProcessor::ValueTreeState::ParameterLayout Pico2VibeAudioProcessor::createParameterLayout() {
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;
    params.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID(kVoicingParamId, 1), "Voicing", voicingChoices(), 0));
    params.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID(kQualityParamId, 1), "Quality", qualityChoices(), 1));
    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID(kBypassParamId, 1), "Bypass", false));
    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID(kPhaseLockParamId, 1), "Transport Phase Lock", true));

    for (uint32_t i = 0; i < vibe_param_count(); ++i) {
        const auto id = paramIdFromIndex(i);
        const auto meta = vibe_param_metadata(id);
        const float defaultValue = pluginDefaultFor(id);
        if ((meta.flags & VibeParamFlagBoolean) != 0) {
            params.push_back(std::make_unique<juce::AudioParameterBool>(
                juce::ParameterID(meta.stable_name, 1), meta.label, defaultValue >= 0.5f));
        } else {
            params.push_back(std::make_unique<juce::AudioParameterFloat>(
                juce::ParameterID(meta.stable_name, 1),
                meta.label,
                rangeFor(id),
                defaultValue,
                unitSuffix(id),
                juce::AudioProcessorParameter::genericParameter,
                nullptr,
                nullptr));
        }
    }

    return { params.begin(), params.end() };
}

juce::StringArray Pico2VibeAudioProcessor::factoryPresetNames() {
    juce::StringArray names;
    for (const auto& preset : kFactoryPresets) names.add(preset.name);
    return names;
}

int Pico2VibeAudioProcessor::customProgramIndex() {
    return static_cast<int>(std::size(kFactoryPresets));
}

juce::StringArray Pico2VibeAudioProcessor::voicingChoices() {
    return { "Classic Chorus", "Classic Vibrato", "Deep Throb", "Modern Wide", "Vintage Uni-Vibe Chorus",
             "Deep Hendrix Swirl", "Trower Lead", "Gentle Clean Vibe", "Wide Stereo Dream", "Vintage Vibrato",
             "Shallow Always-On", "Psychedelic Slow Sweep", "Fast Rotary-ish Vibe", "Bass/Synth Friendly",
             "Lo-Fi Lamp Drift", "Modern Hi-Fi Phase Vibe" };
}

juce::StringArray Pico2VibeAudioProcessor::qualityChoices() {
    return { "Eco", "Standard", "High" };
}

float Pico2VibeAudioProcessor::getOutputMeterLeft() const {
    return outputMeterLeft.load(std::memory_order_relaxed);
}

float Pico2VibeAudioProcessor::getOutputMeterRight() const {
    return outputMeterRight.load(std::memory_order_relaxed);
}

float Pico2VibeAudioProcessor::getHostTempoBpm() const {
    return hostTempoBpm.load(std::memory_order_relaxed);
}

float Pico2VibeAudioProcessor::getTransportPhase() const {
    return transportPhase.load(std::memory_order_relaxed);
}

bool Pico2VibeAudioProcessor::tryGetOpticalTelemetry(
    pico2vibe::runtime::OpticalTelemetrySnapshot& destination) const noexcept {
    return opticalTelemetry.tryRead(destination);
}

float Pico2VibeAudioProcessor::getLampBrightness() const noexcept {
    return opticalTelemetry.readLampBrightness();
}

pico2vibe::runtime::OpticalTelemetryChannel::ScopedWriteTransactionForTesting
Pico2VibeAudioProcessor::createOpticalTelemetryContentionScopeForTesting() noexcept {
    return pico2vibe::runtime::OpticalTelemetryChannel::ScopedWriteTransactionForTesting(opticalTelemetry);
}

void Pico2VibeAudioProcessor::publishOpticalTelemetry(bool bypassed,
                                                      bool tempoSynced,
                                                      bool phaseLocked,
                                                      bool updateCellMaxOhms) noexcept {
    if (dsp == nullptr) {
        return;
    }
    const auto& activeVibe = dsp->vibes[static_cast<size_t>(dsp->activeSlot)];
    const auto& leftFrame = activeVibe.optical_frame(0);
    const auto& rightFrame = activeVibe.optical_frame(1);
    if (updateCellMaxOhms) {
        opticalTelemetry.publishWithCellMaxOhms(
            leftFrame.brightness,
            rightFrame.brightness,
            leftFrame.drive,
            rightFrame.drive,
            leftFrame.phase,
            rightFrame.phase,
            leftFrame.resistance,
            leftFrame.resistance,
            static_cast<float>(dsp->preparedSampleRate),
            bypassed,
            tempoSynced,
            phaseLocked);
    } else {
        opticalTelemetry.publish(
            leftFrame.brightness,
            rightFrame.brightness,
            leftFrame.drive,
            rightFrame.drive,
            leftFrame.phase,
            rightFrame.phase,
            leftFrame.resistance,
            static_cast<float>(dsp->preparedSampleRate),
            bypassed,
            tempoSynced,
            phaseLocked);
    }
}

int Pico2VibeAudioProcessor::getComparisonSlot() const {
    return currentComparisonSlot.load(std::memory_order_relaxed);
}

float Pico2VibeAudioProcessor::getActiveDspPhaseForTesting() const noexcept {
    return activeDspPhase.load(std::memory_order_relaxed);
}

float Pico2VibeAudioProcessor::getIncomingDspPhaseForTesting() const noexcept {
    return incomingDspPhase.load(std::memory_order_relaxed);
}

double Pico2VibeAudioProcessor::getActiveHostBasePhaseForTesting() const noexcept {
    return activeHostBasePhase.load(std::memory_order_relaxed);
}

double Pico2VibeAudioProcessor::getLastPhaseErrorForTesting() const noexcept {
    return lastPhaseError.load(std::memory_order_relaxed);
}

uint64_t Pico2VibeAudioProcessor::getHostPhaseSnapCountForTesting() const noexcept {
    return hostPhaseSnapCount.load(std::memory_order_relaxed);
}

const char* Pico2VibeAudioProcessor::getProductionCalibrationId() noexcept {
    return pico2vibe::kProductionOpticalCalibrationId;
}

const char* Pico2VibeAudioProcessor::getProductionDspFreezeId() noexcept {
    return pico2vibe::kProductionDspFreezeId;
}

uint64_t Pico2VibeAudioProcessor::getOpticalCalibrationFingerprintForTesting(int slot, int lane) const noexcept {
    if (dsp == nullptr) return 0u;
    const size_t s = static_cast<size_t>(juce::jlimit(0, 1, slot));
    const auto& cal = (lane == 0)
        ? dsp->vibes[s].optical_calibration()
        : dsp->vibes[s].studio_optical_calibration();
    return pico2vibe::optical_calibration_fingerprint_u64(cal);
}

bool Pico2VibeAudioProcessor::isProductionOpticalCalibrationActiveForTesting() const noexcept {
    if (dsp == nullptr) return false;
    for (size_t s = 0; s < 2; ++s) {
        const auto& v = dsp->vibes[s];
        if (v.get_processing_variant() != ProcessingVariant::Studio) return false;
        if (v.get_optical_topology() != OpticalTopology::StudioStereo) return false;
        if (v.get_optical_mode() != OpticalMode::ReferenceOptical) return false;
        if (v.is_nominal_components()) return false;
        if (pico2vibe::optical_calibration_fingerprint_u64(v.optical_calibration())
            != pico2vibe::kProductionOpticalFingerprintVariedU64) {
            return false;
        }
        if (pico2vibe::optical_calibration_fingerprint_u64(v.studio_optical_calibration())
            != pico2vibe::kProductionOpticalFingerprintVariedU64) {
            return false;
        }
    }
    return true;
}

void Pico2VibeAudioProcessor::selectComparisonSlot(int slot) {
    const int selectedSlot = juce::jlimit(0, 1, slot);
    bool switched = false;
    {
        const juce::ScopedLock lock(stateControlLock);
        const int previousSlot = currentComparisonSlot.load(std::memory_order_relaxed);
        if (selectedSlot == previousSlot) return;

        const auto currentSound = serializeSoundState();
        comparisonStates[static_cast<size_t>(previousSlot)] = currentSound;
        const auto targetSound = comparisonStates[static_cast<size_t>(selectedSlot)];

        auto xml = getXmlFromBinary(targetSound.getData(), static_cast<int>(targetSound.getSize()));
        if (xml == nullptr) return;
        if (!restoreSoundState(juce::ValueTree::fromXml(*xml), true)) return;

        currentComparisonSlot.store(selectedSlot, std::memory_order_relaxed);
        switched = true;
    }

    if (switched) {
        updateHostDisplay(juce::AudioProcessorListener::ChangeDetails {}
                              .withProgramChanged(true)
                              .withNonParameterStateChanged(true));
    }
}

AudioParamSnapshot Pico2VibeAudioProcessor::buildRawSnapshot() const noexcept {
    AudioParamSnapshot snap {};
    snap.voicing = juce::jlimit(
        0, static_cast<int>(kVibeVoicingCount) - 1,
        voicingParamPtr != nullptr ? juce::roundToInt(voicingParamPtr->load(std::memory_order_relaxed)) : 0);
    snap.quality = juce::jlimit(
        0, 2,
        qualityParamPtr != nullptr ? juce::roundToInt(qualityParamPtr->load(std::memory_order_relaxed)) : 1);
    snap.bypass = bypassParamPtr != nullptr
        && (bypassParamPtr->load(std::memory_order_relaxed) >= 0.5f);
    snap.phaseLock = phaseLockParamPtr == nullptr
        || (phaseLockParamPtr->load(std::memory_order_relaxed) >= 0.5f);
    for (uint32_t i = 0; i < vibe_param_count(); ++i) {
        const auto* ptr = vibeParamPtrs[i];
        const float raw = (ptr != nullptr) ? ptr->load(std::memory_order_relaxed) : 0.0f;
        const auto id = paramIdFromIndex(i);
        const auto meta = vibe_param_metadata(id);
        snap.vibeParams[i] = ((meta.flags & VibeParamFlagBoolean) != 0)
            ? (raw >= 0.5f ? 1.0f : 0.0f)
            : raw;
    }
    return snap;
}

AudioParamSnapshot Pico2VibeAudioProcessor::readCoherentSnapshot() noexcept {
    auto snap = paramSync.readCoherent([this](AudioParamSnapshot& outSnap) noexcept {
        outSnap = buildRawSnapshot();
    });
    if (snap.preserveLiveGlobals) {
        snap.quality = juce::jlimit(
            0, 2,
            qualityParamPtr != nullptr ? juce::roundToInt(qualityParamPtr->load(std::memory_order_relaxed)) : snap.quality);
        if (bypassParamPtr != nullptr) {
            snap.bypass = (bypassParamPtr->load(std::memory_order_relaxed) >= 0.5f);
        }
    }
    return snap;
}

Pico2VibeAudioProcessor::HostTransportInfo Pico2VibeAudioProcessor::queryHostTransport() const {
    HostTransportInfo result;
    const auto* hostPlayHead = getPlayHead();
    if (hostPlayHead == nullptr) return result;

    const auto position = hostPlayHead->getPosition();
    if (!position.hasValue()) return result;
    result.hasPosition = true;

    const auto bpm = position->getBpm();
    if (bpm.hasValue() && std::isfinite(*bpm) && *bpm > 0.0) {
        result.bpm = juce::jlimit(30.0f, 300.0f, static_cast<float>(*bpm));
    }

    const auto ppq = position->getPpqPosition();
    if (ppq.hasValue() && std::isfinite(*ppq)) {
        result.ppq = *ppq;
        result.hasPpq = true;
    }
    result.isPlaying = position->getIsPlaying();
    return result;
}

void Pico2VibeAudioProcessor::applyFactoryPreset(int index) {
    const int selectedProgram = juce::jlimit(0, getNumPrograms() - 1, index);
    if (selectedProgram == customProgramIndex()) {
        currentProgram.store(selectedProgram, std::memory_order_relaxed);
        return;
    }

    const juce::ScopedLock lock(stateControlLock);
    ScopedProgramTrackingSuppress suppress(suppressProgramTrackingCount);

    const auto& preset = kFactoryPresets[selectedProgram];
    auto snap = buildRawSnapshot();
    snap.voicing = static_cast<int>(preset.voicing);
    snap.phaseLock = true;
    snap.preserveLiveGlobals = true;
    for (uint32_t i = 0; i < vibe_param_count(); ++i) {
        snap.vibeParams[i] = pluginDefaultFor(paramIdFromIndex(i));
    }
    auto assignPresetParam = [&](VibeParamId id, float v) {
        snap.vibeParams[static_cast<size_t>(id)] = v;
    };
    assignPresetParam(VibeParamId::Depth, preset.depth);
    assignPresetParam(VibeParamId::Feedback, preset.feedback);
    assignPresetParam(VibeParamId::Mix, preset.mix);
    assignPresetParam(VibeParamId::LfoRateHz, preset.rateHz);
    assignPresetParam(VibeParamId::InputDrive, preset.drive);
    assignPresetParam(VibeParamId::StereoWidth, preset.width);
    assignPresetParam(VibeParamId::ToneTilt, preset.tone);
    assignPresetParam(VibeParamId::NoiseAmount, preset.noise);
    assignPresetParam(VibeParamId::OutputGain, preset.outputGain);
    assignPresetParam(VibeParamId::SweepMin, preset.sweepMin);
    assignPresetParam(VibeParamId::SweepMax, preset.sweepMax);
    assignPresetParam(VibeParamId::DriftAmount, preset.driftAmount);
    assignPresetParam(VibeParamId::DriftRateHz, preset.driftRateHz);
    assignPresetParam(VibeParamId::PreHpfHz, preset.preHpfHz);
    assignPresetParam(VibeParamId::SatAsymmetry, preset.satAsymmetry);
    assignPresetParam(VibeParamId::SatOutTrim, preset.satOutTrim);
    assignPresetParam(VibeParamId::LampLag, preset.lampLag);

    pico2vibe::runtime::CoherentParamSync::ScopedBatchPublish batch(paramSync, snap);
    setParamValue(kVoicingParamId, static_cast<float>(snap.voicing));
    setParamValue(kPhaseLockParamId, 1.0f);
    for (uint32_t i = 0; i < vibe_param_count(); ++i) {
        const auto id = paramIdFromIndex(i);
        setParamValue(vibe_param_metadata(id).stable_name, snap.vibeParams[i]);
    }
    currentProgram.store(selectedProgram, std::memory_order_relaxed);
}

void Pico2VibeAudioProcessor::setParamValue(const char* id, float value) {
    if (auto* param = parameters.getParameter(id)) {
        param->beginChangeGesture();
        param->setValueNotifyingHost(param->convertTo0to1(value));
        param->endChangeGesture();
    }
}

void Pico2VibeAudioProcessor::setProgramTrackingEnabled(bool enabled) {
    const auto updateListener = [this, enabled](const char* id) {
        if (enabled) parameters.addParameterListener(id, this);
        else parameters.removeParameterListener(id, this);
    };

    updateListener(kVoicingParamId);
    updateListener(kPhaseLockParamId);
    for (uint32_t i = 0; i < vibe_param_count(); ++i) {
        updateListener(vibe_param_metadata(paramIdFromIndex(i)).stable_name);
    }
}

void Pico2VibeAudioProcessor::parameterChanged(const juce::String& parameterID, float newValue) {
    juce::ignoreUnused(parameterID, newValue);
    if (suppressProgramTrackingCount.load(std::memory_order_acquire) > 0) return;

    const int custom = customProgramIndex();
    currentProgram.store(custom, std::memory_order_relaxed);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
    return new Pico2VibeAudioProcessor();
}
