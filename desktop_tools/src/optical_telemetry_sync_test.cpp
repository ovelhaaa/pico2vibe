#include "../../plugin/juce/OpticalTelemetry.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

using pico2vibe::runtime::OpticalTelemetryChannel;
using pico2vibe::runtime::OpticalTelemetrySnapshot;

void require(bool cond, const std::string& msg) {
    if (!cond) {
        throw std::runtime_error(msg);
    }
}

void requireNear(float actual, float expected, float tol, const std::string& msg) {
    if (!std::isfinite(actual) || std::fabs(actual - expected) > tol) {
        throw std::runtime_error(msg + " actual=" + std::to_string(actual)
                                 + " expected=" + std::to_string(expected));
    }
}

OpticalTelemetrySnapshot makeSentinel() {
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

bool exactEq(const OpticalTelemetrySnapshot& a, const OpticalTelemetrySnapshot& b) {
    return a.lampBrightness == b.lampBrightness
        && a.rightLampBrightness == b.rightLampBrightness
        && a.lampDrive == b.lampDrive
        && a.rightLampDrive == b.rightLampDrive
        && a.lfoPhase == b.lfoPhase
        && a.rightLfoPhase == b.rightLfoPhase
        && a.ldrResistanceOhms == b.ldrResistanceOhms
        && a.ldrConductance == b.ldrConductance
        && a.sampleRateHz == b.sampleRateHz
        && a.bypassed == b.bypassed
        && a.tempoSynced == b.tempoSynced
        && a.phaseLocked == b.phaseLocked
        && a.publicationCount == b.publicationCount;
}

OpticalTelemetrySnapshot makeSynthetic(uint32_t k, std::array<float, 4>& outMaxOhms, float (&outRes)[4]) {
    const uint32_t epoch = k >> 6u;
    const float maxBase = 1200000.0f + static_cast<float>((epoch % 5u) * 350000u);
    for (std::size_t i = 0; i < 4u; ++i) {
        outMaxOhms[i] = maxBase + static_cast<float>(i) * 180000.0f;
    }

    OpticalTelemetrySnapshot exp {};
    exp.lampBrightness = static_cast<float>(k % 1009u) / 1009.0f;
    exp.rightLampBrightness = static_cast<float>((k * 7u + 13u) % 1013u) / 1013.0f;
    exp.lampDrive = static_cast<float>((k * 11u + 29u) % 1019u) / 1019.0f;
    exp.rightLampDrive = static_cast<float>((k * 17u + 41u) % 1021u) / 1021.0f;
    exp.lfoPhase = static_cast<float>(k % 997u) / 997.0f;
    exp.rightLfoPhase = static_cast<float>((k + 498u) % 997u) / 997.0f;
    exp.sampleRateHz = 44100.0f + static_cast<float>(k);
    for (std::size_t i = 0; i < 4u; ++i) {
        const float frac = 0.08f + 0.85f * static_cast<float>((k + i * 37u) % 101u) / 100.0f;
        outRes[i] = outMaxOhms[i] * frac;
        exp.ldrResistanceOhms[i] = outRes[i];
        exp.ldrConductance[i] = OpticalTelemetryChannel::resistanceToNormalizedConductance(
            outRes[i], outMaxOhms[i], i);
    }
    exp.bypassed = (k & 1u) != 0u;
    exp.tempoSynced = (k & 2u) != 0u;
    exp.phaseLocked = (k & 4u) != 0u;
    exp.publicationCount = k;
    return exp;
}

void verifySynthetic(const OpticalTelemetrySnapshot& snap, uint32_t k) {
    std::array<float, 4> mo {};
    float r[4] {};
    const auto exp = makeSynthetic(k, mo, r);
    requireNear(snap.lampBrightness, exp.lampBrightness, 1.0e-6f, "lampBrightness");
    requireNear(snap.rightLampBrightness, exp.rightLampBrightness, 1.0e-6f, "rightLampBrightness");
    requireNear(snap.lampDrive, exp.lampDrive, 1.0e-6f, "lampDrive");
    requireNear(snap.rightLampDrive, exp.rightLampDrive, 1.0e-6f, "rightLampDrive");
    requireNear(snap.lfoPhase, exp.lfoPhase, 1.0e-6f, "lfoPhase");
    requireNear(snap.rightLfoPhase, exp.rightLfoPhase, 1.0e-6f, "rightLfoPhase");
    requireNear(snap.sampleRateHz, exp.sampleRateHz, 1.0e-3f, "sampleRateHz");
    for (std::size_t i = 0; i < 4u; ++i) {
        requireNear(snap.ldrResistanceOhms[i], exp.ldrResistanceOhms[i], 1.0e-1f, "ldrResistanceOhms");
        requireNear(snap.ldrConductance[i], exp.ldrConductance[i], 1.0e-5f, "ldrConductance");
    }
    require(snap.bypassed == exp.bypassed, "bypassed");
    require(snap.tempoSynced == exp.tempoSynced, "tempoSynced");
    require(snap.phaseLocked == exp.phaseLocked, "phaseLocked");
    require(snap.publicationCount == exp.publicationCount, "publicationCount");
}

}  // namespace

