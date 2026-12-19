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

OpticalTelemetrySnapshot requireCoherentSnapshot(const Pico2VibeAudioProcessor& proc, const std::string& ctx) {
    OpticalTelemetrySnapshot snap {};
    require(proc.tryGetOpticalTelemetry(snap), ctx + ": tryGetOpticalTelemetry returned false unexpectedly");
    requireSnapshotValid(snap, ctx);
    return snap;
}

OpticalTelemetrySnapshot makeSentinelSnapshot() {
    OpticalTelemetrySnapshot s {};
    s.lampBrightness = 0.314159f;
    s.rightLampBrightness = 0.271828f;
    s.lampDrive = 0.618034f;
    s.rightLampDrive = 0.141421f;
    s.lfoPhase = 0.732051f;
    s.rightLfoPhase = 0.414214f;
    s.ldrResistanceOhms = { 111111.0f, 222222.0f, 333333.0f, 444444.0f };
    s.ldrConductance = { 0.123f, 0.234f, 0.345f, 0.456f };
    s.sampleRateHz = 77777.0f;
    s.bypassed = true;
    s.tempoSynced = false;
    s.phaseLocked = true;
    s.publicationCount = 0x5A5A5A5Au;
    return s;
}

bool floatBitsEqual(float a, float b) noexcept {
    uint32_t ua = 0u;
    uint32_t ub = 0u;
    std::memcpy(&ua, &a, sizeof(ua));
    std::memcpy(&ub, &b, sizeof(ub));
    return ua == ub;
}

bool floatArrayBitsEqual(const std::array<float, 4>& a, const std::array<float, 4>& b) noexcept {
    for (std::size_t i = 0; i < 4u; ++i) {
        if (!floatBitsEqual(a[i], b[i])) {
            return false;
        }
    }
    return true;
}

bool snapshotsExactlyEqual(const OpticalTelemetrySnapshot& a, const OpticalTelemetrySnapshot& b) {
    return floatBitsEqual(a.lampBrightness, b.lampBrightness)
        && floatBitsEqual(a.rightLampBrightness, b.rightLampBrightness)
        && floatBitsEqual(a.lampDrive, b.lampDrive)
        && floatBitsEqual(a.rightLampDrive, b.rightLampDrive)
        && floatBitsEqual(a.lfoPhase, b.lfoPhase)
        && floatBitsEqual(a.rightLfoPhase, b.rightLfoPhase)
        && floatArrayBitsEqual(a.ldrResistanceOhms, b.ldrResistanceOhms)
        && floatArrayBitsEqual(a.ldrConductance, b.ldrConductance)
        && floatBitsEqual(a.sampleRateHz, b.sampleRateHz)
        && a.bypassed == b.bypassed
        && a.tempoSynced == b.tempoSynced
        && a.phaseLocked == b.phaseLocked
        && a.publicationCount == b.publicationCount;
}

void requireSnapshotExact(const OpticalTelemetrySnapshot& actual,
                          const OpticalTelemetrySnapshot& expected,
                          const std::string& ctx) {
    require(snapshotsExactlyEqual(actual, expected), ctx + ": snapshot field(s) were modified");
}

OpticalTelemetrySnapshot makeSyntheticSnapshot(uint32_t k,
                                               std::array<float, 4>& outMaxOhms,
                                               float (&outRes)[4]) {
    const uint32_t epoch = k >> 6u;  // Changes cellMaxOhms every 64 publications.
    const float maxBase = 1200000.0f + static_cast<float>((epoch % 5u) * 350000u);
    for (std::size_t i = 0; i < 4u; ++i) {
        outMaxOhms[i] = maxBase + static_cast<float>(i) * 180000.0f;
    }

    const float u1 = static_cast<float>(k % 1009u) / 1009.0f;
    const float u2 = static_cast<float>((k * 7u + 13u) % 1013u) / 1013.0f;
    const float u3 = static_cast<float>((k * 11u + 29u) % 1019u) / 1019.0f;
    const float u4 = static_cast<float>((k * 17u + 41u) % 1021u) / 1021.0f;
    const float p1 = static_cast<float>(k % 997u) / 997.0f;
    const float p2 = static_cast<float>((k + 498u) % 997u) / 997.0f;

    OpticalTelemetrySnapshot expected {};
    expected.lampBrightness = u1;
    expected.rightLampBrightness = u2;
    expected.lampDrive = u3;
    expected.rightLampDrive = u4;
    expected.lfoPhase = p1;
    expected.rightLfoPhase = p2;
    expected.sampleRateHz = 44100.0f + static_cast<float>(k);
    for (std::size_t i = 0; i < 4u; ++i) {
        const float frac = 0.08f + 0.85f * static_cast<float>((k + i * 37u) % 101u) / 100.0f;
        outRes[i] = outMaxOhms[i] * frac;
        expected.ldrResistanceOhms[i] = outRes[i];
        expected.ldrConductance[i] = OpticalTelemetryChannel::resistanceToNormalizedConductance(
            outRes[i], outMaxOhms[i], i);
    }
    expected.bypassed = (k & 1u) != 0u;
    expected.tempoSynced = (k & 2u) != 0u;
    expected.phaseLocked = (k & 4u) != 0u;
    expected.publicationCount = k;
    return expected;
}

