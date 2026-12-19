#include "OpticalTelemetry.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "TestHarness.h"

#include "dsp/vibe_core.hpp"

#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace pico2vibe::test;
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

void writePng(const juce::File& file, const juce::Image& img) {
    file.getParentDirectory().createDirectory();
    auto stream = file.createOutputStream();
    require(stream != nullptr, "cannot open PNG output: " + file.getFullPathName().toStdString());
    stream->setPosition(0);
    stream->truncate();
    juce::PNGImageFormat png;
    require(png.writeImageToStream(img, *stream), "cannot encode PNG: " + file.getFullPathName().toStdString());
}

void fillInput(juce::AudioBuffer<float>& buf, int64_t startSample, double sr) {
    for (int i = 0; i < buf.getNumSamples(); ++i) {
        const double t = static_cast<double>(startSample + i) / sr;
        const float l = static_cast<float>(0.22 * std::sin(2.0 * kPiD * 220.0 * t));
        const float r = static_cast<float>(0.20 * std::sin(2.0 * kPiD * 330.0 * t));
        buf.setSample(0, i, l);
        buf.setSample(1, i, r);
    }
}

void dismissStartupSplash(Pico2VibeAudioProcessorEditor& editor) {
    editor.createComponentSnapshot(editor.getLocalBounds());
    for (int i = 0; i < 130; ++i) {
        juce::Thread::sleep(50);
        juce::Timer::callPendingTimersSynchronously();
    }
}

