#include "OpticalTelemetry.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "TestHarness.h"

#include "dsp/vibe_core.hpp"
#include "dsp/factory_presets.hpp"
#include "dsp/production_optical_calibration.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace pico2vibe::test;
using pico2vibe::runtime::OpticalTelemetryChannel;
using pico2vibe::runtime::OpticalTelemetrySnapshot;
using lumnivibe::ui::OpticalChamberComponent;

juce::Component* findById(juce::Component& root, const juce::String& id) {
    if (root.getComponentID() == id) {
        return &root;
    }
    for (auto* child : root.getChildren()) {
        if (auto* match = findById(*child, id)) {
            return match;
        }
    }
    return nullptr;
}

void fillSignal(juce::AudioBuffer<float>& buf, int64_t startSample, double sr) {
    for (int i = 0; i < buf.getNumSamples(); ++i) {
        const double t = static_cast<double>(startSample + i) / sr;
        const float l = static_cast<float>(0.20 * std::sin(2.0 * kPiD * 220.0 * t));
        const float r = static_cast<float>(0.18 * std::sin(2.0 * kPiD * 330.0 * t + 0.15));
        buf.setSample(0, i, l);
        if (buf.getNumChannels() > 1) {
            buf.setSample(1, i, r);
        }
    }
}

void requireSnapshotValid(const OpticalTelemetrySnapshot& s, const std::string& ctx) {
    require(std::isfinite(s.lampBrightness) && s.lampBrightness >= 0.0f && s.lampBrightness <= 1.0f,
            ctx + ": lampBrightness out of [0,1]");
    require(std::isfinite(s.rightLampBrightness) && s.rightLampBrightness >= 0.0f && s.rightLampBrightness <= 1.0f,
            ctx + ": rightLampBrightness out of [0,1]");
    require(std::isfinite(s.lampDrive) && s.lampDrive >= 0.0f && s.lampDrive <= 1.0f,
            ctx + ": lampDrive out of [0,1]");
    require(std::isfinite(s.rightLampDrive) && s.rightLampDrive >= 0.0f && s.rightLampDrive <= 1.0f,
            ctx + ": rightLampDrive out of [0,1]");
    require(std::isfinite(s.lfoPhase) && s.lfoPhase >= 0.0f && s.lfoPhase < 1.0f,
            ctx + ": lfoPhase out of [0,1)");
    require(std::isfinite(s.rightLfoPhase) && s.rightLfoPhase >= 0.0f && s.rightLfoPhase < 1.0f,
            ctx + ": rightLfoPhase out of [0,1)");
    require(std::isfinite(s.sampleRateHz) && s.sampleRateHz > 0.0f,
            ctx + ": invalid sampleRateHz");
    for (std::size_t i = 0; i < 4u; ++i) {
        require(std::isfinite(s.ldrResistanceOhms[i]) && s.ldrResistanceOhms[i] > 0.0f,
                ctx + ": invalid ldrResistanceOhms");
        require(std::isfinite(s.ldrConductance[i]) && s.ldrConductance[i] >= 0.0f && s.ldrConductance[i] <= 1.0f,
                ctx + ": ldrConductance out of [0,1]");
    }
}

double meanRegionRgb(const juce::Image& img, const juce::Rectangle<int>& region) {
    const auto area = region.getIntersection(img.getBounds());
    if (area.isEmpty()) {
        return 0.0;
    }
    double sum = 0.0;
    for (int y = area.getY(); y < area.getBottom(); ++y) {
        for (int x = area.getX(); x < area.getRight(); ++x) {
            const auto px = img.getPixelAt(x, y);
            sum += static_cast<double>(px.getRed()) + px.getGreen() + px.getBlue();
        }
    }
    return sum / (static_cast<double>(area.getWidth()) * area.getHeight() * 3.0);
}

