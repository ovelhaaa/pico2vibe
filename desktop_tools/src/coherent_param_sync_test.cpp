#include "../../plugin/juce/RuntimeSync.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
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

        auto writeRawMusical = [&](const AudioParamSnapshot& s) {
            rawAtomics[0].store(static_cast<float>(s.voicing), std::memory_order_relaxed);
            rawAtomics[3].store(s.phaseLock ? 1.0f : 0.0f, std::memory_order_relaxed);
            for (std::size_t i = 0; i < kVibeParamCount; ++i) {
                rawAtomics[4 + i].store(s.vibeParams[i], std::memory_order_relaxed);
            }
        };

        auto writeRawAll = [&](const AudioParamSnapshot& s) {
            rawAtomics[1].store(static_cast<float>(s.quality), std::memory_order_relaxed);
            rawAtomics[2].store(s.bypass ? 1.0f : 0.0f, std::memory_order_relaxed);
            writeRawMusical(s);
        };

        const AudioParamSnapshot initSnap = makePatternSnap(kPatterns[0]);
        writeRawAll(initSnap);
        sync.initialize(initSnap);

        std::atomic<bool> stop { false };
        std::atomic<uint64_t> consumerReads { 0 };
        std::atomic<uint64_t> producerWrites { 0 };
        std::atomic<uint64_t> observerChecks { 0 };
        std::atomic<bool> errorDetected { false };

        auto validateSnap = [&](const AudioParamSnapshot& s) -> bool {
            if (s.quality < 0 || s.quality > 2) return false;
            for (const auto& pat : kPatterns) {
                if (s.voicing == pat.voicing && s.phaseLock == pat.phaseLock) {
                    bool allMatch = true;
                    for (std::size_t i = 0; i < kVibeParamCount; ++i) {
                        const float expected = pat.baseVal + static_cast<float>(i) * 0.01f;
                        if (std::abs(s.vibeParams[i] - expected) > 1.0e-6f) {
                            allMatch = false;
                            break;
                        }
                    }
                    if (allMatch) return true;
                }
            }
            return false;
        };

        // 1. Stress test: multiple serialized producers (preset, A/B, full state replace, nested batches)
        //    + concurrent global quality/bypass automation + continuous audio-thread consumer
        //    + concurrent publishedCount() observer.
        std::thread consumer([&]() {
            while (!stop.load(std::memory_order_acquire)) {
                auto snap = sync.readCoherent([&](AudioParamSnapshot& out) noexcept {
                    out.voicing = static_cast<int>(rawAtomics[0].load(std::memory_order_relaxed) + 0.5f);
                    out.quality = static_cast<int>(rawAtomics[1].load(std::memory_order_relaxed) + 0.5f);
                    out.bypass = rawAtomics[2].load(std::memory_order_relaxed) >= 0.5f;
                    out.phaseLock = rawAtomics[3].load(std::memory_order_relaxed) >= 0.5f;
                    for (std::size_t i = 0; i < kVibeParamCount; ++i) {
                        out.vibeParams[i] = rawAtomics[4 + i].load(std::memory_order_relaxed);
                    }
                });
                if (snap.preserveLiveGlobals) {
                    snap.quality = static_cast<int>(rawAtomics[1].load(std::memory_order_relaxed) + 0.5f);
                    snap.bypass = rawAtomics[2].load(std::memory_order_relaxed) >= 0.5f;
                }
                if (!validateSnap(snap)) {
                    errorDetected.store(true, std::memory_order_release);
                    break;
                }
                consumerReads.fetch_add(1u, std::memory_order_relaxed);
            }
        });

        std::thread observer([&]() {
            uint64_t lastCount = 0;
            while (!stop.load(std::memory_order_acquire)) {
                const uint64_t cur = sync.publishedCount();
                if (cur < lastCount) {
                    errorDetected.store(true, std::memory_order_release);
                    break;
                }
                lastCount = cur;
                observerChecks.fetch_add(1u, std::memory_order_relaxed);
            }
        });

        std::thread globalAutomator([&]() {
            for (int i = 0; i < 60000; ++i) {
                if (errorDetected.load(std::memory_order_acquire) || stop.load(std::memory_order_acquire)) break;
                rawAtomics[1].store(static_cast<float>(i % 3), std::memory_order_relaxed);
                rawAtomics[2].store((i % 2) != 0 ? 1.0f : 0.0f, std::memory_order_relaxed);
            }
        });

        auto producerFn = [&](int offset) {
            for (int iter = 0; iter < 50000; ++iter) {
                if (errorDetected.load(std::memory_order_acquire)) break;
                const auto& pat = kPatterns[(iter + offset) % 4];
                auto targetSnap = makePatternSnap(pat);
                const int op = (iter + offset) % 4;
                {
                    std::lock_guard<std::mutex> guard(stateLock);
                    if (op == 0 || op == 1) {
                        // Rapid preset or A/B publication (preserveLiveGlobals = true; never clobbers globals)
                        targetSnap.preserveLiveGlobals = true;
                        CoherentParamSync::ScopedBatchPublish batch(sync, targetSnap);
                        for (std::size_t i = 0; i < kVibeParamCount; ++i) {
                            rawAtomics[4 + i].store(-999.0f, std::memory_order_relaxed);
                        }
                        writeRawMusical(targetSnap);
                    } else if (op == 2) {
                        // Rapid full state replacement
                        targetSnap.preserveLiveGlobals = false;
                        CoherentParamSync::ScopedBatchPublish batch(sync, targetSnap);
                        for (std::size_t i = 0; i < kVibeParamCount; ++i) {
                            rawAtomics[4 + i].store(-999.0f, std::memory_order_relaxed);
                        }
                        writeRawAll(targetSnap);
                    } else {
                        // Nested / reentrant publication inside stateLock
                        const auto& nestedPat = kPatterns[(iter + offset + 1) % 4];
                        auto nestedSnap = makePatternSnap(nestedPat);
                        nestedSnap.preserveLiveGlobals = true;
                        CoherentParamSync::ScopedBatchPublish outer(sync, targetSnap);
                        for (std::size_t i = 0; i < kVibeParamCount; ++i) {
                            rawAtomics[4 + i].store(-999.0f, std::memory_order_relaxed);
                        }
                        {
                            CoherentParamSync::ScopedBatchPublish inner(sync, nestedSnap);
                            if ((sync.currentBatchEpoch() & 1u) == 0u) {
                                errorDetected.store(true, std::memory_order_release);
                            }
                            writeRawMusical(nestedSnap);
                        }
                        if ((sync.currentBatchEpoch() & 1u) == 0u) {
                            errorDetected.store(true, std::memory_order_release);
                        }
                    }
                }
                producerWrites.fetch_add(1u, std::memory_order_relaxed);
            }
        };

        std::thread p1(producerFn, 0);
        std::thread p2(producerFn, 1);
        std::thread p3(producerFn, 2);
        p1.join();
        p2.join();
        p3.join();
        stop.store(true, std::memory_order_release);
        globalAutomator.join();
        observer.join();
        consumer.join();

        if (errorDetected.load(std::memory_order_acquire)) {
            throw std::runtime_error("Consumer or observer detected torn snapshot or epoch parity violation");
        }

        // 2. Deterministic verification of nested batch epoch parity and live global overlay
        {
            AudioParamSnapshot s1 = makePatternSnap(kPatterns[1]);
            s1.preserveLiveGlobals = true;
            AudioParamSnapshot s2 = makePatternSnap(kPatterns[2]);
            s2.preserveLiveGlobals = true;

            const uint64_t e0 = sync.currentBatchEpoch();
            if ((e0 & 1u) != 0u) throw std::runtime_error("epoch not even at idle");
            sync.beginBatchPublish(s1);
            const uint64_t e1 = sync.currentBatchEpoch();
            if ((e1 & 1u) == 0u) throw std::runtime_error("epoch not odd at depth 1");
            sync.beginBatchPublish(s2);
            const uint64_t e2 = sync.currentBatchEpoch();
            if ((e2 & 1u) == 0u || e2 == e1) throw std::runtime_error("nested batch did not preserve odd parity and advance epoch");
            sync.endBatchPublish();
            const uint64_t e3 = sync.currentBatchEpoch();
            if ((e3 & 1u) == 0u) throw std::runtime_error("inner endBatchPublish prematurely cleared odd parity");
            const auto midObs = sync.readCoherent([&](AudioParamSnapshot& out) noexcept { out = initSnap; });
            if (!midObs.preserveLiveGlobals || midObs.voicing != kPatterns[2].voicing) {
                throw std::runtime_error("nested batch failed to expose latest nested snapshot");
            }
            sync.endBatchPublish();
            const uint64_t e4 = sync.currentBatchEpoch();
            if ((e4 & 1u) != 0u) throw std::runtime_error("outer endBatchPublish did not restore even parity");
        }

        std::cout << "coherent_param_sync_test passed: producer_batches=" << producerWrites.load()
                  << " consumer_reads=" << consumerReads.load()
                  << " observer_checks=" << observerChecks.load() << "\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "coherent_param_sync_test failed: " << e.what() << "\n";
        return 1;
    }
}
