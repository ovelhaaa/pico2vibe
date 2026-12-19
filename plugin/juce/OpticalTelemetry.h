#pragma once

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace pico2vibe::runtime {

// Strictly observational optical telemetry snapshot exported from the audio
// thread to the message thread (and prepared for UI-4 Optical Lab).
//
// Primary visual brightness comes directly from the frozen M5.2 B_REFIT
// OpticalModel::frame().brightness (lane 0, reference_lamp) in [0.0f, 1.0f].
// Secondary fields (right lane, drive, phase, and raw/normalized DAFx-19 LDR
// cell states) are exposed without altering DSP evolution or audio output.
struct OpticalTelemetrySnapshot {
    float lampBrightness = 0.0f;
    float rightLampBrightness = 0.0f;
    float lampDrive = 0.0f;
    float rightLampDrive = 0.0f;
    float lfoPhase = 0.0f;
    float rightLfoPhase = 0.0f;
    std::array<float, 4> ldrResistanceOhms { 2790000.0f, 2590000.0f, 3320000.0f, 4160000.0f };
    std::array<float, 4> ldrConductance { 0.0f, 0.0f, 0.0f, 0.0f };
    float sampleRateHz = 44100.0f;
    bool bypassed = false;
    bool tempoSynced = false;
    bool phaseLocked = false;
    uint32_t publicationCount = 0u;
};

// C++17 data-race-free single-producer, multi-consumer (SPMC) atomic seqlock.
//
// Real-time guarantees:
// - Every shared payload field is std::atomic<float> or std::atomic<uint32_t>
//   (verified always lock-free at compile time), avoiding undefined behavior
//   from tearing non-atomic fields under concurrent reads.
// - publish() is strictly wait-free, O(1), zero allocations, zero locks,
//   zero loops, and performs zero log()/division operations.
// - Log-normalized LDR conductance is computed exclusively on the reader side.
class alignas(64) OpticalTelemetryChannel {
public:
    static_assert(std::atomic<float>::is_always_lock_free,
                  "OpticalTelemetryChannel requires lock-free std::atomic<float>");
    static_assert(std::atomic<uint32_t>::is_always_lock_free,
                  "OpticalTelemetryChannel requires lock-free std::atomic<uint32_t>");

    // DAFx-19 Table 1 nominal cell resistance bounds (Ohms).
    static constexpr std::array<float, 4> kDafxMinOhms { 12700.0f, 6860.0f, 7690.0f, 6220.0f };
    static constexpr std::array<float, 4> kDafxMaxOhms { 2790000.0f, 2590000.0f, 3320000.0f, 4160000.0f };

    static float sanitizeUnit(float value) noexcept {
        if (!std::isfinite(value)) {
            return 0.0f;
        }
        return value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value);
    }

    static float sanitizePhase(float value) noexcept {
        if (!std::isfinite(value)) {
            return 0.0f;
        }
        float wrapped = value - std::floor(value);
        if (wrapped < 0.0f || wrapped >= 1.0f) {
            return 0.0f;
        }
        return wrapped;
    }

    static float sanitizeSampleRate(float srHz) noexcept {
        if (!std::isfinite(srHz) || srHz <= 0.0f) {
            return 44100.0f;
        }
        return srHz;
    }

    static float sanitizeResistance(float rOhms, std::size_t cell) noexcept {
        const std::size_t idx = cell < 4u ? cell : 3u;
        if (!std::isfinite(rOhms) || rOhms <= 0.0f) {
            return kDafxMaxOhms[idx];
        }
        return rOhms;
    }

    // Reader-side log-normalized conductance mapping:
    //   0.0 -> dark cell resistance (actualMaxOhms captured post-prepare/reset)
    //   1.0 -> bright saturation across the DAFx-19 log span log(max / min)
    static float resistanceToNormalizedConductance(float rOhms, float maxOhms, std::size_t cell) noexcept {
        const std::size_t idx = cell < 4u ? cell : 3u;
        const float safeR = sanitizeResistance(rOhms, idx);
        const float safeMax = sanitizeResistance(maxOhms, idx);
        const float ratio = safeMax / safeR;
        if (!std::isfinite(ratio) || ratio <= 1.0f) {
            return 0.0f;
        }
        // Precomputed log(kDafxMaxOhms[i] / kDafxMinOhms[i]) constants.
        static constexpr std::array<float, 4> kInvLogSpan {
            1.0f / 5.3922293842f,  // ln(2790000 / 12700)
            1.0f / 5.9337010703f,  // ln(2590000 / 6860)
            1.0f / 6.0677997101f,  // ln(3320000 / 7690)
            1.0f / 6.5055068186f   // ln(4160000 / 6220)
        };
        const float normalized = std::log(ratio) * kInvLogSpan[idx];
        return sanitizeUnit(normalized);
    }

    void configureCellMaxOhms(const float (&maxOhms)[4]) noexcept {
        for (std::size_t i = 0; i < 4u; ++i) {
            cellMaxOhms[i].store(sanitizeResistance(maxOhms[i], i), std::memory_order_relaxed);
        }
    }

    // Called during processor construction (before concurrent access begins).
    void initializeDark(float srHz,
                        const float (&darkResistanceOhms)[4],
                        bool isBypassed,
                        bool isTempoSynced) noexcept {
        sequence.store(0u, std::memory_order_relaxed);
        configureCellMaxOhms(darkResistanceOhms);
        lampBrightness.store(0.0f, std::memory_order_relaxed);
        rightLampBrightness.store(0.0f, std::memory_order_relaxed);
        lampDrive.store(0.0f, std::memory_order_relaxed);
        rightLampDrive.store(0.0f, std::memory_order_relaxed);
        lfoPhase.store(0.0f, std::memory_order_relaxed);
        rightLfoPhase.store(0.0f, std::memory_order_relaxed);
        sampleRateHz.store(sanitizeSampleRate(srHz), std::memory_order_relaxed);
        for (std::size_t i = 0; i < 4u; ++i) {
            ldrResistanceOhms[i].store(sanitizeResistance(darkResistanceOhms[i], i), std::memory_order_relaxed);
        }
        flags.store(packFlags(isBypassed, isTempoSynced, false), std::memory_order_relaxed);
    }

    // Wait-free single-producer publish (called at end of processBlock / prepareToPlay).
    void publish(float leftBrightness,
                 float rightBrightness,
                 float leftDrive,
                 float rightDrive,
                 float leftPhase,
                 float rightPhase,
                 const float (&ldrResOhms)[4],
                 float srHz,
                 bool isBypassed,
                 bool isTempoSynced,
                 bool isPhaseLocked) noexcept {
        const uint32_t seq = sequence.load(std::memory_order_relaxed);
        sequence.store(seq + 1u, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);

        lampBrightness.store(sanitizeUnit(leftBrightness), std::memory_order_relaxed);
        rightLampBrightness.store(sanitizeUnit(rightBrightness), std::memory_order_relaxed);
        lampDrive.store(sanitizeUnit(leftDrive), std::memory_order_relaxed);
        rightLampDrive.store(sanitizeUnit(rightDrive), std::memory_order_relaxed);
        lfoPhase.store(sanitizePhase(leftPhase), std::memory_order_relaxed);
        rightLfoPhase.store(sanitizePhase(rightPhase), std::memory_order_relaxed);
        sampleRateHz.store(sanitizeSampleRate(srHz), std::memory_order_relaxed);
        for (std::size_t i = 0; i < 4u; ++i) {
            ldrResistanceOhms[i].store(sanitizeResistance(ldrResOhms[i], i), std::memory_order_relaxed);
        }
        flags.store(packFlags(isBypassed, isTempoSynced, isPhaseLocked), std::memory_order_relaxed);

        sequence.store(seq + 2u, std::memory_order_release);
    }

    // Bounded lock-free reader returning a coherent snapshot with normalized LDR conductances.
    OpticalTelemetrySnapshot read() const noexcept {
        constexpr int kMaxAttempts = 16;
        OpticalTelemetrySnapshot snap {};
        uint32_t packedFlags = 0u;
        uint32_t stableSeq = 0u;
        std::array<float, 4> maxOhms = kDafxMaxOhms;

        for (int attempt = 0; attempt < kMaxAttempts; ++attempt) {
            const uint32_t s1 = sequence.load(std::memory_order_acquire);
            if ((s1 & 1u) != 0u) {
                continue;
            }

            snap.lampBrightness = lampBrightness.load(std::memory_order_relaxed);
            snap.rightLampBrightness = rightLampBrightness.load(std::memory_order_relaxed);
            snap.lampDrive = lampDrive.load(std::memory_order_relaxed);
            snap.rightLampDrive = rightLampDrive.load(std::memory_order_relaxed);
            snap.lfoPhase = lfoPhase.load(std::memory_order_relaxed);
            snap.rightLfoPhase = rightLfoPhase.load(std::memory_order_relaxed);
            snap.sampleRateHz = sampleRateHz.load(std::memory_order_relaxed);
            for (std::size_t i = 0; i < 4u; ++i) {
                snap.ldrResistanceOhms[i] = ldrResistanceOhms[i].load(std::memory_order_relaxed);
                maxOhms[i] = cellMaxOhms[i].load(std::memory_order_relaxed);
            }
            packedFlags = flags.load(std::memory_order_relaxed);

            std::atomic_thread_fence(std::memory_order_acquire);
            const uint32_t s2 = sequence.load(std::memory_order_relaxed);
            stableSeq = s2;
            if (s1 == s2) {
                break;
            }
        }

        // Re-sanitize on read as defense-in-depth if contention exhausted kMaxAttempts.
        snap.lampBrightness = sanitizeUnit(snap.lampBrightness);
        snap.rightLampBrightness = sanitizeUnit(snap.rightLampBrightness);
        snap.lampDrive = sanitizeUnit(snap.lampDrive);
        snap.rightLampDrive = sanitizeUnit(snap.rightLampDrive);
        snap.lfoPhase = sanitizePhase(snap.lfoPhase);
        snap.rightLfoPhase = sanitizePhase(snap.rightLfoPhase);
        snap.sampleRateHz = sanitizeSampleRate(snap.sampleRateHz);
        for (std::size_t i = 0; i < 4u; ++i) {
            snap.ldrResistanceOhms[i] = sanitizeResistance(snap.ldrResistanceOhms[i], i);
            snap.ldrConductance[i] = resistanceToNormalizedConductance(
                snap.ldrResistanceOhms[i], maxOhms[i], i);
        }
        snap.bypassed = (packedFlags & kFlagBypassed) != 0u;
        snap.tempoSynced = (packedFlags & kFlagTempoSynced) != 0u;
        snap.phaseLocked = (packedFlags & kFlagPhaseLocked) != 0u;
        snap.publicationCount = stableSeq >> 1u;
        return snap;
    }

    float readLampBrightness() const noexcept {
        return sanitizeUnit(lampBrightness.load(std::memory_order_relaxed));
    }

private:
    static constexpr uint32_t kFlagBypassed = 1u << 0u;
    static constexpr uint32_t kFlagTempoSynced = 1u << 1u;
    static constexpr uint32_t kFlagPhaseLocked = 1u << 2u;

    static constexpr uint32_t packFlags(bool isBypassed, bool isTempoSynced, bool isPhaseLocked) noexcept {
        return (isBypassed ? kFlagBypassed : 0u)
             | (isTempoSynced ? kFlagTempoSynced : 0u)
             | (isPhaseLocked ? kFlagPhaseLocked : 0u);
    }

    std::atomic<uint32_t> sequence { 0u };
    std::atomic<float> lampBrightness { 0.0f };
    std::atomic<float> rightLampBrightness { 0.0f };
    std::atomic<float> lampDrive { 0.0f };
    std::atomic<float> rightLampDrive { 0.0f };
    std::atomic<float> lfoPhase { 0.0f };
    std::atomic<float> rightLfoPhase { 0.0f };
    std::atomic<float> sampleRateHz { 44100.0f };
    std::array<std::atomic<float>, 4> ldrResistanceOhms {
        2790000.0f, 2590000.0f, 3320000.0f, 4160000.0f
    };
    std::array<std::atomic<float>, 4> cellMaxOhms {
        2790000.0f, 2590000.0f, 3320000.0f, 4160000.0f
    };
    std::atomic<uint32_t> flags { 0u };
};

}  // namespace pico2vibe::runtime