// Scenario A: Fidelity against standalone frozen B_REFIT Vibe model.
void testOpticalStateFidelity() {
    static_assert(std::atomic<float>::is_always_lock_free, "atomic<float> must be lock-free");
    static_assert(std::atomic<uint32_t>::is_always_lock_free, "atomic<uint32_t> must be lock-free");

    constexpr double sr = 48000.0;
    constexpr int blockSize = 128;

    auto verifyMatchesStandalone = [&](int presetIndex, float lag, float depthOverride, int blocks) {
        Pico2VibeAudioProcessor proc;
        proc.prepareToPlay(sr, blockSize);
        setParameter(proc, "phase_lock", 0.0f);
        proc.setCurrentProgram(presetIndex);
        setParameter(proc, "lamp_lag", lag);
        if (depthOverride >= 0.0f) {
            setParameter(proc, "depth", depthOverride);
        }

        // First block snaps smoothed params in processor because hasProcessedAudioAfterPrepare is false.
        std::array<float, PERIOD> outL {}, outR {};
        Vibe refVibe(outL.data(), outR.data());
        refVibe.prepare(static_cast<float>(sr));
        refVibe.reseed(1u);
        const auto& fp = pico2vibe::kFactoryPresets[presetIndex];
        refVibe.set_voicing(fp.voicing);
        refVibe.set_quality_mode(VibeQualityMode::Standard);
        VibeUserParams up {};
        for (uint32_t p = 0; p < vibe_param_count(); ++p) {
            const auto id = static_cast<VibeParamId>(p);
            *vibe_param_slot(up, id) = getParameterValue(proc, vibe_param_metadata(id).stable_name);
        }
        sanitize_user_params(&up);
        refVibe.set_user_params(up);
        refVibe.snap_smoothed_params();

        float minB = 1.0f;
        float maxB = 0.0f;
        float maxLagVsLfo = 0.0f;
        double sumRiseDeriv = 0.0;
        double sumFallDeriv = 0.0;
        int riseCount = 0;
        int fallCount = 0;
        float prevB = 0.0f;

        juce::AudioBuffer<float> buf(2, blockSize);
        juce::MidiBuffer midi;
        for (int b = 0; b < blocks; ++b) {
            fillSignal(buf, static_cast<int64_t>(b) * blockSize, sr);
            int subPos = 0;
            while (subPos < blockSize) {
                const int n = std::min<int>(PERIOD, blockSize - subPos);
                std::array<float, PERIOD> il {}, ir {};
                for (int i = 0; i < n; ++i) {
                    il[static_cast<std::size_t>(i)] = buf.getSample(0, subPos + i);
                    ir[static_cast<std::size_t>(i)] = buf.getSample(1, subPos + i);
                }
                refVibe.out(il.data(), ir.data(), n);
                subPos += n;
            }
            proc.processBlock(buf, midi);

            const auto snap = proc.getOpticalTelemetry();
            requireSnapshotValid(snap, "fidelity");
            requireNear(proc.getLampBrightness(), snap.lampBrightness, 0.0f,
                        "getLampBrightness diverged from snapshot");

            const auto& rf = refVibe.optical_frame(0);
            const auto& rfRight = refVibe.optical_frame(1);
            requireNear(snap.lampBrightness, rf.brightness, 1.0e-6f,
                        "published brightness diverged from B_REFIT OpticalFrame(0)");
            requireNear(snap.rightLampBrightness, rfRight.brightness, 1.0e-6f,
                        "published right brightness diverged from OpticalFrame(1)");
            requireNear(snap.lampDrive, rf.drive, 1.0e-6f, "published drive diverged");
            requireNear(snap.lfoPhase, rf.phase, 1.0e-6f, "published phase diverged");
            for (std::size_t i = 0; i < 4u; ++i) {
                requireNear(snap.ldrResistanceOhms[i], rf.resistance[i], 1.0e-2f,
                            "published LDR resistance diverged");
            }

            const float rawLfo = EffectLFO::reference_excitation(snap.lfoPhase);
            maxLagVsLfo = std::max(maxLagVsLfo, std::abs(snap.lampBrightness - rawLfo));

            if (b > blocks / 4) {
                minB = std::min(minB, snap.lampBrightness);
                maxB = std::max(maxB, snap.lampBrightness);
                const float d = snap.lampBrightness - prevB;
                if (d > 1.0e-4f) {
                    sumRiseDeriv += d;
                    ++riseCount;
                } else if (d < -1.0e-4f) {
                    sumFallDeriv += -d;
                    ++fallCount;
                }
            }
            prevB = snap.lampBrightness;
        }
        return std::array<float, 5> {
            minB,
            maxB,
            maxLagVsLfo,
            riseCount > 0 ? static_cast<float>(sumRiseDeriv / riseCount) : 0.0f,
            fallCount > 0 ? static_cast<float>(sumFallDeriv / fallCount) : 0.0f
        };
    };

    // Classic Uni-Vibe (preset 0): real excursion stays strictly inside (0, 1), never forced 0..1.
    const auto classic = verifyMatchesStandalone(0, 1.0f, -1.0f, 800);
    require(classic[0] > 0.05f && classic[1] < 0.95f && (classic[1] - classic[0]) > 0.25f,
            "Classic Uni-Vibe should preserve real physical excursion without forcing 0..1");
    require(classic[2] > 0.15f, "Brightness must reflect thermal filament lag, not raw LFO");

    // Lamp lag 2.5x must introduce noticeably stronger lag/attenuation vs 0.35x at identical rate.
    const auto fastLag = verifyMatchesStandalone(8, 0.35f, 0.85f, 400);
    const auto slowLag = verifyMatchesStandalone(8, 2.50f, 0.85f, 400);
    require((slowLag[1] - slowLag[0]) < (fastLag[1] - fastLag[0]),
            "Higher Lamp Lag did not reduce brightness excursion");

    // Depth = 0 must settle to constant DC bias brightness (no fake independent oscillation).
    Pico2VibeAudioProcessor dcProc;
    dcProc.prepareToPlay(sr, blockSize);
    setParameter(dcProc, "phase_lock", 0.0f);
    setParameter(dcProc, "lfo_rate_hz", 3.0f);
    setParameter(dcProc, "depth", 0.0f);
    juce::AudioBuffer<float> buf(2, blockSize);
    juce::MidiBuffer midi;
    for (int b = 0; b < 300; ++b) {
        fillSignal(buf, b * blockSize, sr);
        dcProc.processBlock(buf, midi);
    }
    const float b0 = dcProc.getLampBrightness();
    float maxDev = 0.0f;
    for (int b = 0; b < 200; ++b) {
        fillSignal(buf, (300 + b) * blockSize, sr);
        dcProc.processBlock(buf, midi);
        maxDev = std::max(maxDev, std::abs(dcProc.getLampBrightness() - b0));
    }
    require(maxDev < 1.0e-5f, "Depth=0 still oscillated visually — indicates independent LFO");
    require(b0 > 0.01f && b0 < 0.99f, "Depth=0 bias brightness out of physical mid-range");

    // Asymmetric rise/fall check on Classic Uni-Vibe (slow heating/cooling).
    require(classic[3] > 0.0f && classic[4] > 0.0f && std::abs(classic[3] - classic[4]) > 1.0e-4f,
            "Expected asymmetric thermal rise/fall dynamics");

    std::cout << "[PASS] testOpticalStateFidelity classic=[" << classic[0] << ", " << classic[1]
              << "] rise=" << classic[3] << " fall=" << classic[4]
              << " lagExcursion(0.35/2.5)=" << (fastLag[1] - fastLag[0])
              << "/" << (slowLag[1] - slowLag[0]) << "\n";
}

