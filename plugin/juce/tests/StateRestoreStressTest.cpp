#include "TestHarness.h"

#include <atomic>
#include <chrono>
#include <iostream>
#include <thread>
#include <vector>

namespace {
using namespace pico2vibe::test;
}

int main() {
    try {
        juce::ScopedJuceInitialiser_GUI juceInit;
        Pico2VibeAudioProcessor proc;
        proc.prepareToPlay(48000.0, 128);

        std::vector<juce::MemoryBlock> snapshots;
        const int presetChoices[] = { 0, 3, 6, 11 };
        for (std::size_t idx = 0; idx < 4; ++idx) {
            proc.setCurrentProgram(presetChoices[idx]);
            setParameter(proc, "quality", static_cast<float>(idx % 3));
            juce::MemoryBlock mb;
            proc.getStateInformation(mb);
            snapshots.push_back(std::move(mb));
        }

        std::atomic<bool> stop { false };
        std::atomic<bool> failure { false };
        std::atomic<uint64_t> audioBlocks { 0 };
        std::atomic<uint64_t> controlOps { 0 };

        std::thread audioThread([&]() {
            int64_t sampleTime = 0;
            const int sizes[] = { 32, 64, 127, 128, 256 };
            int idx = 0;
            while (!stop.load(std::memory_order_acquire)) {
                const int n = sizes[idx++ % 5];
                juce::AudioBuffer<float> buf(2, n);
                for (int i = 0; i < n; ++i) {
                    const float x = 0.2f * static_cast<float>(std::sin(2.0 * kPiD * 220.0 * static_cast<double>(sampleTime + i) / 48000.0));
                    buf.setSample(0, i, x);
                    buf.setSample(1, i, x);
                }
                juce::MidiBuffer midi;
                proc.processBlock(buf, midi);
                for (int ch = 0; ch < 2; ++ch) {
                    for (int i = 0; i < n; ++i) {
                        const float s = buf.getSample(ch, i);
                        if (!std::isfinite(s) || std::abs(s) > 3.0f) {
                            failure.store(true, std::memory_order_release);
                            return;
                        }
                    }
                }
                if (!std::isfinite(proc.getOutputMeterLeft()) || !std::isfinite(proc.getOutputMeterRight())) {
                    failure.store(true, std::memory_order_release);
                    return;
                }
                sampleTime += n;
                audioBlocks.fetch_add(1u, std::memory_order_relaxed);
            }
        });

        auto controlWorker = [&](int seedOffset) {
            for (int i = 0; i < 400; ++i) {
                if (failure.load(std::memory_order_acquire)) break;
                const int mode = (i + seedOffset) % 6;
                switch (mode) {
                    case 0:
                        proc.setCurrentProgram((i + seedOffset) % Pico2VibeAudioProcessor::customProgramIndex());
                        break;
                    case 1:
                        proc.selectComparisonSlot((i + seedOffset) % 2);
                        break;
                    case 2:
                        setParameter(proc, "quality", static_cast<float>((i + seedOffset) % 3));
                        break;
                    case 3:
                        setParameter(proc, "voicing", static_cast<float>((i + seedOffset) % Pico2VibeAudioProcessor::voicingChoices().size()));
                        break;
                    case 4: {
                        const auto& snap = snapshots[static_cast<std::size_t>((i + seedOffset) % 4)];
                        proc.setStateInformation(snap.getData(), static_cast<int>(snap.getSize()));
                        break;
                    }
                    case 5: {
                        juce::MemoryBlock out;
                        proc.getStateInformation(out);
                        if (out.getSize() == 0) failure.store(true, std::memory_order_release);
                        setParameter(proc, "depth", 0.1f + 0.8f * static_cast<float>(i % 10) / 9.0f);
                        setParameter(proc, "feedback", 0.05f + 0.5f * static_cast<float>(i % 7) / 6.0f);
                        setParameter(proc, "bypass", (i % 11 == 0) ? 1.0f : 0.0f);
                        break;
                    }
                    default:
                        break;
                }
                controlOps.fetch_add(1u, std::memory_order_relaxed);
            }
        };

        std::thread c1(controlWorker, 0);
        std::thread c2(controlWorker, 3);
        c1.join();
        c2.join();
        const auto waitDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (audioBlocks.load(std::memory_order_relaxed) < 101u
               && !failure.load(std::memory_order_acquire)
               && std::chrono::steady_clock::now() < waitDeadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        stop.store(true, std::memory_order_release);
        audioThread.join();

        require(!failure.load(), "concurrency stress test observed invalid audio or telemetry");
        require(audioBlocks.load() > 100u, "audio thread processed too few blocks");

        // Verify post-stress state restoration & malformed state safety
        const unsigned char garbage[] = { 0x00, 0xFF, 0x13, 0x37, 0xAB };
        proc.setStateInformation(garbage, sizeof(garbage));
        proc.setStateInformation(snapshots[2].getData(), static_cast<int>(snapshots[2].getSize()));
        requireNear(getParameterValue(proc, "quality"), 2.0f, 0.0, "post-stress state restore failed");

        // M4.1E: Verify concurrent global Quality/Bypass automation during A/B switching is never clobbered
        {
            Pico2VibeAudioProcessor abProc;
            abProc.prepareToPlay(48000.0, 128);
            setParameter(abProc, "depth", 0.25f);
            abProc.selectComparisonSlot(1);
            setParameter(abProc, "depth", 0.75f);
            setParameter(abProc, "quality", 0.0f);
            setParameter(abProc, "bypass", 0.0f);

            std::atomic<bool> abStop { false };
            std::atomic<bool> abFail { false };
            std::thread autoThread([&]() {
                for (int k = 0; k < 200; ++k) {
                    setParameter(abProc, "quality", 2.0f);
                    setParameter(abProc, "bypass", 1.0f);
                    if (k == 50) std::this_thread::yield();
                }
                abStop.store(true, std::memory_order_release);
            });
            for (int k = 0; k < 200; ++k) {
                abProc.selectComparisonSlot(k % 2);
                juce::AudioBuffer<float> buf(2, 128);
                buf.clear();
                juce::MidiBuffer midi;
                abProc.processBlock(buf, midi);
                for (int ch = 0; ch < 2; ++ch) {
                    for (int i = 0; i < 128; ++i) {
                        if (!std::isfinite(buf.getSample(ch, i))) {
                            abFail.store(true, std::memory_order_release);
                        }
                    }
                }
            }
            autoThread.join();
            require(!abFail.load(), "A/B + global automation produced non-finite audio");
            requireNear(getParameterValue(abProc, "quality"), 2.0f, 0.0,
                        "A/B slot switch overwrote live global Quality automation");
            requireNear(getParameterValue(abProc, "bypass"), 1.0f, 0.0,
                        "A/B slot switch overwrote live global Bypass automation");
        }

        std::cout << "state_restore_stress_test passed: audio_blocks=" << audioBlocks.load()
                  << " control_ops=" << controlOps.load() << "\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "state_restore_stress_test failed: " << e.what() << "\n";
        return 1;
    }
}
