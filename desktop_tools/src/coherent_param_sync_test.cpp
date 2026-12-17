#include "../../plugin/juce/RuntimeSync.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {

using pico2vibe::runtime::AudioParamSnapshot;
using pico2vibe::runtime::CoherentParamSync;
using pico2vibe::runtime::kVibeParamCount;

struct PresetPattern {
    int voicing;
    int quality;
    bool bypass;
    bool phaseLock;
    float baseVal;
};

constexpr PresetPattern kPatterns[] = {
    { 0, 1, false, true, 0.125f },
    { 5, 2, false, false, 0.375f },
    { 11, 0, true, true, 0.625f },
    { 15, 2, false, true, 0.875f },
};

}  // namespace

int main() {
    try {
        std::array<std::atomic<float>, kVibeParamCount + 4> rawAtomics {};
        CoherentParamSync sync;
        std::mutex stateLock;

        auto makePatternSnap = [](const PresetPattern& pat) {
            AudioParamSnapshot s {};
            s.voicing = pat.voicing;
            s.quality = pat.quality;
            s.bypass = pat.bypass;
            s.phaseLock = pat.phaseLock;
            for (std::size_t i = 0; i < kVibeParamCount; ++i) {
                s.vibeParams[i] = pat.baseVal + static_cast<float>(i) * 0.01f;
            }
            return s;
        };

        auto writeRawAtomics = [&](const AudioParamSnapshot& s) {
            rawAtomics[0].store(static_cast<float>(s.voicing), std::memory_order_relaxed);
            rawAtomics[1].store(static_cast<float>(s.quality), std::memory_order_relaxed);
            rawAtomics[2].store(s.bypass ? 1.0f : 0.0f, std::memory_order_relaxed);
            rawAtomics[3].store(s.phaseLock ? 1.0f : 0.0f, std::memory_order_relaxed);
            for (std::size_t i = 0; i < kVibeParamCount; ++i) {
                rawAtomics[4 + i].store(s.vibeParams[i], std::memory_order_relaxed);
            }
        };

        const AudioParamSnapshot initSnap = makePatternSnap(kPatterns[0]);
        writeRawAtomics(initSnap);
        sync.initialize(initSnap);

        std::atomic<bool> stop { false };
        std::atomic<uint64_t> consumerReads { 0 };
        std::atomic<uint64_t> producerWrites { 0 };
        std::atomic<bool> errorDetected { false };

        auto validateSnap = [&](const AudioParamSnapshot& s) -> bool {
            for (const auto& pat : kPatterns) {
                if (s.voicing == pat.voicing && s.quality == pat.quality
                    && s.bypass == pat.bypass && s.phaseLock == pat.phaseLock) {
                    for (std::size_t i = 0; i < kVibeParamCount; ++i) {
                        const float expected = pat.baseVal + static_cast<float>(i) * 0.01f;
                        if (std::abs(s.vibeParams[i] - expected) > 1.0e-6f) {
                            return false;
                        }
                    }
                    return true;
                }
            }
            return false;
        };

        std::thread consumer([&]() {
            while (!stop.load(std::memory_order_acquire)) {
                const auto snap = sync.readCoherent([&](AudioParamSnapshot& out) noexcept {
                    out.voicing = static_cast<int>(rawAtomics[0].load(std::memory_order_relaxed) + 0.5f);
                    out.quality = static_cast<int>(rawAtomics[1].load(std::memory_order_relaxed) + 0.5f);
                    out.bypass = rawAtomics[2].load(std::memory_order_relaxed) >= 0.5f;
                    out.phaseLock = rawAtomics[3].load(std::memory_order_relaxed) >= 0.5f;
                    for (std::size_t i = 0; i < kVibeParamCount; ++i) {
                        out.vibeParams[i] = rawAtomics[4 + i].load(std::memory_order_relaxed);
                    }
                });
                if (!validateSnap(snap)) {
                    errorDetected.store(true, std::memory_order_release);
                    break;
                }
                consumerReads.fetch_add(1u, std::memory_order_relaxed);
            }
        });

        auto producerFn = [&](int offset) {
            for (int iter = 0; iter < 50000; ++iter) {
                if (errorDetected.load(std::memory_order_acquire)) break;
                const auto& pat = kPatterns[(iter + offset) % 4];
                const auto targetSnap = makePatternSnap(pat);
                {
                    std::lock_guard<std::mutex> guard(stateLock);
                    sync.beginBatchPublish(targetSnap);
                    // Simulate torn intermediate writes (defaults/sentinels) inside batch
                    for (std::size_t i = 0; i < kVibeParamCount; ++i) {
                        rawAtomics[4 + i].store(-999.0f, std::memory_order_relaxed);
                    }
                    writeRawAtomics(targetSnap);
                    sync.endBatchPublish();
                }
                producerWrites.fetch_add(1u, std::memory_order_relaxed);
            }
        };

        std::thread p1(producerFn, 0);
        std::thread p2(producerFn, 2);
        p1.join();
        p2.join();
        stop.store(true, std::memory_order_release);
        consumer.join();

        if (errorDetected.load(std::memory_order_acquire)) {
            throw std::runtime_error("Consumer observed torn intermediate snapshot during concurrent batch publish");
        }

        // Verify preserveLiveGlobals flag survives batch publication coherently during active batch
        {
            AudioParamSnapshot liveGlobalsSnap = makePatternSnap(kPatterns[1]);
            liveGlobalsSnap.preserveLiveGlobals = true;
            sync.beginBatchPublish(liveGlobalsSnap);
            const auto observedMidBatch = sync.readCoherent([&](AudioParamSnapshot& out) noexcept {
                out = initSnap;
            });
            sync.endBatchPublish();
            if (!observedMidBatch.preserveLiveGlobals || observedMidBatch.voicing != kPatterns[1].voicing) {
                throw std::runtime_error("CoherentParamSync failed to preserve batch metadata while batchEpoch was odd");
            }
        }

        std::cout << "coherent_param_sync_test passed: producer_batches=" << producerWrites.load()
                  << " consumer_reads=" << consumerReads.load() << "\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "coherent_param_sync_test failed: " << e.what() << "\n";
        return 1;
    }
}