// Scenario B: Bounds, sanitization, initialization, reset, zero-length callback.
void testBoundsSanitizationAndReset() {
    OpticalTelemetryChannel ch;
    const float dark[4] { 2790000.0f, 2590000.0f, 3320000.0f, 4160000.0f };
    ch.initializeDark(48000.0f, dark, false, false);
    auto initSnap = ch.read();
    requireNear(initSnap.lampBrightness, 0.0f, 0.0f, "initial brightness must be 0.0");
    for (std::size_t i = 0; i < 4u; ++i) {
        requireNear(initSnap.ldrConductance[i], 0.0f, 1.0e-6f, "initial LDR conductance must be 0.0");
    }

    // Feed non-finite and out-of-range inputs directly into channel.
    const float badRes[4] {
        std::numeric_limits<float>::quiet_NaN(),
        -50.0f,
        std::numeric_limits<float>::infinity(),
        0.0f
    };
    ch.publish(std::numeric_limits<float>::quiet_NaN(),
               std::numeric_limits<float>::infinity(),
               -2.0f,
               3.0f,
               -std::numeric_limits<float>::infinity(),
               2.75f,
               badRes,
               -48000.0f,
               true,
               true,
               true);
    const auto san = ch.read();
    requireSnapshotValid(san, "sanitized_publish");
    requireNear(san.lampBrightness, 0.0f, 0.0f, "NaN brightness not sanitized to 0");
    requireNear(san.rightLampBrightness, 0.0f, 0.0f, "+inf right brightness not sanitized to 0");
    requireNear(san.lampDrive, 0.0f, 0.0f, "negative drive not clamped to 0");
    requireNear(san.rightLampDrive, 1.0f, 0.0f, "overflow drive not clamped to 1");
    requireNear(san.rightLfoPhase, 0.75f, 1.0e-6f, "phase wrapping failed");
    require(san.bypassed && san.tempoSynced && san.phaseLocked, "packed flags corrupted");

    // Verify processor cold start, active run, reset via prepareToPlay(), and zero-length callback.
    Pico2VibeAudioProcessor proc;
    requireNear(proc.getLampBrightness(), 0.0f, 0.0f, "processor must start with cold lamp (0.0)");
    proc.prepareToPlay(48000.0, 128);
    requireNear(proc.getLampBrightness(), 0.0f, 0.0f, "prepareToPlay must reset lamp to 0.0");

    juce::AudioBuffer<float> buf(2, 128);
    juce::MidiBuffer midi;
    for (int b = 0; b < 50; ++b) {
        fillSignal(buf, b * 128, 48000.0);
        proc.processBlock(buf, midi);
    }
    require(proc.getLampBrightness() > 0.05f, "lamp did not warm up during processing");

    juce::AudioBuffer<float> zeroBuf(2, 0);
    proc.processBlock(zeroBuf, midi);
    requireSnapshotValid(proc.getOpticalTelemetry(), "zero_length_callback");

    proc.prepareToPlay(96000.0, 256);
    const auto afterReset = proc.getOpticalTelemetry();
    requireNear(afterReset.lampBrightness, 0.0f, 0.0f, "second prepareToPlay did not reset lamp");
    requireNear(afterReset.sampleRateHz, 96000.0f, 1.0e-3f, "sampleRateHz not updated on reset");
    std::cout << "[PASS] testBoundsSanitizationAndReset\n";
}