void requireMatchesSynthetic(const OpticalTelemetrySnapshot& snap,
                             uint32_t k,
                             const std::string& ctx) {
    std::array<float, 4> maxOhms {};
    float res[4] {};
    const auto exp = makeSyntheticSnapshot(k, maxOhms, res);
    requireNear(snap.lampBrightness, exp.lampBrightness, 1.0e-6f, ctx + ": lampBrightness");
    requireNear(snap.rightLampBrightness, exp.rightLampBrightness, 1.0e-6f, ctx + ": rightLampBrightness");
    requireNear(snap.lampDrive, exp.lampDrive, 1.0e-6f, ctx + ": lampDrive");
    requireNear(snap.rightLampDrive, exp.rightLampDrive, 1.0e-6f, ctx + ": rightLampDrive");
    requireNear(snap.lfoPhase, exp.lfoPhase, 1.0e-6f, ctx + ": lfoPhase");
    requireNear(snap.rightLfoPhase, exp.rightLfoPhase, 1.0e-6f, ctx + ": rightLfoPhase");
    requireNear(snap.sampleRateHz, exp.sampleRateHz, 1.0e-3f, ctx + ": sampleRateHz");
    for (std::size_t i = 0; i < 4u; ++i) {
        requireNear(snap.ldrResistanceOhms[i], exp.ldrResistanceOhms[i], 1.0e-1f, ctx + ": ldrResistanceOhms");
        requireNear(snap.ldrConductance[i], exp.ldrConductance[i], 1.0e-5f, ctx + ": ldrConductance");
    }
    require(snap.bypassed == exp.bypassed, ctx + ": bypassed mismatch");
    require(snap.tempoSynced == exp.tempoSynced, ctx + ": tempoSynced mismatch");
    require(snap.phaseLocked == exp.phaseLocked, ctx + ": phaseLocked mismatch");
    require(snap.publicationCount == exp.publicationCount, ctx + ": publicationCount mismatch");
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

            const auto snap = requireCoherentSnapshot(proc, "fidelity");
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
    OpticalTelemetrySnapshot initSnap {};
    require(ch.tryRead(initSnap), "initial tryRead must succeed");
    requireNear(initSnap.lampBrightness, 0.0f, 0.0f, "initial brightness must be 0.0");
    require(initSnap.publicationCount == 0u, "initial publicationCount must be 0");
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
    OpticalTelemetrySnapshot san {};
    require(ch.tryRead(san), "sanitized publish tryRead must succeed");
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
    (void)requireCoherentSnapshot(proc, "zero_length_callback");

    proc.prepareToPlay(96000.0, 256);
    const auto afterReset = requireCoherentSnapshot(proc, "after_prepare_reset");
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
            const auto snap = requireCoherentSnapshot(proc, "rate_" + std::to_string(rateHz));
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
                (void)requireCoherentSnapshot(proc, "config");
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
    auto sHost = requireCoherentSnapshot(proc, "host_sync_playing");
    require(sHost.tempoSynced && sHost.phaseLocked, "expected tempoSynced & phaseLocked flags true");

    // Loop jump backwards to PPQ 0.50 (peak excitation).
    ph.set(120.0, 0.50, true, true);
    fillSignal(buf, 0, sr);
    proc.processBlock(buf, midi);
    auto sLoop = requireCoherentSnapshot(proc, "host_sync_loop");
    require(sLoop.phaseLocked, "phase lock lost on loop jump");
    requireNear(sLoop.lfoPhase, 0.50f, 0.02f, "phase did not snap on loop jump");

    // Abrupt BPM change to 180 BPM.
    ph.set(180.0, 0.52, true);
    fillSignal(buf, bs, sr);
    proc.processBlock(buf, midi);
    (void)requireCoherentSnapshot(proc, "bpm_jump_180");

    // Host without BPM -> fallback BPM mode, phase lock disabled.
    ph.setWithoutBpm(2.0, true);
    fillSignal(buf, bs * 2, sr);
    proc.processBlock(buf, midi);
    auto sFallback = requireCoherentSnapshot(proc, "host_sync_fallback");
    require(sFallback.tempoSynced && !sFallback.phaseLocked, "fallback should keep tempoSynced and clear phaseLocked");

    // Stopped transport -> unlocked.
    ph.set(120.0, 4.0, false);
    fillSignal(buf, bs * 3, sr);
    proc.processBlock(buf, midi);
    require(!requireCoherentSnapshot(proc, "host_sync_stopped").phaseLocked,
            "stopped transport should clear phaseLocked");

    // Manual mode toggle.
    setParameter(proc, "tempo_sync", 0.0f);
    ph.set(120.0, 4.2, true);
    fillSignal(buf, bs * 4, sr);
    proc.processBlock(buf, midi);
    auto sManual = requireCoherentSnapshot(proc, "host_sync_manual");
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
    const auto frozenBefore = requireCoherentSnapshot(proc, "suspended_before");
    const float uiBefore = chamber->getEffectiveLampBrightness();
    for (int tick = 0; tick < 30; ++tick) {
        editor->syncUiFromProcessorNow();
        const auto cur = requireCoherentSnapshot(proc, "suspended_tick");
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
        std::atomic<uint64_t> coherentReads { 0u };
        std::atomic<uint64_t> contentionFailures { 0u };
        std::atomic<bool> readerSawInvalid { false };
        std::thread readerThread;
        if (mode == 3) {
            readerThread = std::thread([&]() {
                const auto sentinel = makeSentinelSnapshot();
                OpticalTelemetrySnapshot lastValid {};
                bool hasLastValid = false;
                while (!stopReader.load(std::memory_order_relaxed)) {
                    auto candidate = sentinel;
                    const bool ok = proc.tryGetOpticalTelemetry(candidate);
                    const float b = proc.getLampBrightness();
                    if (!std::isfinite(b) || b < 0.0f || b > 1.0f) {
                        readerSawInvalid.store(true, std::memory_order_relaxed);
                    }
                    if (!ok) {
                        if (!snapshotsExactlyEqual(candidate, sentinel)) {
                            readerSawInvalid.store(true, std::memory_order_relaxed);
                        }
                        contentionFailures.fetch_add(1u, std::memory_order_relaxed);
                        continue;
                    }
                    if (!std::isfinite(candidate.lampBrightness)
                        || candidate.lampBrightness < 0.0f || candidate.lampBrightness > 1.0f
                        || !std::isfinite(candidate.sampleRateHz) || candidate.sampleRateHz <= 0.0f
                        || (hasLastValid && candidate.publicationCount < lastValid.publicationCount)) {
                        readerSawInvalid.store(true, std::memory_order_relaxed);
                    }
                    for (std::size_t i = 0; i < 4u; ++i) {
                        if (!std::isfinite(candidate.ldrResistanceOhms[i]) || candidate.ldrResistanceOhms[i] <= 0.0f
                            || !std::isfinite(candidate.ldrConductance[i])
                            || candidate.ldrConductance[i] < 0.0f || candidate.ldrConductance[i] > 1.0f) {
                            readerSawInvalid.store(true, std::memory_order_relaxed);
                        }
                    }
                    lastValid = candidate;
                    hasLastValid = true;
                    coherentReads.fetch_add(1u, std::memory_order_relaxed);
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
            require(coherentReads.load(std::memory_order_relaxed) > 100u,
                    "concurrent telemetry reader performed too few coherent reads");
            std::cout << "  intensive_reader_coherent_reads=" << coherentReads.load()
                      << " contention_failures=" << contentionFailures.load() << "\n";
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

// Scenario I: Deterministic contention failures & destination preservation.
void testDeterministicContentionAndDestinationPreservation() {
    OpticalTelemetryChannel ch;
    const float dark[4] { 2790000.0f, 2590000.0f, 3320000.0f, 4160000.0f };
    ch.initializeDark(48000.0f, dark, false, false);

    // Seed with a known valid publication (k = 1).
    std::array<float, 4> maxOhms1 {};
    float res1[4] {};
    const auto exp1 = makeSyntheticSnapshot(1u, maxOhms1, res1);
    float maxArr1[4] { maxOhms1[0], maxOhms1[1], maxOhms1[2], maxOhms1[3] };
    ch.publishWithCellMaxOhms(
        exp1.lampBrightness, exp1.rightLampBrightness,
        exp1.lampDrive, exp1.rightLampDrive,
        exp1.lfoPhase, exp1.rightLfoPhase,
        res1, maxArr1, exp1.sampleRateHz,
        exp1.bypassed, exp1.tempoSynced, exp1.phaseLocked);

    const auto sentinel = makeSentinelSnapshot();

    // 1. maxAttempts <= 0 returns false without modifying destination.
    {
        auto dst = sentinel;
        require(!ch.tryRead(dst, 0), "tryRead with maxAttempts=0 must return false");
        requireSnapshotExact(dst, sentinel, "maxAttempts=0");
        require(!ch.tryRead(dst, -3), "tryRead with negative maxAttempts must return false");
        requireSnapshotExact(dst, sentinel, "maxAttempts=-3");
    }

    // 2. Odd-sequence contention held across all attempts.
    {
        OpticalTelemetryChannel::ScopedWriteTransactionForTesting tx(ch);
        auto dst = sentinel;
        require(!ch.tryRead(dst), "tryRead during odd sequence must return false");
        requireSnapshotExact(dst, sentinel, "odd_sequence_contention");
    }

    // Immediately after scope ends, reading succeeds coherently with incremented publicationCount.
    {
        OpticalTelemetrySnapshot after {};
        require(ch.tryRead(after), "tryRead after odd-sequence scope must succeed");
        require(after.publicationCount == 2u, "expected publicationCount=2 after test write transaction");
        requireNear(after.lampBrightness, exp1.lampBrightness, 1.0e-6f, "payload preserved after test scope");
    }

    // 3. Deterministic s1 != s2 exhaustion across all 16 attempts via mid-read hook.
    {
        uint32_t nextK = 10u;
        int hookCalls = 0;
        auto dst = sentinel;
        const bool ok = ch.tryReadWithMidReadHookForTesting(
            dst,
            [&](int, uint32_t) noexcept {
                ++hookCalls;
                std::array<float, 4> mo {};
                float r[4] {};
                const auto s = makeSyntheticSnapshot(nextK++, mo, r);
                float ma[4] { mo[0], mo[1], mo[2], mo[3] };
                ch.publishWithCellMaxOhms(
                    s.lampBrightness, s.rightLampBrightness,
                    s.lampDrive, s.rightLampDrive,
                    s.lfoPhase, s.rightLfoPhase,
                    r, ma, s.sampleRateHz,
                    s.bypassed, s.tempoSynced, s.phaseLocked);
            },
            OpticalTelemetryChannel::kDefaultMaxReadAttempts);
        require(!ok, "mid-read writer on every attempt must return false");
        require(hookCalls == OpticalTelemetryChannel::kDefaultMaxReadAttempts,
                "expected hook to execute exactly kDefaultMaxReadAttempts times");
        requireSnapshotExact(dst, sentinel, "mid_read_exhaustion");
    }

    // 4. Mid-read contention on attempts 0..4, succeeds cleanly on attempt 5.
    {
        uint32_t nextK = 50u;
        uint32_t lastPublishedK = 0u;
        int hookCalls = 0;
        auto dst = sentinel;
        const bool ok = ch.tryReadWithMidReadHookForTesting(
            dst,
            [&](int attempt, uint32_t) noexcept {
                ++hookCalls;
                if (attempt < 5) {
                    const uint32_t k = nextK++;
                    lastPublishedK = k;
                    std::array<float, 4> mo {};
                    float r[4] {};
                    const auto s = makeSyntheticSnapshot(k, mo, r);
                    float ma[4] { mo[0], mo[1], mo[2], mo[3] };
                    ch.publishWithCellMaxOhms(
                        s.lampBrightness, s.rightLampBrightness,
                        s.lampDrive, s.rightLampDrive,
                        s.lfoPhase, s.rightLfoPhase,
                        r, ma, s.sampleRateHz,
                        s.bypassed, s.tempoSynced, s.phaseLocked);
                }
            },
            OpticalTelemetryChannel::kDefaultMaxReadAttempts);
        require(ok, "tryRead should succeed once mid-read contention stops on attempt 5");
        require(hookCalls == 6, "expected 6 hook calls (attempts 0..5)");
        std::array<float, 4> mo {};
        float r[4] {};
        const auto exp = makeSyntheticSnapshot(lastPublishedK, mo, r);
        requireNear(dst.lampBrightness, exp.lampBrightness, 1.0e-6f, "recovery lampBrightness");
        requireNear(dst.sampleRateHz, exp.sampleRateHz, 1.0e-3f, "recovery sampleRateHz");
        for (std::size_t i = 0; i < 4u; ++i) {
            requireNear(dst.ldrResistanceOhms[i], exp.ldrResistanceOhms[i], 1.0e-1f, "recovery ldrResistance");
            requireNear(dst.ldrConductance[i], exp.ldrConductance[i], 1.0e-5f, "recovery ldrConductance");
        }
        require(dst.bypassed == exp.bypassed && dst.tempoSynced == exp.tempoSynced
                    && dst.phaseLocked == exp.phaseLocked,
                "recovery flags mismatch");
    }

    std::cout << "[PASS] testDeterministicContentionAndDestinationPreservation\n";
}

// Scenario J: cellMaxOhms coherence inside publishWithCellMaxOhms & prepareToPlay reconfig.
void testCellMaxOhmsCoherenceAndReconfiguration() {
    OpticalTelemetryChannel ch;
    const float dark[4] { 2790000.0f, 2590000.0f, 3320000.0f, 4160000.0f };
    ch.initializeDark(48000.0f, dark, false, false);

    OpticalTelemetrySnapshot init {};
    require(ch.tryRead(init), "init tryRead failed");
    for (std::size_t i = 0; i < 4u; ++i) {
        requireNear(init.ldrConductance[i], 0.0f, 1.0e-6f, "dark conductance must be 0.0");
    }

    // Alternating two completely distinct (cellMaxOhms, ldrResistanceOhms, sampleRateHz) configs.
    const float maxA[4] { 2790000.0f, 2590000.0f, 3320000.0f, 4160000.0f };
    const float resA[4] { 279000.0f, 259000.0f, 332000.0f, 416000.0f };  // exact 10x ratio
    const float maxB[4] { 1000000.0f, 1200000.0f, 1400000.0f, 1600000.0f };
    const float resB[4] { 1000000.0f, 1200000.0f, 1400000.0f, 1600000.0f };  // exact 1x -> conductance 0.0

    std::atomic<bool> stop { false };
    std::atomic<bool> mismatchDetected { false };
    std::atomic<uint64_t> totalReads { 0u };
    std::atomic<uint64_t> totalRetriesFailed { 0u };

    auto readerFn = [&]() {
        const auto sentinel = makeSentinelSnapshot();
        while (!stop.load(std::memory_order_acquire)) {
            auto snap = sentinel;
            if (!ch.tryRead(snap)) {
                if (!snapshotsExactlyEqual(snap, sentinel)) {
                    mismatchDetected.store(true, std::memory_order_release);
                }
                totalRetriesFailed.fetch_add(1u, std::memory_order_relaxed);
                continue;
            }
            const bool isA = (std::abs(snap.sampleRateHz - 44100.0f) < 1.0f);
            const bool isB = (std::abs(snap.sampleRateHz - 96000.0f) < 1.0f);
            const bool isInit = (snap.publicationCount == 0u && std::abs(snap.sampleRateHz - 48000.0f) < 1.0f);
            if (!isA && !isB && !isInit) {
                mismatchDetected.store(true, std::memory_order_release);
                break;
            }
            if (isA || isB) {
                const float* expMax = isA ? maxA : maxB;
                const float* expRes = isA ? resA : resB;
                const bool expFlag = isB;
                if (snap.bypassed != expFlag || snap.tempoSynced != expFlag || snap.phaseLocked != expFlag) {
                    mismatchDetected.store(true, std::memory_order_release);
                    break;
                }
                for (std::size_t i = 0; i < 4u; ++i) {
                    const float expCond = OpticalTelemetryChannel::resistanceToNormalizedConductance(
                        expRes[i], expMax[i], i);
                    if (std::abs(snap.ldrResistanceOhms[i] - expRes[i]) > 1.0e-1f
                        || std::abs(snap.ldrConductance[i] - expCond) > 1.0e-5f) {
                        mismatchDetected.store(true, std::memory_order_release);
                        break;
                    }
                }
            }
            totalReads.fetch_add(1u, std::memory_order_relaxed);
        }
    };

    std::vector<std::thread> readers;
    for (int i = 0; i < 3; ++i) {
        readers.emplace_back(readerFn);
    }

    for (int iter = 0; iter < 150000; ++iter) {
        if ((iter & 1) == 0) {
            ch.publishWithCellMaxOhms(0.25f, 0.25f, 0.30f, 0.30f, 0.10f, 0.10f,
                                      resA, maxA, 44100.0f, false, false, false);
        } else {
            ch.publishWithCellMaxOhms(0.75f, 0.75f, 0.80f, 0.80f, 0.60f, 0.60f,
                                      resB, maxB, 96000.0f, true, true, true);
        }
    }
    stop.store(true, std::memory_order_release);
    for (auto& t : readers) {
        t.join();
    }
    require(!mismatchDetected.load(std::memory_order_acquire),
            "detected mismatched cellMaxOhms / payload across concurrent publishWithCellMaxOhms");
    require(totalReads.load(std::memory_order_relaxed) > 1000u, "too few coherent reads in cellMaxOhms test");

    // Verify prepareToPlay() sample-rate reconfigurations with concurrent reader.
    Pico2VibeAudioProcessor proc;
    const std::array<double, 4> sampleRates { 44100.0, 48000.0, 96000.0, 192000.0 };
    std::atomic<bool> stopPrepReader { false };
    std::atomic<bool> prepReaderError { false };
    std::atomic<uint64_t> prepReads { 0u };

    std::thread prepReader([&]() {
        const auto sentinel = makeSentinelSnapshot();
        while (!stopPrepReader.load(std::memory_order_acquire)) {
            auto snap = sentinel;
            if (!proc.tryGetOpticalTelemetry(snap)) {
                if (!snapshotsExactlyEqual(snap, sentinel)) {
                    prepReaderError.store(true, std::memory_order_release);
                }
                continue;
            }
            bool knownRate = false;
            for (double sr : sampleRates) {
                if (std::abs(snap.sampleRateHz - static_cast<float>(sr)) < 1.0f) {
                    knownRate = true;
                }
            }
            if (!knownRate || !floatBitsEqual(snap.lampBrightness, 0.0f)) {
                prepReaderError.store(true, std::memory_order_release);
                break;
            }
            for (std::size_t i = 0; i < 4u; ++i) {
                if (!std::isfinite(snap.ldrConductance[i]) || std::abs(snap.ldrConductance[i]) > 1.0e-5f) {
                    prepReaderError.store(true, std::memory_order_release);
                    break;
                }
            }
            prepReads.fetch_add(1u, std::memory_order_relaxed);
        }
    });

    for (int iter = 0; iter < 120; ++iter) {
        proc.prepareToPlay(sampleRates[static_cast<std::size_t>(iter) % sampleRates.size()], 128);
    }
    stopPrepReader.store(true, std::memory_order_release);
    prepReader.join();
    require(!prepReaderError.load(std::memory_order_acquire),
            "concurrent reader observed incoherent snapshot during prepareToPlay reconfiguration");

    std::cout << "[PASS] testCellMaxOhmsCoherenceAndReconfiguration reads=" << totalReads.load()
              << " retries_exhausted=" << totalRetriesFailed.load()
              << " prep_reads=" << prepReads.load() << "\n";
}

// Scenario K: Synthetic multi-reader concurrency & intense contention (300,000 publications, 4 readers).
void testSyntheticMultiReaderConcurrencyAndContention() {
    constexpr uint32_t kNumPublications = 300000u;
    OpticalTelemetryChannel ch;
    const float dark[4] { 2790000.0f, 2590000.0f, 3320000.0f, 4160000.0f };
    ch.initializeDark(48000.0f, dark, false, false);

    std::atomic<bool> stop { false };
    std::atomic<bool> failed { false };
    std::atomic<uint64_t> coherentReads { 0u };
    std::atomic<uint64_t> failedReads { 0u };

    auto readerFn = [&]() {
        const auto sentinel = makeSentinelSnapshot();
        OpticalTelemetrySnapshot lastValid {};
        bool hasLastValid = false;
        while (!stop.load(std::memory_order_acquire)) {
            auto candidate = sentinel;
            if (!ch.tryRead(candidate)) {
                if (!snapshotsExactlyEqual(candidate, sentinel)) {
                    failed.store(true, std::memory_order_release);
                    break;
                }
                failedReads.fetch_add(1u, std::memory_order_relaxed);
                continue;
            }
            if (hasLastValid && candidate.publicationCount < lastValid.publicationCount) {
                failed.store(true, std::memory_order_release);
                break;
            }
            if (candidate.publicationCount == 0u) {
                if (!floatBitsEqual(candidate.lampBrightness, 0.0f)
                    || std::abs(candidate.sampleRateHz - 48000.0f) > 1.0f) {
                    failed.store(true, std::memory_order_release);
                    break;
                }
            } else {
                try {
                    requireMatchesSynthetic(candidate, candidate.publicationCount, "synthetic_spmc");
                } catch (...) {
                    failed.store(true, std::memory_order_release);
                    break;
                }
            }
            lastValid = candidate;
            hasLastValid = true;
            coherentReads.fetch_add(1u, std::memory_order_relaxed);
        }
    };

    std::vector<std::thread> readers;
    for (int i = 0; i < 4; ++i) {
        readers.emplace_back(readerFn);
    }

    for (uint32_t k = 1u; k <= kNumPublications; ++k) {
        std::array<float, 4> maxOhms {};
        float res[4] {};
        const auto exp = makeSyntheticSnapshot(k, maxOhms, res);
        if (k == 1u || (k & 63u) == 0u) {
            float maxArr[4] { maxOhms[0], maxOhms[1], maxOhms[2], maxOhms[3] };
            ch.publishWithCellMaxOhms(
                exp.lampBrightness, exp.rightLampBrightness,
                exp.lampDrive, exp.rightLampDrive,
                exp.lfoPhase, exp.rightLfoPhase,
                res, maxArr, exp.sampleRateHz,
                exp.bypassed, exp.tempoSynced, exp.phaseLocked);
        } else {
            ch.publish(
                exp.lampBrightness, exp.rightLampBrightness,
                exp.lampDrive, exp.rightLampDrive,
                exp.lfoPhase, exp.rightLfoPhase,
                res, exp.sampleRateHz,
                exp.bypassed, exp.tempoSynced, exp.phaseLocked);
        }
    }

    stop.store(true, std::memory_order_release);
    for (auto& t : readers) {
        t.join();
    }

    require(!failed.load(std::memory_order_acquire),
            "multi-reader synthetic concurrency test detected torn or incoherent snapshot");
    require(coherentReads.load(std::memory_order_relaxed) > 1000u,
            "multi-reader synthetic test performed too few coherent reads");

    OpticalTelemetrySnapshot finalSnap {};
    require(ch.tryRead(finalSnap), "final synthetic tryRead failed");
    require(finalSnap.publicationCount == kNumPublications, "final publicationCount mismatch");
    requireMatchesSynthetic(finalSnap, kNumPublications, "synthetic_final");

    std::cout << "[PASS] testSyntheticMultiReaderConcurrencyAndContention pubs=" << kNumPublications
              << " coherent_reads=" << coherentReads.load()
              << " contention_failures=" << failedReads.load() << "\n";
}

// Scenario L: Editor preserves last valid snapshot on contention & keeps bypass immediate.
void testEditorLastValidSnapshotFallback() {
    constexpr double sr = 48000.0;
    constexpr int bs = 128;

    Pico2VibeAudioProcessor proc;
    proc.prepareToPlay(sr, bs);
    setParameter(proc, "phase_lock", 0.0f);
    setParameter(proc, "lfo_rate_hz", 2.0f);
    setParameter(proc, "depth", 0.90f);

    // 1. Pre-first-read contention: editor starts dark & predictable; bypass remains immediate.
    {
        auto contention = proc.createOpticalTelemetryContentionScopeForTesting();
        Pico2VibeAudioProcessorEditor editor(proc);
        auto* chamber = dynamic_cast<OpticalChamberComponent*>(findById(editor, "optical_chamber"));
        require(chamber != nullptr, "optical_chamber missing");
        require(!editor.hasValidOpticalSnapshotForTesting(),
                "editor must not mark snapshot valid before first coherent read");
        requireNear(chamber->getLampBrightness(), 0.0f, 0.0f, "pre-first-read brightness must be 0.0");
        for (std::size_t i = 0; i < 4u; ++i) {
            requireNear(chamber->getVisualState().ldrConductance[i], 0.0f, 0.0f,
                        "pre-first-read LDR conductance must be 0.0");
        }

        setParameter(proc, "bypass", 1.0f);
        editor.syncUiFromProcessorNow();
        require(chamber->isBypassed(), "bypass must update immediately even before first valid telemetry read");
        setParameter(proc, "bypass", 0.0f);
        editor.syncUiFromProcessorNow();
        require(!chamber->isBypassed(), "unbypass must update immediately during pre-first-read contention");
    }

    // 2. Mid-run contention: preserve last coherent snapshot without flicker/darkening/LDR zeroing.
    juce::AudioBuffer<float> buf(2, bs);
    juce::MidiBuffer midi;
    for (int b = 0; b < 80; ++b) {
        fillSignal(buf, b * bs, sr);
        proc.processBlock(buf, midi);
    }

    Pico2VibeAudioProcessorEditor editor(proc);
    auto* chamber = dynamic_cast<OpticalChamberComponent*>(findById(editor, "optical_chamber"));
    require(chamber != nullptr, "optical_chamber missing");
    require(editor.hasValidOpticalSnapshotForTesting(), "editor should have valid snapshot after contention cleared");
    const auto savedSnap = editor.getLastValidOpticalSnapshotForTesting();
    require(savedSnap.lampBrightness > 0.05f, "expected warm lamp before mid-run contention");
    require(savedSnap.ldrConductance[0] > 0.01f, "expected non-zero LDR conductance before mid-run contention");

    {
        auto contention = proc.createOpticalTelemetryContentionScopeForTesting();
        const uint64_t repaintsBefore = chamber->getRepaintRequestCountForTesting();
        for (int tick = 0; tick < 25; ++tick) {
            editor.syncUiFromProcessorNow();
            requireSnapshotExact(editor.getLastValidOpticalSnapshotForTesting(), savedSnap, "mid_run_contention");
            requireNear(chamber->getLampBrightness(), savedSnap.lampBrightness, 0.0f,
                        "lamp brightness changed or darkened during contention");
            requireNear(chamber->getEffectiveLampBrightness(), savedSnap.lampBrightness, 0.0f,
                        "effective brightness flickered during contention");
            for (std::size_t i = 0; i < 4u; ++i) {
                requireNear(chamber->getVisualState().ldrConductance[i], savedSnap.ldrConductance[i], 0.0f,
                            "LDR conductance zeroed or altered during contention");
            }
        }
        require(chamber->getRepaintRequestCountForTesting() == repaintsBefore,
                "contention retries triggered spurious chamber repaints");

        // Bypass toggles must still take effect immediately without losing saved optical state.
        setParameter(proc, "bypass", 1.0f);
        editor.syncUiFromProcessorNow();
        require(chamber->isBypassed(), "bypass did not update immediately during contention");
        requireNear(chamber->getEffectiveLampBrightness(), 0.0f, 0.0f, "bypassed effective brightness must be 0");
        requireNear(chamber->getLampBrightness(), savedSnap.lampBrightness, 0.0f,
                    "bypass under contention overwrote underlying lamp brightness");

        setParameter(proc, "bypass", 0.0f);
        editor.syncUiFromProcessorNow();
        require(!chamber->isBypassed(), "unbypass did not update immediately during contention");
        requireNear(chamber->getEffectiveLampBrightness(), savedSnap.lampBrightness, 0.0f,
                    "unbypass under contention did not restore saved brightness");
    }

    // Resume processing after contention ends and confirm updates resume cleanly.
    for (int b = 80; b < 110; ++b) {
        fillSignal(buf, b * bs, sr);
        proc.processBlock(buf, midi);
    }
    editor.syncUiFromProcessorNow();
    const auto resumedSnap = editor.getLastValidOpticalSnapshotForTesting();
    require(resumedSnap.publicationCount > savedSnap.publicationCount,
            "editor failed to resume coherent telemetry updates after contention cleared");
    requireSnapshotValid(resumedSnap, "resumed_after_contention");

    std::cout << "[PASS] testEditorLastValidSnapshotFallback savedB=" << savedSnap.lampBrightness
              << " resumedB=" << resumedSnap.lampBrightness << "\n";
}

// Scenario M: Representative UI usage conditions across presets, sync, voicings, A/B, automation, state restore, resize.
void testRepresentativeUiUsageConditions() {
    constexpr double sr = 48000.0;
    constexpr int bs = 128;

    SimPlayHead ph;
    Pico2VibeAudioProcessor proc;
    proc.setPlayHead(&ph);
    proc.prepareToPlay(sr, bs);

    auto editor = std::make_unique<Pico2VibeAudioProcessorEditor>(proc);
    auto* chamber = dynamic_cast<OpticalChamberComponent*>(findById(*editor, "optical_chamber"));
    require(chamber != nullptr && chamber->hasValidAssets(), "chamber or embedded assets missing");

    juce::AudioBuffer<float> buf(2, bs);
    juce::MidiBuffer midi;
    int64_t samplePos = 0;

    auto pumpBlocks = [&](int count, const std::string& ctx) {
        for (int b = 0; b < count; ++b) {
            fillSignal(buf, samplePos, sr);
            proc.processBlock(buf, midi);
            for (int c = 0; c < buf.getNumChannels(); ++c) {
                const float* p = buf.getReadPointer(c);
                for (int i = 0; i < bs; ++i) {
                    require(std::isfinite(p[i]), ctx + ": non-finite audio sample");
                }
            }
            samplePos += bs;
        }
        editor->syncUiFromProcessorNow();
        (void)requireCoherentSnapshot(proc, ctx);
        require(proc.isProductionOpticalCalibrationActiveForTesting(), ctx + ": B_REFIT inactive");
    };

    // All 12 factory presets.
    const int numPresets = Pico2VibeAudioProcessor::customProgramIndex();
    require(numPresets == 12, "expected 12 factory presets");
    for (int p = 0; p < numPresets; ++p) {
        proc.setCurrentProgram(p);
        pumpBlocks(4, "preset_" + std::to_string(p));
    }

    // Min / max manual Rate.
    setParameter(proc, "tempo_sync", 0.0f);
    setParameter(proc, "phase_lock", 0.0f);
    setParameter(proc, "lfo_rate_hz", 0.02f);
    pumpBlocks(8, "rate_min");
    setParameter(proc, "lfo_rate_hz", 12.0f);
    pumpBlocks(8, "rate_max");

    // Tempo Sync (host BPM + fallback BPM) & Phase Lock ON/OFF.
    setParameter(proc, "tempo_sync", 1.0f);
    setParameter(proc, "phase_lock", 1.0f);
    ph.set(128.0, 1.25, true);
    pumpBlocks(6, "tempo_sync_host");
    setParameter(proc, "phase_lock", 0.0f);
    pumpBlocks(4, "phase_lock_off");
    ph.setWithoutBpm(2.5, true);
    pumpBlocks(4, "tempo_sync_fallback");

    // Voicing switches.
    for (int v : { 0, 1, 5, 15 }) {
        setParameter(proc, "voicing", static_cast<float>(v));
        pumpBlocks(4, "voicing_" + std::to_string(v));
    }

    // A/B slot toggle.
    proc.selectComparisonSlot(1);
    setParameter(proc, "depth", 0.35f);
    pumpBlocks(4, "ab_slot_b");
    proc.selectComparisonSlot(0);
    pumpBlocks(4, "ab_slot_a");

    // Bypass ON / OFF.
    setParameter(proc, "bypass", 1.0f);
    pumpBlocks(6, "bypass_on");
    require(chamber->isBypassed(), "chamber should reflect bypass ON");
    requireNear(chamber->getEffectiveLampBrightness(), 0.0f, 0.0f, "bypassed chamber alpha must be 0");
    setParameter(proc, "bypass", 0.0f);
    pumpBlocks(6, "bypass_off");
    require(!chamber->isBypassed(), "chamber should reflect bypass OFF");

    // Automation ramp.
    for (int step = 0; step < 12; ++step) {
        const float t = static_cast<float>(step) / 11.0f;
        setParameter(proc, "depth", 0.1f + 0.85f * t);
        setParameter(proc, "feedback", 0.05f + 0.50f * t);
        setParameter(proc, "mix", 0.15f + 0.70f * t);
        setParameter(proc, "input_drive", 0.8f + 2.5f * t);
        pumpBlocks(1, "automation_" + std::to_string(step));
    }

    // State save / restore.
    juce::MemoryBlock state;
    proc.getStateInformation(state);
    setParameter(proc, "depth", 0.22f);
    proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    pumpBlocks(4, "state_restore");
    requireNear(getParameterValue(proc, "depth"), 0.95f, 1.0e-4f, "state restore did not restore depth");

    // Resize checks (100%, 150%, 200%, back to 100%).
    for (const auto& sz : std::array<std::pair<int, int>, 4> {
             std::pair { 1000, 480 }, { 1500, 720 }, { 2000, 960 }, { 1000, 480 } }) {
        editor->setSize(sz.first, sz.second);
        editor->syncUiFromProcessorNow();
        require(!chamber->getRenderedChamberBounds().isEmpty(), "empty chamber bounds after resize");
        require(chamber->hasValidAssets(), "assets invalidated after resize");
    }

    // Close & reopen editor.
    editor.reset();
    for (int b = 0; b < 6; ++b) {
        fillSignal(buf, samplePos, sr);
        proc.processBlock(buf, midi);
        samplePos += bs;
    }
    editor = std::make_unique<Pico2VibeAudioProcessorEditor>(proc);
    chamber = dynamic_cast<OpticalChamberComponent*>(findById(*editor, "optical_chamber"));
    require(chamber != nullptr && editor->hasValidOpticalSnapshotForTesting(),
            "reopened editor failed to obtain valid optical snapshot");

    proc.setPlayHead(nullptr);
    std::cout << "[PASS] testRepresentativeUiUsageConditions\n";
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
        testDeterministicContentionAndDestinationPreservation();
        testCellMaxOhmsCoherenceAndReconfiguration();
        testSyntheticMultiReaderConcurrencyAndContention();
        testEditorLastValidSnapshotFallback();
        testRepresentativeUiUsageConditions();
        std::cout << "[PASS] optical_telemetry_test\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "[FAIL] optical_telemetry_test: " << e.what() << "\n";
        return 1;
    }
}