void runMicroBenchmarks(Pico2VibeAudioProcessor& proc,
                        Pico2VibeAudioProcessorEditor& editor,
                        OpticalChamberComponent& chamber) {
    // 1. Isolated OpticalTelemetryChannel::publish() cost.
    pico2vibe::runtime::OpticalTelemetryChannel benchChannel;
    const float res[4] { 405000.0f, 233000.0f, 290000.0f, 240000.0f };
    benchChannel.initializeDark(48000.0f, res, false, false);
    constexpr int kPubIters = 1000000;
    volatile float sink = 0.0f;
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < kPubIters; ++i) {
        const float b = static_cast<float>(i & 1023) * (1.0f / 1023.0f);
        benchChannel.publish(b, 1.0f - b, 0.5f, 0.5f, b, 1.0f - b, res, 48000.0f, false, false, false);
    }
    const auto t1 = std::chrono::steady_clock::now();
    sink = benchChannel.readLampBrightness();
    const double nsPerPublish = static_cast<double>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count()) / kPubIters;

    // 1b. Isolated OpticalTelemetryChannel::tryRead() cost (uncontended coherent snapshot).
    constexpr int kReadIters = 1000000;
    pico2vibe::runtime::OpticalTelemetrySnapshot readSnap;
    const auto r0 = std::chrono::steady_clock::now();
    for (int i = 0; i < kReadIters; ++i) {
        const bool ok = benchChannel.tryRead(readSnap);
        if (!ok) {
            throw std::runtime_error("uncontended benchmark tryRead() failed");
        }
        sink += readSnap.lampBrightness;
    }
    const auto r1 = std::chrono::steady_clock::now();
    const double nsPerTryRead = static_cast<double>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(r1 - r0).count()) / kReadIters;

    // 2. OpticalChamberComponent render cost at 100% and 200% editor scales.
    auto measurePaintUs = [&](int w, int h, int iters) {
        editor.setSize(w, h);
        // Warm up.
        (void)chamber.createComponentSnapshot(chamber.getLocalBounds());
        const auto s0 = std::chrono::steady_clock::now();
        for (int i = 0; i < iters; ++i) {
            chamber.setLampBrightness(0.20f + 0.60f * static_cast<float>(i & 15) / 15.0f);
            auto img = chamber.createComponentSnapshot(chamber.getLocalBounds());
            sink = static_cast<float>(img.getWidth());
        }
        const auto s1 = std::chrono::steady_clock::now();
        return static_cast<double>(
            std::chrono::duration_cast<std::chrono::microseconds>(s1 - s0).count()) / iters;
    };

    const double paintUs100 = measurePaintUs(1000, 480, 120);
    const double paintUs200 = measurePaintUs(2000, 960, 60);
    editor.setSize(1000, 480);

    std::cout << "BENCH_LATENCY_SAMPLES=" << proc.getLatencySamples() << "\n";
    std::cout << std::fixed << std::setprecision(2)
              << "BENCH_PUBLISH_NS_PER_BLOCK=" << nsPerPublish << "\n"
              << "BENCH_PUBLISH_NS_PER_FRAME_BS128=" << (nsPerPublish / 128.0) << "\n"
              << "BENCH_PUBLISH_NS_PER_FRAME_BS256=" << (nsPerPublish / 256.0) << "\n"
              << "BENCH_TRYREAD_NS_PER_CALL=" << nsPerTryRead << "\n"
              << "BENCH_CHAMBER_PAINT_US_100=" << paintUs100
              << " (" << (paintUs100 / 16666.7 * 100.0) << "% of 60Hz budget)\n"
              << "BENCH_CHAMBER_PAINT_US_200=" << paintUs200
              << " (" << (paintUs200 / 16666.7 * 100.0) << "% of 60Hz budget)\n";
    (void)sink;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        const bool benchOnly = (argc >= 2 && std::string(argv[1]) == "--bench-only");
        if (!benchOnly && argc < 3) {
            std::cerr << "Usage: optical_telemetry_capture --bench-only | <output_docs_dir> <frames_scratch_dir>\n";
            return 2;
        }
        juce::ScopedJuceInitialiser_GUI juceInit;

        // Warm up one editor to dismiss JUCE startup splash cleanly.
        {
            Pico2VibeAudioProcessor benchProc;
            benchProc.prepareToPlay(48000.0, 128);
            Pico2VibeAudioProcessorEditor benchEditor(benchProc);
            dismissStartupSplash(benchEditor);
            auto* benchChamber = dynamic_cast<OpticalChamberComponent*>(findById(benchEditor, "optical_chamber"));
            require(benchChamber != nullptr, "optical_chamber missing");
            runMicroBenchmarks(benchProc, benchEditor, *benchChamber);
        }

        if (benchOnly) {
            std::cout << "[PASS] optical_telemetry_capture --bench-only\n";
            return 0;
        }

        const juce::File docsDir(juce::String::fromUTF8(argv[1]));
        const juce::File framesDir(juce::String::fromUTF8(argv[2]));
        docsDir.createDirectory();
        framesDir.createDirectory();

        std::ofstream csv(docsDir.getChildFile("optical-telemetry-trace.csv").getFullPathName().toStdString());
        require(csv.is_open(), "cannot create optical-telemetry-trace.csv");
        csv << "scenario,frame,sample_pos,time_sec,lfo_phase,lfo_excitation,lamp_drive,lamp_brightness,ui_alpha,bypassed,"
               "ldr0_ohms,ldr1_ohms,ldr2_ohms,ldr3_ohms,ldr0_cond,ldr1_cond,ldr2_cond,ldr3_cond\n";

        constexpr double sr = 48000.0;
        constexpr int blockSize = 128;

        auto captureScenario = [&](const std::string& name,
                                   int numFrames,
                                   int samplesPerFrame,
                                   bool fullEditorScaled,
                                   auto setupFn,
                                   auto perFrameFn,
                                   int keyframeIndex,
                                   const char* keyframeFilename) {
            SimPlayHead ph;
            Pico2VibeAudioProcessor proc;
            proc.setPlayHead(&ph);
            proc.prepareToPlay(sr, blockSize);
            setupFn(proc, ph);
            Pico2VibeAudioProcessorEditor editor(proc);
            auto* chamber = dynamic_cast<OpticalChamberComponent*>(findById(editor, "optical_chamber"));
            require(chamber != nullptr, "optical_chamber missing");

            // Warm up optical model slightly before frame 0 so thermal trace starts alive.
            juce::MidiBuffer midi;
            int64_t samplePos = 0;
            const auto scenDir = framesDir.getChildFile(name.c_str());
            scenDir.createDirectory();

            for (int f = 0; f < numFrames; ++f) {
                perFrameFn(proc, ph, f, samplePos);
                int remaining = samplesPerFrame;
                while (remaining > 0) {
                    const int n = std::min(blockSize, remaining);
                    juce::AudioBuffer<float> buf(2, n);
                    fillInput(buf, samplePos, sr);
                    proc.processBlock(buf, midi);
                    samplePos += n;
                    remaining -= n;
                }
                editor.syncUiFromProcessorNow();

                pico2vibe::runtime::OpticalTelemetrySnapshot snap;
                require(proc.tryGetOpticalTelemetry(snap),
                        "coherent optical telemetry read failed in capture scenario " + name);
                const float exc = EffectLFO::reference_excitation(snap.lfoPhase);
                const float uiAlpha = chamber->getEffectiveLampBrightness();
                csv << name << "," << f << "," << samplePos << ","
                    << std::fixed << std::setprecision(6)
                    << (static_cast<double>(samplePos) / sr) << ","
                    << snap.lfoPhase << "," << exc << "," << snap.lampDrive << ","
                    << snap.lampBrightness << "," << uiAlpha << "," << (chamber->isBypassed() ? 1 : 0) << ","
                    << std::setprecision(1)
                    << snap.ldrResistanceOhms[0] << "," << snap.ldrResistanceOhms[1] << ","
                    << snap.ldrResistanceOhms[2] << "," << snap.ldrResistanceOhms[3] << ","
                    << std::setprecision(6)
                    << snap.ldrConductance[0] << "," << snap.ldrConductance[1] << ","
                    << snap.ldrConductance[2] << "," << snap.ldrConductance[3] << "\n";

                const juce::String frameName = "frame_" + juce::String(f).paddedLeft('0', 3) + ".png";
                if (fullEditorScaled) {
                    const auto fullImg = editor.createComponentSnapshot(editor.getLocalBounds());
                    const auto scaledImg = fullImg.rescaled(600, 288, juce::Graphics::highResamplingQuality);
                    writePng(scenDir.getChildFile(frameName), scaledImg);
                    if (f == keyframeIndex && keyframeFilename != nullptr) {
                        writePng(docsDir.getChildFile(keyframeFilename), fullImg);
                    }
                } else {
                    const auto chamberImg = chamber->createComponentSnapshot(chamber->getLocalBounds());
                    writePng(scenDir.getChildFile(frameName), chamberImg);
                    if (f == keyframeIndex && keyframeFilename != nullptr) {
                        const auto fullImg = editor.createComponentSnapshot(editor.getLocalBounds());
                        writePng(docsDir.getChildFile(keyframeFilename), fullImg);
                    }
                }
            }
            proc.setPlayHead(nullptr);
            std::cout << "CAPTURED " << name << ": " << numFrames << " frames\n";
        };

        // 1. Slow modulation (0.25 Hz, 4.0 s @ 25 fps)
        captureScenario(
            "slow", 100, 1920, false,
            [](Pico2VibeAudioProcessor& p, SimPlayHead&) {
                setParameter(p, "phase_lock", 0.0f);
                setParameter(p, "tempo_sync", 0.0f);
                setParameter(p, "lfo_rate_hz", 0.25f);
                setParameter(p, "depth", 0.92f);
                setParameter(p, "sweep_min", 0.45f);
                setParameter(p, "sweep_max", 1.00f);
            },
            [](Pico2VibeAudioProcessor&, SimPlayHead&, int, int64_t) {},
            50, "keyframe-slow.png");

        // 2. Medium modulation (1.2 Hz, Classic Uni-Vibe, 3.0 s @ 25 fps)
        captureScenario(
            "medium", 75, 1920, false,
            [](Pico2VibeAudioProcessor& p, SimPlayHead&) {
                p.setCurrentProgram(0);
                setParameter(p, "phase_lock", 0.0f);
                setParameter(p, "lfo_rate_hz", 1.20f);
            },
            [](Pico2VibeAudioProcessor&, SimPlayHead&, int, int64_t) {},
            20, "keyframe-medium.png");

        // 3. Fast modulation (6.0 Hz, 2.0 s @ 50 fps)
        captureScenario(
            "fast", 100, 960, false,
            [](Pico2VibeAudioProcessor& p, SimPlayHead&) {
                setParameter(p, "phase_lock", 0.0f);
                setParameter(p, "lfo_rate_hz", 6.0f);
                setParameter(p, "depth", 0.90f);
                setParameter(p, "sweep_min", 0.45f);
                setParameter(p, "sweep_max", 1.00f);
                setParameter(p, "lamp_lag", 0.65f);
            },
            [](Pico2VibeAudioProcessor&, SimPlayHead&, int, int64_t) {},
            25, "keyframe-fast.png");

        // 4. Tempo Sync (120 BPM, 1 beat/cycle, Phase Lock ON, 3.0 s @ 25 fps)
        captureScenario(
            "tempo_sync", 75, 1920, true,
            [](Pico2VibeAudioProcessor& p, SimPlayHead& ph) {
                setParameter(p, "tempo_sync", 1.0f);
                setParameter(p, "phase_lock", 1.0f);
                setParameter(p, "tempo_division_beats", 1.0f);
                setParameter(p, "depth", 0.90f);
                ph.set(120.0, 0.0, true);
            },
            [](Pico2VibeAudioProcessor&, SimPlayHead& ph, int, int64_t samplePos) {
                const double ppq = static_cast<double>(samplePos) * (120.0 / (60.0 * 48000.0));
                ph.set(120.0, ppq, true);
            },
            13, "keyframe-tempo-sync.png");

        // 5. Rate change (0.5 Hz -> 2.0 Hz -> 6.0 Hz, 4.0 s @ 25 fps)
        captureScenario(
            "rate_change", 100, 1920, true,
            [](Pico2VibeAudioProcessor& p, SimPlayHead&) {
                setParameter(p, "phase_lock", 0.0f);
                setParameter(p, "tempo_sync", 0.0f);
                setParameter(p, "depth", 0.90f);
                setParameter(p, "lfo_rate_hz", 0.50f);
            },
            [](Pico2VibeAudioProcessor& p, SimPlayHead&, int f, int64_t) {
                if (f == 35) setParameter(p, "lfo_rate_hz", 2.0f);
                if (f == 68) setParameter(p, "lfo_rate_hz", 6.0f);
            },
            50, "keyframe-rate-change.png");

        // 6. Bypass toggle (active -> ON -> OFF, 3.6 s @ 25 fps)
        captureScenario(
            "bypass_toggle", 90, 1920, true,
            [](Pico2VibeAudioProcessor& p, SimPlayHead&) {
                setParameter(p, "phase_lock", 0.0f);
                setParameter(p, "tempo_sync", 0.0f);
                setParameter(p, "depth", 0.90f);
                setParameter(p, "lfo_rate_hz", 1.25f);
                setParameter(p, "bypass", 0.0f);
            },
            [](Pico2VibeAudioProcessor& p, SimPlayHead&, int f, int64_t) {
                if (f == 30) setParameter(p, "bypass", 1.0f);
                if (f == 60) setParameter(p, "bypass", 0.0f);
            },
            45, "keyframe-bypass-on.png");

        std::cout << "[PASS] optical_telemetry_capture\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "[FAIL] optical_telemetry_capture: " << e.what() << "\n";
        return 1;
    }
}