// Scenario C: Modulation frequencies across 0.02..12 Hz + thermal low-pass attenuation.
void testModulationFrequencies() {
    constexpr double sr = 48000.0;
    constexpr int blockSize = 128;
    const std::array<float, 6> rates { 0.02f, 0.5f, 1.0f, 3.0f, 6.0f, 12.0f };
    std::array<float, 6> excursions {};

    for (std::size_t idx = 0; idx < rates.size(); ++idx) {
        const float rateHz = rates[idx];
        Pico2VibeAudioProcessor proc;
        proc.prepareToPlay(sr, blockSize);
        setParameter(proc, "phase_lock", 0.0f);
        setParameter(proc, "tempo_sync", 0.0f);
        setParameter(proc, "depth", 0.90f);
        setParameter(proc, "sweep_min", 0.45f);
        setParameter(proc, "sweep_max", 1.00f);
        setParameter(proc, "lamp_lag", 1.0f);
        setParameter(proc, "lfo_rate_hz", rateHz);

        const int totalSamples = (rateHz < 0.1f)
            ? static_cast<int>(sr * 25.0)  // half cycle at 0.02 Hz
            : static_cast<int>(sr * 3.0);
        const int settleSamples = (rateHz < 0.1f) ? static_cast<int>(sr * 0.5) : static_cast<int>(sr * 0.8);
        const int blocks = totalSamples / blockSize;

        float minB = 1.0f;
        float maxB = 0.0f;
        juce::AudioBuffer<float> buf(2, blockSize);
        juce::MidiBuffer midi;
        for (int b = 0; b < blocks; ++b) {
            fillSignal(buf, static_cast<int64_t>(b) * blockSize, sr);
            proc.processBlock(buf, midi);
            const auto snap = proc.getOpticalTelemetry();
            requireSnapshotValid(snap, "rate_" + std::to_string(rateHz));
            if (b * blockSize >= settleSamples) {
                minB = std::min(minB, snap.lampBrightness);
                maxB = std::max(maxB, snap.lampBrightness);
            }
        }
        excursions[idx] = maxB - minB;
        require(excursions[idx] > 0.02f, "Insufficient brightness excursion at rate " + std::to_string(rateHz));
        std::cout << "  rate=" << rateHz << " Hz: brightness=[" << minB << ", " << maxB
                  << "] exc=" << excursions[idx] << "\n";
    }

    // Physical incandescent filament acts as a thermal low-pass: 12 Hz excursion < 0.5 Hz excursion.
    require(excursions[5] < excursions[1],
            "12 Hz filament excursion should be attenuated relative to 0.5 Hz");

    // Verify 0.02 Hz slowly drives chamber repaints via accumulation.
    Pico2VibeAudioProcessor slowProc;
    slowProc.prepareToPlay(sr, 256);
    setParameter(slowProc, "phase_lock", 0.0f);
    setParameter(slowProc, "depth", 0.90f);
    setParameter(slowProc, "lfo_rate_hz", 0.02f);
    Pico2VibeAudioProcessorEditor editor(slowProc);
    auto* chamber = dynamic_cast<OpticalChamberComponent*>(findById(editor, "optical_chamber"));
    require(chamber != nullptr, "optical_chamber missing");
    editor.syncUiFromProcessorNow();
    const uint64_t repaintsBefore = chamber->getRepaintRequestCountForTesting();
    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer midi;
    for (int b = 0; b < 600; ++b) {  // ~3.2 s at 48 kHz
        fillSignal(buf, static_cast<int64_t>(b) * 256, sr);
        slowProc.processBlock(buf, midi);
        if ((b % 3) == 0) {
            editor.syncUiFromProcessorNow();
        }
    }
    require(chamber->getRepaintRequestCountForTesting() > repaintsBefore + 10u,
            "0.02 Hz slow sweep failed to accumulate chamber repaints");
    std::cout << "[PASS] testModulationFrequencies\n";
}

// Scenario D: Sample rates (44.1 / 48 / 96 kHz) and block sizes (16..2048).
void testAudioConfigurations() {
    for (double sr : { 44100.0, 48000.0, 96000.0 }) {
        constexpr int totalSamples = 4096;
        std::vector<float> refAudioL, refAudioR;
        float refFinalBrightness = 0.0f;
        bool hasRef = false;

        for (int bs : { 16, 64, 128, 512, 2048 }) {
            Pico2VibeAudioProcessor proc;
            proc.prepareToPlay(sr, bs);
            setParameter(proc, "phase_lock", 0.0f);
            setParameter(proc, "drift_amount", 0.0f);
            setParameter(proc, "lfo_rate_hz", 1.5f);

            std::vector<float> audioL, audioR;
            audioL.reserve(totalSamples);
            audioR.reserve(totalSamples);
            juce::MidiBuffer midi;
            for (int pos = 0; pos < totalSamples; pos += bs) {
                const int n = std::min(bs, totalSamples - pos);
                juce::AudioBuffer<float> buf(2, n);
                fillSignal(buf, pos, sr);
                proc.processBlock(buf, midi);
                requireSnapshotValid(proc.getOpticalTelemetry(), "config");
                for (int i = 0; i < n; ++i) {
                    audioL.push_back(buf.getSample(0, i));
                    audioR.push_back(buf.getSample(1, i));
                }
            }
            const float finalB = proc.getLampBrightness();
            if (!hasRef) {
                refAudioL = audioL;
                refAudioR = audioR;
                refFinalBrightness = finalB;
                hasRef = true;
            } else {
                // Optical model runs per-sample; small block-boundary smoothing differences are bounded.
                require(std::abs(finalB - refFinalBrightness) < 0.02f,
                        "brightness diverged unreasonably across block sizes at sr=" + std::to_string(sr));
            }
        }
    }
    std::cout << "[PASS] testAudioConfigurations\n";
}