int main() {
    try {
        OpticalTelemetryChannel ch;
        const float dark[4] { 2790000.0f, 2590000.0f, 3320000.0f, 4160000.0f };
        ch.initializeDark(48000.0f, dark, false, false);
        const auto sentinel = makeSentinel();

        // 1. Deterministic odd-sequence and invalid maxAttempts checks.
        {
            auto dst = sentinel;
            require(!ch.tryRead(dst, 0) && exactEq(dst, sentinel), "maxAttempts=0 mutated destination");
            OpticalTelemetryChannel::ScopedWriteTransactionForTesting tx(ch);
            require(!ch.tryRead(dst) && exactEq(dst, sentinel), "odd sequence mutated destination");
        }

        // 2. Deterministic s1 != s2 retry exhaustion.
        {
            uint32_t nextK = 10u;
            auto dst = sentinel;
            const bool ok = ch.tryReadWithMidReadHookForTesting(
                dst,
                [&](int, uint32_t) noexcept {
                    std::array<float, 4> mo {};
                    float r[4] {};
                    const auto s = makeSynthetic(nextK++, mo, r);
                    float ma[4] { mo[0], mo[1], mo[2], mo[3] };
                    ch.publishWithCellMaxOhms(
                        s.lampBrightness, s.rightLampBrightness,
                        s.lampDrive, s.rightLampDrive,
                        s.lfoPhase, s.rightLfoPhase,
                        r, ma, s.sampleRateHz,
                        s.bypassed, s.tempoSynced, s.phaseLocked);
                },
                OpticalTelemetryChannel::kDefaultMaxReadAttempts);
            require(!ok && exactEq(dst, sentinel), "mid-read exhaustion failed or mutated destination");
        }

        // 3. Reinitialize cleanly and run 4-reader SPMC concurrency stress (including publishWithCellMaxOhms).
        constexpr uint32_t kNumPublications = 200000u;
        ch.initializeDark(48000.0f, dark, false, false);

        std::atomic<bool> stop { false };
        std::atomic<bool> error { false };
        std::atomic<uint64_t> coherentReads { 0u };
        std::atomic<uint64_t> failedReads { 0u };

        auto readerFn = [&]() {
            const auto localSentinel = makeSentinel();
            OpticalTelemetrySnapshot lastValid {};
            bool hasLastValid = false;
            while (!stop.load(std::memory_order_acquire)) {
                auto candidate = localSentinel;
                if (!ch.tryRead(candidate)) {
                    if (!exactEq(candidate, localSentinel)) {
                        error.store(true, std::memory_order_release);
                        break;
                    }
                    failedReads.fetch_add(1u, std::memory_order_relaxed);
                    continue;
                }
                if (hasLastValid && candidate.publicationCount < lastValid.publicationCount) {
                    error.store(true, std::memory_order_release);
                    break;
                }
                if (candidate.publicationCount == 0u) {
                    if (candidate.lampBrightness != 0.0f || std::fabs(candidate.sampleRateHz - 48000.0f) > 1.0f) {
                        error.store(true, std::memory_order_release);
                        break;
                    }
                } else {
                    try {
                        verifySynthetic(candidate, candidate.publicationCount);
                    } catch (...) {
                        error.store(true, std::memory_order_release);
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
            std::array<float, 4> mo {};
            float r[4] {};
            const auto s = makeSynthetic(k, mo, r);
            if (k == 1u || (k & 63u) == 0u) {
                float ma[4] { mo[0], mo[1], mo[2], mo[3] };
                ch.publishWithCellMaxOhms(
                    s.lampBrightness, s.rightLampBrightness,
                    s.lampDrive, s.rightLampDrive,
                    s.lfoPhase, s.rightLfoPhase,
                    r, ma, s.sampleRateHz,
                    s.bypassed, s.tempoSynced, s.phaseLocked);
            } else {
                ch.publish(
                    s.lampBrightness, s.rightLampBrightness,
                    s.lampDrive, s.rightLampDrive,
                    s.lfoPhase, s.rightLfoPhase,
                    r, s.sampleRateHz,
                    s.bypassed, s.tempoSynced, s.phaseLocked);
            }
        }

        stop.store(true, std::memory_order_release);
        for (auto& t : readers) {
            t.join();
        }

        require(!error.load(std::memory_order_acquire), "concurrent reader observed incoherent snapshot");
        require(coherentReads.load(std::memory_order_relaxed) > 1000u, "too few coherent reads");

        OpticalTelemetrySnapshot finalSnap {};
        require(ch.tryRead(finalSnap), "final tryRead failed");
        require(finalSnap.publicationCount == kNumPublications, "final publicationCount mismatch");
        verifySynthetic(finalSnap, kNumPublications);

        std::cout << "optical_telemetry_sync_test passed: publications=" << kNumPublications
                  << " coherent_reads=" << coherentReads.load()
                  << " contention_failures=" << failedReads.load() << "\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "optical_telemetry_sync_test failed: " << e.what() << "\n";
        return 1;
    }
}
