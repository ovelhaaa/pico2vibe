#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "TestHarness.h"

#include "dsp/vibe_core.hpp"
#include "dsp/factory_presets.hpp"
#include "dsp/production_optical_calibration.hpp"

#include <array>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <sstream>
#include <iostream>
#include <vector>

namespace {

using namespace pico2vibe::test;

// Independent literal M5.1 cand_b_refit reference.
OpticalCalibration makeExperimentalBRefit() {
    OpticalCalibration c;
    c.lampAttack = 0.02880f;
    c.lampRelease = 0.08680f;
    c.lampGamma = 1.50000f;
    c.lampBias = 0.4214146236122678f;
    c.intensityBias = 0.053932325649448006f;
    c.lampDrive = 0.9713332182202683f;
    c.ldrAttack = 0.00300f;
    c.ldrRelease = 0.01200f;
    c.ldrCurve = 1.20000f;
    c.regionPower = 2.5428810396024337f;
    c.tolerance = 0.01200f;
    return c;
}

void verifyBRefitActive(const Pico2VibeAudioProcessor& proc, const std::string& stage) {
    require(proc.isProductionOpticalCalibrationActiveForTesting(),
            "Production B_REFIT calibration inactive at stage: " + stage);
    for (int slot = 0; slot < 2; ++slot) {
        for (int lane = 0; lane < 2; ++lane) {
            require(proc.getOpticalCalibrationFingerprintForTesting(slot, lane) ==
                        pico2vibe::kProductionOpticalFingerprintVariedU64,
                    "Unexpected fingerprint at stage=" + stage + " slot=" + std::to_string(slot)
                    + " lane=" + std::to_string(lane));
        }
    }
}

void fillTestSignal(juce::AudioBuffer<float>& buf, int64_t offset, double sr) {
    for (int i = 0; i < buf.getNumSamples(); ++i) {
        const double t = static_cast<double>(offset + i) / sr;
        const float l = static_cast<float>(
            0.22 * std::sin(2.0 * kPiD * 220.0 * t) + 0.11 * std::sin(2.0 * kPiD * 990.0 * t));
        const float r = static_cast<float>(
            0.20 * std::sin(2.0 * kPiD * 220.0 * t + 0.2) + 0.10 * std::sin(2.0 * kPiD * 1320.0 * t));
        buf.setSample(0, i, l);
        if (buf.getNumChannels() > 1) buf.setSample(1, i, r);
    }
}

void testJuceWrapperEquivalenceVsExperimentalBRefit() {
    const OpticalCalibration expCal = makeExperimentalBRefit();
    struct GroupCase { int preset; bool chorus; float rate; float depth; float fb; float mix; float drive; float smin; float smax; float lag; };
    const std::vector<GroupCase> cases = {
        {0, true, 0.78f, 0.76f, 0.25f, 0.50f, 1.55f, 0.56f, 0.96f, 1.10f},
        {-1, true, 0.35f, 0.90f, 0.45f, 0.55f, 1.80f, 0.48f, 1.00f, 1.30f},
        {-1, true, 1.10f, 0.80f, 0.30f, 0.50f, 1.55f, 0.56f, 0.96f, 1.00f},
        {8, true, 4.60f, 0.42f, 0.10f, 0.38f, 1.35f, 0.60f, 0.88f, 0.55f},
        {5, false, 1.05f, 0.64f, 0.14f, 1.00f, 1.35f, 0.58f, 0.92f, 1.12f},
        {7, true, 0.55f, 0.40f, 0.07f, 0.28f, 1.00f, 0.62f, 0.86f, 0.85f},
    };

    constexpr double sr = 44100.0;
    constexpr int blockSize = 127;
    constexpr int totalSamples = 22050;

    for (size_t idx = 0; idx < cases.size(); ++idx) {
        const auto& c = cases[idx];
        Pico2VibeAudioProcessor proc;
        proc.prepareToPlay(sr, blockSize);
        setParameter(proc, "quality", 2.0f);
        setParameter(proc, "phase_lock", 0.0f);

        std::array<float, PERIOD> outL{}, outR{};
        Vibe refVibe(outL.data(), outR.data());
        refVibe.prepare(static_cast<float>(sr));
        refVibe.reseed(1u);

        if (c.preset >= 0) {
            proc.setCurrentProgram(c.preset);
            const auto& fp = pico2vibe::kFactoryPresets[c.preset];
            auto checkPresetParam = [&](VibeParamId id, float expected) {
                const float actual = getParameterValue(proc, vibe_param_metadata(id).stable_name);
                require(std::fabs(actual - expected) <= 1.0e-5f,
                        "APVTS preset parameter mismatch for "
                            + std::string(vibe_param_metadata(id).stable_name));
                refVibe.set_param(id, actual);
            };
            refVibe.set_voicing(fp.voicing);
            refVibe.set_quality_mode(VibeQualityMode::High);
            checkPresetParam(VibeParamId::Depth, fp.depth);
            checkPresetParam(VibeParamId::Feedback, fp.feedback);
            checkPresetParam(VibeParamId::Mix, fp.mix);
            checkPresetParam(VibeParamId::LfoRateHz, fp.rateHz);
            checkPresetParam(VibeParamId::InputDrive, fp.drive);
            checkPresetParam(VibeParamId::StereoWidth, fp.width);
            checkPresetParam(VibeParamId::ToneTilt, fp.tone);
            checkPresetParam(VibeParamId::NoiseAmount, fp.noise);
            checkPresetParam(VibeParamId::OutputGain, fp.outputGain);
            checkPresetParam(VibeParamId::SweepMin, fp.sweepMin);
            checkPresetParam(VibeParamId::SweepMax, fp.sweepMax);
            checkPresetParam(VibeParamId::DriftAmount, fp.driftAmount);
            checkPresetParam(VibeParamId::DriftRateHz, fp.driftRateHz);
            checkPresetParam(VibeParamId::PreHpfHz, fp.preHpfHz);
            checkPresetParam(VibeParamId::SatAsymmetry, fp.satAsymmetry);
            checkPresetParam(VibeParamId::SatOutTrim, fp.satOutTrim);
            checkPresetParam(VibeParamId::LampLag, fp.lampLag);
        } else {
            setParameter(proc, "voicing", 0.0f);
            setParameter(proc, "depth", c.depth);
            setParameter(proc, "feedback", c.fb);
            setParameter(proc, "mix", c.mix);
            setParameter(proc, "lfo_rate_hz", c.rate);
            setParameter(proc, "input_drive", c.drive);
            setParameter(proc, "sweep_min", c.smin);
            setParameter(proc, "sweep_max", c.smax);
            setParameter(proc, "lamp_lag", c.lag);
            setParameter(proc, "noise_amount", 0.0f);

            refVibe.set_voicing(VibeVoicing::ClassicChorus);
            refVibe.set_quality_mode(VibeQualityMode::High);
            VibeUserParams up;
            for (uint32_t p = 0; p < vibe_param_count(); ++p) {
                const auto id = static_cast<VibeParamId>(p);
                *vibe_param_slot(up, id) = getParameterValue(proc, vibe_param_metadata(id).stable_name);
            }
            refVibe.set_user_params(up);
            refVibe.mode_chorus = c.chorus;
        }
        refVibe.set_optical_calibration(expCal);
        refVibe.snap_smoothed_params();

        VibeOutputConditioner refCond;
        refCond.configure(VibeOutputConditionerConfig{});
        refCond.reset(static_cast<float>(sr), 0xC001C0DEu);

        double maxErr = 0.0;
        for (int pos = 0; pos < totalSamples; pos += blockSize) {
            const int frames = std::min(blockSize, totalSamples - pos);
            juce::AudioBuffer<float> buf(2, frames);
            fillTestSignal(buf, pos, sr);
            juce::MidiBuffer midi;

            std::vector<float> expL(static_cast<size_t>(frames)), expR(static_cast<size_t>(frames));
            int subPos = 0;
            while (subPos < frames) {
                const int n = std::min<int>(PERIOD, frames - subPos);
                std::array<float, PERIOD> il{}, ir{};
                for (int i = 0; i < n; ++i) {
                    il[static_cast<size_t>(i)] = buf.getSample(0, subPos + i);
                    ir[static_cast<size_t>(i)] = buf.getSample(1, subPos + i);
                }
                refVibe.out(il.data(), ir.data(), n);
                for (int i = 0; i < n; ++i) {
                    float wl = outL[static_cast<size_t>(i)];
                    float wr = outR[static_cast<size_t>(i)];
                    refCond.process_frame(wl, wr, &wl, &wr);
                    expL[static_cast<size_t>(subPos + i)] = wl;
                    expR[static_cast<size_t>(subPos + i)] = wr;
                }
                subPos += n;
            }

            proc.processBlock(buf, midi);
            for (int i = 0; i < frames; ++i) {
                const size_t si = static_cast<size_t>(i);
                const float actL = buf.getSample(0, i);
                const float actR = buf.getSample(1, i);
                const float refL = expL[si];
                const float refR = expR[si];
                require(std::isfinite(actL) && std::isfinite(actR) && std::isfinite(refL) && std::isfinite(refR),
                        "Non-finite audio sample in JUCE wrapper equivalence check");
                maxErr = std::max(maxErr, static_cast<double>(std::abs(actL - refL)));
                maxErr = std::max(maxErr, static_cast<double>(std::abs(actR - refR)));
            }
        }
        if (maxErr > 0.0) {
            std::ostringstream oss;
            oss << "JUCE VST3 wrapper diverged from experimental G_studio_b_refit at group "
                << idx << ": maxErr=" << std::scientific << std::setprecision(9) << maxErr;
            require(false, oss.str());
        }
        verifyBRefitActive(proc, "equivalence_group_" + std::to_string(idx));
    }
}

void testPersistenceAcrossAllTransitions() {
    Pico2VibeAudioProcessor proc;
    require(std::strcmp(Pico2VibeAudioProcessor::getProductionCalibrationId(), "cand_b_refit") == 0,
            "Wrong production calibration ID");
    require(std::strcmp(Pico2VibeAudioProcessor::getProductionDspFreezeId(), "LUMNIVIBE_BETA1_BREFIT_V1") == 0,
            "Wrong production freeze ID");
    verifyBRefitActive(proc, "constructor");

    for (double sr : {44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0}) {
        for (int bs : {1, 16, 32, 64, 127, 256, 512, 1024}) {
            proc.prepareToPlay(sr, bs);
            verifyBRefitActive(proc, "prepareToPlay");
        }
    }

    proc.prepareToPlay(48000.0, 128);
    juce::AudioBuffer<float> buf(2, 128);
    juce::MidiBuffer midi;

    // Crossfades across all 16 voicings
    for (int v = 0; v < Pico2VibeAudioProcessor::voicingChoices().size(); ++v) {
        setParameter(proc, "voicing", static_cast<float>(v));
        for (int b = 0; b < 4; ++b) {
            fillTestSignal(buf, b * 128, 48000.0);
            proc.processBlock(buf, midi);
            verifyBRefitActive(proc, "voicing_" + std::to_string(v));
        }
    }

    // Explicit mid-fade reversal check: voicing 0 -> 1 -> (1 callback) -> 0 before fade completes
    setParameter(proc, "voicing", 0.0f);
    for (int b = 0; b < 16; ++b) {
        fillTestSignal(buf, b * 128, 48000.0);
        proc.processBlock(buf, midi);
    }
    require(proc.getIncomingDspPhaseForTesting() < 0.0f, "Expected voicing 0 crossfade settled");
    verifyBRefitActive(proc, "mid_fade_settled");

    setParameter(proc, "voicing", 1.0f);
    fillTestSignal(buf, 0, 48000.0);
    proc.processBlock(buf, midi);
    require(proc.getIncomingDspPhaseForTesting() >= 0.0f, "Expected active voicing crossfade");
    verifyBRefitActive(proc, "mid_fade_start");

    setParameter(proc, "voicing", 0.0f);
    juce::AudioBuffer<float> reversalBuf(2, 64);
    fillTestSignal(reversalBuf, 128, 48000.0);
    proc.processBlock(reversalBuf, midi);
    require(proc.getIncomingDspPhaseForTesting() >= 0.0f, "Expected reversed crossfade still in progress");
    verifyBRefitActive(proc, "mid_fade_reversal");

    for (int b = 0; b < 2; ++b) {
        fillTestSignal(buf, 192 + b * 128, 48000.0);
        proc.processBlock(buf, midi);
    }
    require(proc.getIncomingDspPhaseForTesting() < 0.0f, "Expected reversed crossfade to complete");
    verifyBRefitActive(proc, "mid_fade_reversal_complete");

    // All 12 factory presets
    for (int p = 0; p < Pico2VibeAudioProcessor::customProgramIndex(); ++p) {
        proc.setCurrentProgram(p);
        fillTestSignal(buf, p * 128, 48000.0);
        proc.processBlock(buf, midi);
        verifyBRefitActive(proc, "factory_preset_" + std::to_string(p));
    }

    // Quality mode switch preserves LFO phase continuity & B_REFIT
    const float preQualityPhase = proc.getActiveDspPhaseForTesting();
    for (int q = 0; q < 3; ++q) {
        setParameter(proc, "quality", static_cast<float>(q));
        fillTestSignal(buf, q * 128, 48000.0);
        proc.processBlock(buf, midi);
        verifyBRefitActive(proc, "quality_" + std::to_string(q));
    }
    const float postQualityPhase = proc.getActiveDspPhaseForTesting();
    require(circularPhaseDiff(preQualityPhase, postQualityPhase) < 0.05,
            "Quality switch caused unexpected LFO phase reset");

    // Bypass & reactivation preserves LFO continuity & B_REFIT
    setParameter(proc, "bypass", 1.0f);
    for (int b = 0; b < 20; ++b) {
        fillTestSignal(buf, b * 128, 48000.0);
        proc.processBlock(buf, midi);
        verifyBRefitActive(proc, "bypassed");
    }
    const float phaseBeforeUnbypass = proc.getActiveDspPhaseForTesting();
    setParameter(proc, "bypass", 0.0f);
    fillTestSignal(buf, 0, 48000.0);
    proc.processBlock(buf, midi);
    verifyBRefitActive(proc, "unbypassed");
    require(circularPhaseDiff(phaseBeforeUnbypass, proc.getActiveDspPhaseForTesting()) < 0.03,
            "Unbypass reset LFO phase");

    // Silence followed by reactivation
    for (int b = 0; b < 40; ++b) {
        buf.clear();
        proc.processBlock(buf, midi);
        verifyBRefitActive(proc, "silence");
    }
    fillTestSignal(buf, 0, 48000.0);
    proc.processBlock(buf, midi);
    verifyBRefitActive(proc, "post_silence");

    // A/B slot switching & state restore (including pre-M5.2 state XML without extra metadata)
    proc.selectComparisonSlot(1);
    setParameter(proc, "voicing", 3.0f);
    fillTestSignal(buf, 0, 48000.0);
    proc.processBlock(buf, midi);
    verifyBRefitActive(proc, "ab_slot_b");
    proc.selectComparisonSlot(0);
    fillTestSignal(buf, 128, 48000.0);
    proc.processBlock(buf, midi);
    verifyBRefitActive(proc, "ab_slot_a");

    constexpr float kLegacyDepth = 0.37f;
    setParameter(proc, "depth", kLegacyDepth);

    juce::MemoryBlock state;
    proc.getStateInformation(state);
    auto xml = juce::AudioProcessor::getXmlFromBinary(state.getData(), static_cast<int>(state.getSize()));
    require(xml != nullptr, "State XML invalid");
    xml->removeAttribute("state_version");
    juce::MemoryBlock legacyState;
    juce::AudioProcessor::copyXmlToBinary(*xml, legacyState);

    Pico2VibeAudioProcessor restored;
    restored.prepareToPlay(48000.0, 128);
    restored.setStateInformation(legacyState.getData(), static_cast<int>(legacyState.getSize()));
    require(std::fabs(getParameterValue(restored, "depth") - kLegacyDepth) <= 1.0e-5f,
            "Legacy state restore did not preserve non-default depth parameter");
    fillTestSignal(buf, 0, 48000.0);
    restored.processBlock(buf, midi);
    verifyBRefitActive(restored, "legacy_state_restore");
}

void testEditorAudioInvarianceAndPluginContract() {
    require(vibe_param_count() == 20u, "Unexpected DSP parameter count");
    require(Pico2VibeAudioProcessor::factoryPresetNames().size() == 12, "Unexpected factory preset count");
    require(Pico2VibeAudioProcessor::voicingChoices().size() == 16, "Unexpected voicing count");

    auto renderWithEditor = [](bool openEditor) {
        Pico2VibeAudioProcessor proc;
        require(proc.getName() == "pico2vibe", "Plugin display name must remain unchanged in M5.2");
        require(proc.getParameters().size() == 24, "Unexpected total APVTS parameter count");
        proc.prepareToPlay(48000.0, 128);
        std::unique_ptr<juce::AudioProcessorEditor> editor;
        if (openEditor) {
            editor.reset(proc.createEditor());
        }
        std::pair<std::vector<float>, std::vector<float>> out {
            std::vector<float>(4096),
            std::vector<float>(4096)
        };
        for (int b = 0; b < 32; ++b) {
            juce::AudioBuffer<float> buf(2, 128);
            fillTestSignal(buf, b * 128, 48000.0);
            juce::MidiBuffer midi;
            proc.processBlock(buf, midi);
            for (int i = 0; i < 128; ++i) {
                const size_t idx = static_cast<size_t>(b * 128 + i);
                out.first[idx] = buf.getSample(0, i);
                out.second[idx] = buf.getSample(1, i);
            }
            if (openEditor && b == 16) {
                editor.reset();
            }
        }
        return out;
    };

    const auto a = renderWithEditor(false);
    const auto b = renderWithEditor(true);
    require(a.first == b.first && a.second == b.second,
            "Opening/closing editor altered DSP audio output");
}

}  // namespace

int main() {
    try {
        juce::ScopedJuceInitialiser_GUI juceInit;
        testJuceWrapperEquivalenceVsExperimentalBRefit();
        testPersistenceAcrossAllTransitions();
        testEditorAudioInvarianceAndPluginContract();
        std::cout << "[PASS] production_calibration_test (JUCE wrapper B_REFIT equivalence, persistence, contract & editor invariance)\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "[FAIL] production_calibration_test: " << e.what() << '\n';
        return 1;
    }
}