// Scenario E: Tempo Sync, Host BPM, Fallback BPM, Phase Lock, abrupt transport jumps, manual<->sync.
void testHostSynchronization() {
    constexpr double sr = 48000.0;
    constexpr int bs = 256;
    SimPlayHead ph;
    Pico2VibeAudioProcessor proc;
    proc.setPlayHead(&ph);
    proc.prepareToPlay(sr, bs);

    setParameter(proc, "tempo_sync", 1.0f);
    setParameter(proc, "phase_lock", 1.0f);
    setParameter(proc, "tempo_division_beats", 1.0f);
    setParameter(proc, "tempo_bpm", 90.0f);
    setParameter(proc, "drift_amount", 0.0f);

    juce::AudioBuffer<float> buf(2, bs);
    juce::MidiBuffer midi;

    // Playing with host BPM = 120.
    double ppq = 0.0;
    for (int b = 0; b < 40; ++b) {
        ph.set(120.0, ppq, true);
        fillSignal(buf, b * bs, sr);
        proc.processBlock(buf, midi);
        ppq += static_cast<double>(bs) * (120.0 / (60.0 * sr));
    }
    auto sHost = proc.getOpticalTelemetry();
    requireSnapshotValid(sHost, "host_sync_playing");
    require(sHost.tempoSynced && sHost.phaseLocked, "expected tempoSynced & phaseLocked flags true");

    // Loop jump backwards to PPQ 0.50 (peak excitation).
    ph.set(120.0, 0.50, true, true);
    fillSignal(buf, 0, sr);
    proc.processBlock(buf, midi);
    auto sLoop = proc.getOpticalTelemetry();
    require(sLoop.phaseLocked, "phase lock lost on loop jump");
    requireNear(sLoop.lfoPhase, 0.50f, 0.02f, "phase did not snap on loop jump");

    // Abrupt BPM change to 180 BPM.
    ph.set(180.0, 0.52, true);
    fillSignal(buf, bs, sr);
    proc.processBlock(buf, midi);
    requireSnapshotValid(proc.getOpticalTelemetry(), "bpm_jump_180");

    // Host without BPM -> fallback BPM mode, phase lock disabled.
    ph.setWithoutBpm(2.0, true);
    fillSignal(buf, bs * 2, sr);
    proc.processBlock(buf, midi);
    auto sFallback = proc.getOpticalTelemetry();
    require(sFallback.tempoSynced && !sFallback.phaseLocked, "fallback should keep tempoSynced and clear phaseLocked");

    // Stopped transport -> unlocked.
    ph.set(120.0, 4.0, false);
    fillSignal(buf, bs * 3, sr);
    proc.processBlock(buf, midi);
    require(!proc.getOpticalTelemetry().phaseLocked, "stopped transport should clear phaseLocked");

    // Manual mode toggle.
    setParameter(proc, "tempo_sync", 0.0f);
    ph.set(120.0, 4.2, true);
    fillSignal(buf, bs * 4, sr);
    proc.processBlock(buf, midi);
    auto sManual = proc.getOpticalTelemetry();
    require(!sManual.tempoSynced && !sManual.phaseLocked, "manual mode should clear sync flags");

    proc.setPlayHead(nullptr);
    std::cout << "[PASS] testHostSynchronization\n";
}

// Scenario F: Editor lifecycle, bypass, silence vs suspended processing, multi-instance independence.
void testEditorLifecycleBypassAndSuspension() {
    constexpr double sr = 48000.0;
    constexpr int bs = 256;
    Pico2VibeAudioProcessor proc;
    proc.prepareToPlay(sr, bs);
    setParameter(proc, "phase_lock", 0.0f);
    setParameter(proc, "lfo_rate_hz", 2.0f);
    setParameter(proc, "depth", 0.90f);

    juce::AudioBuffer<float> buf(2, bs);
    juce::MidiBuffer midi;

    // 1. Process without editor.
    for (int b = 0; b < 60; ++b) {
        fillSignal(buf, b * bs, sr);
        proc.processBlock(buf, midi);
    }
    const float expectedLive = proc.getLampBrightness();
    require(expectedLive > 0.05f, "lamp did not advance without editor");

    // 2. Open editor -> must immediately reflect latest telemetry.
    auto editor = std::make_unique<Pico2VibeAudioProcessorEditor>(proc);
    auto* chamber = dynamic_cast<OpticalChamberComponent*>(findById(*editor, "optical_chamber"));
    require(chamber != nullptr, "optical_chamber missing");
    requireNear(chamber->getLampBrightness(), expectedLive, 1.0e-6f,
                "reopened editor did not immediately reflect live lamp brightness");

    // 3. Repeated open/close + resize during processing.
    for (int iter = 0; iter < 4; ++iter) {
        editor.reset();
        for (int b = 0; b < 10; ++b) {
            fillSignal(buf, (60 + iter * 10 + b) * bs, sr);
            proc.processBlock(buf, midi);
        }
        editor = std::make_unique<Pico2VibeAudioProcessorEditor>(proc);
        editor->setSize(1000 + iter * 100, 480 + iter * 48);
        chamber = dynamic_cast<OpticalChamberComponent*>(findById(*editor, "optical_chamber"));
        requireNear(chamber->getLampBrightness(), proc.getLampBrightness(), 1.0e-6f,
                    "editor reopen lost telemetry synchronization");
    }

    // 4. Bypass: visual output forced to 0, underlying DSP telemetry continues evolving, unbypass restores live.
    setParameter(proc, "bypass", 1.0f);
    editor->syncUiFromProcessorNow();
    requireNear(chamber->getEffectiveLampBrightness(), 0.0f, 0.0f, "bypassed effective brightness must be 0");
    float bMin = 1.0f, bMax = 0.0f;
    for (int b = 0; b < 120; ++b) {
        buf.clear();
        proc.processBlock(buf, midi);
        const float live = proc.getLampBrightness();
        bMin = std::min(bMin, live);
        bMax = std::max(bMax, live);
        editor->syncUiFromProcessorNow();
        requireNear(chamber->getEffectiveLampBrightness(), 0.0f, 0.0f,
                    "effective brightness became non-zero while bypassed");
    }
    require(bMax - bMin > 0.10f, "underlying optical lamp stopped evolving during bypass");
    setParameter(proc, "bypass", 0.0f);
    editor->syncUiFromProcessorNow();
    requireNear(chamber->getEffectiveLampBrightness(), proc.getLampBrightness(), 1.0e-6f,
                "unbypass did not restore live brightness");

    // 5. Silent audio input (host IS calling processBlock): lamp continues cycling.
    float silMin = 1.0f, silMax = 0.0f;
    for (int b = 0; b < 120; ++b) {
        buf.clear();
        proc.processBlock(buf, midi);
        editor->syncUiFromProcessorNow();
        silMin = std::min(silMin, chamber->getEffectiveLampBrightness());
        silMax = std::max(silMax, chamber->getEffectiveLampBrightness());
    }
    require(silMax - silMin > 0.10f, "lamp froze on silent audio input despite active processBlock");

    // 6. Suspended processing (host STOPS calling processBlock): no fictitious cycles.
    const auto frozenBefore = proc.getOpticalTelemetry();
    const float uiBefore = chamber->getEffectiveLampBrightness();
    for (int tick = 0; tick < 30; ++tick) {
        editor->syncUiFromProcessorNow();
        const auto cur = proc.getOpticalTelemetry();
        require(cur.publicationCount == frozenBefore.publicationCount,
                "publicationCount advanced while processing was suspended");
        requireNear(chamber->getEffectiveLampBrightness(), uiBefore, 0.0f,
                    "UI invented optical motion while processing was suspended");
    }

    // 7. Two independent plugin instances at different rates.
    Pico2VibeAudioProcessor procB;
    procB.prepareToPlay(sr, bs);
    setParameter(procB, "phase_lock", 0.0f);
    setParameter(procB, "lfo_rate_hz", 6.0f);
    setParameter(procB, "depth", 0.10f);
    Pico2VibeAudioProcessorEditor editorB(procB);
    auto* chamberB = dynamic_cast<OpticalChamberComponent*>(findById(editorB, "optical_chamber"));
    for (int b = 0; b < 50; ++b) {
        fillSignal(buf, b * bs, sr);
        proc.processBlock(buf, midi);
        procB.processBlock(buf, midi);
    }
    editor->syncUiFromProcessorNow();
    editorB.syncUiFromProcessorNow();
    require(std::abs(chamber->getEffectiveLampBrightness() - chamberB->getEffectiveLampBrightness()) > 0.01f,
            "two independent plugin instances leaked optical state");

    std::cout << "[PASS] testEditorLifecycleBypassAndSuspension\n";
}

// Scenario G: Repaint accumulation bug fix & sub-threshold ramp validation.
void testRepaintOptimizationAndSubThresholdRamp() {
    Pico2VibeAudioProcessor proc;
    proc.prepareToPlay(48000.0, 128);
    Pico2VibeAudioProcessorEditor editor(proc);
    auto* chamber = dynamic_cast<OpticalChamberComponent*>(findById(editor, "optical_chamber"));
    require(chamber != nullptr, "optical_chamber missing");

    const auto cb = chamber->getLocalBounds();
    const juce::Rectangle<int> bulbRegion(
        static_cast<int>(cb.getWidth() * 0.39f),
        static_cast<int>(cb.getHeight() * 0.21f),
        static_cast<int>(cb.getWidth() * 0.22f),
        static_cast<int>(cb.getHeight() * 0.56f));

    // OFF -> ON and ON -> OFF endpoints.
    chamber->setLampBrightness(0.0f);
    auto snap0 = chamber->createComponentSnapshot(cb);
    const double bulbOff = meanRegionRgb(snap0, bulbRegion);
    const uint64_t r0 = chamber->getRepaintRequestCountForTesting();

    chamber->setLampBrightness(1.0f);
    require(chamber->getRepaintRequestCountForTesting() == r0 + 1u, "OFF->ON did not request repaint");
    auto snap1 = chamber->createComponentSnapshot(cb);
    const double bulbOn = meanRegionRgb(snap1, bulbRegion);
    require(bulbOn > bulbOff + 20.0, "OFF->ON bulb snapshot lacked expected contrast");

    chamber->setLampBrightness(0.0f);
    require(chamber->getRepaintRequestCountForTesting() == r0 + 2u, "ON->OFF did not request repaint");

    // Set base level 0.10 and snapshot to synchronize painted baseline.
    chamber->setLampBrightness(0.10f);
    const auto snapStart = chamber->createComponentSnapshot(cb);
    const double bulbStart = meanRegionRgb(snapStart, bulbRegion);
    const uint64_t rStart = chamber->getRepaintRequestCountForTesting();

    // Single sub-threshold increment (< 1/512 = 0.001953125): must NOT repaint.
    chamber->setLampBrightness(0.1005f);
    require(chamber->getRepaintRequestCountForTesting() == rStart,
            "single sub-threshold delta unexpectedly triggered repaint");

    // Ascending ramp: 800 steps of +0.0005f (0.10 -> 0.50).
    // OLD buggy code would emit 0 repaints across the entire ramp!
    for (int step = 1; step <= 800; ++step) {
        const float target = 0.10f + 0.0005f * static_cast<float>(step);
        chamber->setLampBrightness(target);
    }
    const uint64_t rampUpRepaints = chamber->getRepaintRequestCountForTesting() - rStart;
    require(rampUpRepaints >= 150u && rampUpRepaints <= 220u,
            "unexpected repaint count for ascending sub-threshold ramp: " + std::to_string(rampUpRepaints));
    requireNear(chamber->getLastRequestedRepaintAlphaForTesting(), 0.50f, 0.0025f,
                "lastRequestedRepaintAlpha failed to track accumulated ramp");

    const auto snapMid = chamber->createComponentSnapshot(cb);
    const double bulbMid = meanRegionRgb(snapMid, bulbRegion);
    require(bulbMid > bulbStart + 9.0,
            "actual rendered bulb brightness failed to follow accumulated sub-threshold ramp");
    requireNear(chamber->getLastPaintedAlphaForTesting(), 0.50f, 1.0e-5f,
                "lastPaintedAlpha did not update inside paint()");

    // Descending ramp: 800 steps of -0.0005f (0.50 -> 0.10).
    const uint64_t rMid = chamber->getRepaintRequestCountForTesting();
    for (int step = 1; step <= 800; ++step) {
        const float target = 0.50f - 0.0005f * static_cast<float>(step);
        chamber->setLampBrightness(target);
    }
    const uint64_t rampDownRepaints = chamber->getRepaintRequestCountForTesting() - rMid;
    require(rampDownRepaints >= 150u && rampDownRepaints <= 220u,
            "unexpected repaint count for descending sub-threshold ramp: " + std::to_string(rampDownRepaints));

    // Endpoint snapping from tiny value just above 0.0f.
    chamber->setLampBrightness(0.0004f);
    chamber->createComponentSnapshot(cb);
    const uint64_t rPreZero = chamber->getRepaintRequestCountForTesting();
    chamber->setLampBrightness(0.0f);
    require(chamber->getRepaintRequestCountForTesting() == rPreZero + 1u,
            "snapping to exact 0.0 endpoint did not trigger repaint");

    // Bypass enter/exit and zero repaints while bypassed despite changing underlying lamp.
    chamber->setLampBrightness(0.60f);
    chamber->createComponentSnapshot(cb);
    const uint64_t rPreBypass = chamber->getRepaintRequestCountForTesting();
    chamber->setBypassed(true);
    require(chamber->getRepaintRequestCountForTesting() == rPreBypass + 1u, "bypass enter did not repaint");
    for (int i = 0; i < 50; ++i) {
        chamber->setLampBrightness(0.05f + 0.015f * static_cast<float>(i));
    }
    require(chamber->getRepaintRequestCountForTesting() == rPreBypass + 1u,
            "underlying brightness changes while bypassed triggered unnecessary repaints");
    chamber->setBypassed(false);
    require(chamber->getRepaintRequestCountForTesting() == rPreBypass + 2u, "bypass exit did not repaint");

    std::cout << "[PASS] testRepaintOptimizationAndSubThresholdRamp up=" << rampUpRepaints
              << " down=" << rampDownRepaints
              << " bulb(" << bulbStart << " -> " << bulbMid << ")\n";
}

// Scenario H: Bit-exact audio invariance across all 4 required conditions.
void testBitExactAudioInvariance() {
    constexpr double sr = 48000.0;
    constexpr int bs = 128;
    constexpr int blocks = 128;

    auto render = [&](int mode) {
        Pico2VibeAudioProcessor proc;
        proc.prepareToPlay(sr, bs);
        setParameter(proc, "phase_lock", 0.0f);
        setParameter(proc, "lfo_rate_hz", 2.75f);
        setParameter(proc, "depth", 0.88f);
        setParameter(proc, "feedback", 0.36f);
        setParameter(proc, "mix", 0.55f);

        std::unique_ptr<Pico2VibeAudioProcessorEditor> editor;
        if (mode == 1) {
            editor = std::make_unique<Pico2VibeAudioProcessorEditor>(proc);
        }

        std::atomic<bool> stopReader { false };
        std::atomic<uint64_t> reads { 0u };
        std::atomic<bool> readerSawInvalid { false };
        std::thread readerThread;
        if (mode == 3) {
            readerThread = std::thread([&]() {
                while (!stopReader.load(std::memory_order_relaxed)) {
                    const auto snap = proc.getOpticalTelemetry();
                    const float b = proc.getLampBrightness();
                    if (!std::isfinite(snap.lampBrightness) || snap.lampBrightness < 0.0f || snap.lampBrightness > 1.0f
                        || !std::isfinite(b) || b < 0.0f || b > 1.0f) {
                        readerSawInvalid.store(true, std::memory_order_relaxed);
                    }
                    reads.fetch_add(1u, std::memory_order_relaxed);
                }
            });
        }

        std::vector<float> out;
        out.reserve(static_cast<std::size_t>(blocks * bs * 2));
        juce::MidiBuffer midi;
        for (int b = 0; b < blocks; ++b) {
            if (mode == 2 && (b % 16 == 0)) {
                if (editor == nullptr) {
                    editor = std::make_unique<Pico2VibeAudioProcessorEditor>(proc);
                } else {
                    editor.reset();
                }
            }
            juce::AudioBuffer<float> buf(2, bs);
            fillSignal(buf, b * bs, sr);
            proc.processBlock(buf, midi);
            if (mode == 1 && editor != nullptr) {
                editor->syncUiFromProcessorNow();
                if ((b % 8) == 0) {
                    auto* ch = findById(*editor, "optical_chamber");
                    if (ch != nullptr) {
                        (void)ch->createComponentSnapshot(ch->getLocalBounds());
                    }
                }
            }
            for (int c = 0; c < 2; ++c) {
                const float* p = buf.getReadPointer(c);
                out.insert(out.end(), p, p + bs);
            }
        }

        if (mode == 3) {
            stopReader.store(true, std::memory_order_relaxed);
            readerThread.join();
            require(!readerSawInvalid.load(std::memory_order_relaxed),
                    "concurrent telemetry reader observed invalid/torn value");
            require(reads.load(std::memory_order_relaxed) > 100u,
                    "concurrent telemetry reader performed too few reads");
            std::cout << "  intensive_reader_reads=" << reads.load() << "\n";
        }
        return out;
    };

    const auto refNoEditor = render(0);
    const auto withEditor = render(1);
    const auto openClose = render(2);
    const auto intensiveRead = render(3);

    const std::size_t bytes = refNoEditor.size() * sizeof(float);
    require(std::memcmp(refNoEditor.data(), withEditor.data(), bytes) == 0,
            "audio differed with editor + active telemetry");
    require(std::memcmp(refNoEditor.data(), openClose.data(), bytes) == 0,
            "audio differed with repeated editor open/close");
    require(std::memcmp(refNoEditor.data(), intensiveRead.data(), bytes) == 0,
            "audio differed under intensive concurrent telemetry reads");

    std::cout << "[PASS] testBitExactAudioInvariance (" << (blocks * bs) << " stereo frames, 4/4 bit-exact)\n";
}

}  // namespace

int main() {
    try {
        juce::ScopedJuceInitialiser_GUI juceInit;
        testOpticalStateFidelity();
        testBoundsSanitizationAndReset();
        testModulationFrequencies();
        testAudioConfigurations();
        testHostSynchronization();
        testEditorLifecycleBypassAndSuspension();
        testRepaintOptimizationAndSubThresholdRamp();
        testBitExactAudioInvariance();
        std::cout << "[PASS] optical_telemetry_test\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "[FAIL] optical_telemetry_test: " << e.what() << "\n";
        return 1;
    }
}
