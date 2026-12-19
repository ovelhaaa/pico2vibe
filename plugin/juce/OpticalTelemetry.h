#pragma once

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <type_traits>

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

static_assert(std::is_trivially_copyable_v<OpticalTelemetrySnapshot>,
              "OpticalTelemetrySnapshot must remain trivially copyable");

// C++17 data-race-free single-producer, multi-consumer (SPMC) atomic seqlock.
//
// Real-time & coherence guarantees:
// - Every shared payload field (including cellMaxOhms) is std::atomic<float> or
//   std::atomic<uint32_t> (verified always lock-free at compile time), avoiding
//   undefined behavior from tearing non-atomic fields under concurrent reads.
// - publish() and publishWithCellMaxOhms() are strictly wait-free, O(1), zero
//   allocations, zero locks, zero loops, and perform zero log()/division ops.
// - Single-writer contract: concurrent writers are NOT permitted. Lifecycle
//   transitions (e.g., prepareToPlay() -> processBlock()) must be serialized by
//   the host/processor. initializeDark() is strictly for pre-concurrent
//   construction; runtime resets must use publishWithCellMaxOhms().
// - tryRead() performs bounded lock-free attempts and returns true ONLY when a
//   temporally coherent snapshot across all fields (including cellMaxOhms) was
//   obtained. On failure it returns false and leaves destination untouched.
// - Log-normalized LDR conductance is computed exclusively on the reader side.
class alignas(64) OpticalTelemetryChannel {
public:
    static constexpr int kDefaultMaxReadAttempts = 16;

    static_assert(std::atomic<float>::is_always_lock_free,
                  "OpticalTelemetryChannel requires lock-free std::atomic<float>");
    static_assert(std::atomic<uint32_t>::is_always_lock_free,
                  "OpticalTelemetryChannel requires lock-free std::atomic<uint32_t>");

    // Diagnostic-only RAII helper for deterministically simulating an in-flight
    // writer (odd seqlock sequence) during contention tests.
    // Production publish() never references this type.
    class ScopedWriteTransactionForTesting {
    public:
        explicit ScopedWriteTransactionForTesting(OpticalTelemetryChannel& ch) noexcept
            : channel(ch), baseSeq(ch.sequence.load(std::memory_order_acquire)) {
            channel.sequence.store(baseSeq + 1u, std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_release);
        }

        ~ScopedWriteTransactionForTesting() noexcept {
            channel.sequence.store(baseSeq + 2u, std::memory_order_release);
        }

        ScopedWriteTransactionForTesting(const ScopedWriteTransactionForTesting&) = delete;
        ScopedWriteTransactionForTesting& operator=(const ScopedWriteTransactionForTesting&) = delete;
        ScopedWriteTransactionForTesting(ScopedWriteTransactionForTesting&&) = delete;
        ScopedWriteTransactionForTesting& operator=(ScopedWriteTransactionForTesting&&) = delete;

    private:
        OpticalTelemetryChannel& channel;
        uint32_t baseSeq = 0u;
    };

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

    // Called strictly during processor construction (before any concurrent access begins).
    // Runtime resets (e.g., prepareToPlay()) must use publishWithCellMaxOhms().
    void initializeDark(float srHz,
                        const float (&darkResistanceOhms)[4],
                        bool isBypassed,
                        bool isTempoSynced) noexcept {
        for (std::size_t i = 0; i < 4u; ++i) {
            const float safeDark = sanitizeResistance(darkResistanceOhms[i], i);
            cellMaxOhms[i].store(safeDark, std::memory_order_relaxed);
            ldrResistanceOhms[i].store(safeDark, std::memory_order_relaxed);
        }
        lampBrightness.store(0.0f, std::memory_order_relaxed);
        rightLampBrightness.store(0.0f, std::memory_order_relaxed);
        lampDrive.store(0.0f, std::memory_order_relaxed);
        rightLampDrive.store(0.0f, std::memory_order_relaxed);
        lfoPhase.store(0.0f, std::memory_order_relaxed);
        rightLfoPhase.store(0.0f, std::memory_order_relaxed);
        sampleRateHz.store(sanitizeSampleRate(srHz), std::memory_order_relaxed);
        flags.store(packFlags(isBypassed, isTempoSynced, false), std::memory_order_relaxed);
        sequence.store(0u, std::memory_order_release);
    }

    // Wait-free single-producer publish (fast path called at end of processBlock()).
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
        const uint32_t seq = sequence.load(std::memory_order_acquire);
        sequence.store(seq + 1u, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);

        storePayloadRelaxed(leftBrightness, rightBrightness,
                            leftDrive, rightDrive,
                            leftPhase, rightPhase,
                            ldrResOhms, srHz,
                            isBypassed, isTempoSynced, isPhaseLocked);

        sequence.store(seq + 2u, std::memory_order_release);
    }

    // Wait-free single-producer publish that also updates LDR dark-resistance bounds
    // (cellMaxOhms) inside the SAME seqlock write transaction (used in prepareToPlay()).
    void publishWithCellMaxOhms(float leftBrightness,
                                float rightBrightness,
                                float leftDrive,
                                float rightDrive,
                                float leftPhase,
                                float rightPhase,
                                const float (&ldrResOhms)[4],
                                const float (&maxOhms)[4],
                                float srHz,
                                bool isBypassed,
                                bool isTempoSynced,
                                bool isPhaseLocked) noexcept {
        const uint32_t seq = sequence.load(std::memory_order_acquire);
        sequence.store(seq + 1u, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);

        for (std::size_t i = 0; i < 4u; ++i) {
            cellMaxOhms[i].store(sanitizeResistance(maxOhms[i], i), std::memory_order_relaxed);
        }
        storePayloadRelaxed(leftBrightness, rightBrightness,
                            leftDrive, rightDrive,
                            leftPhase, rightPhase,
                            ldrResOhms, srHz,
                            isBypassed, isTempoSynced, isPhaseLocked);

        sequence.store(seq + 2u, std::memory_order_release);
    }

    // Bounded lock-free coherent reader (SPMC).
    // Returns true ONLY when a coherent snapshot spanning all payload fields and
    // cellMaxOhms from a single even publication was obtained.
    // Returns false if maxAttempts <= 0 or contention exhausts maxAttempts,
    // leaving destination completely unmodified.
    bool tryRead(OpticalTelemetrySnapshot& destination,
                 int maxAttempts = kDefaultMaxReadAttempts) const noexcept {
        return tryReadImpl(destination, maxAttempts, [](int, uint32_t) noexcept {});
    }

    // Diagnostic-only coherent reader allowing deterministic mid-read hook injection
    // (e.g., to exercise s1 != s2 retry exhaustion without sleeping in production).
    template <class MidReadHook>
    bool tryReadWithMidReadHookForTesting(OpticalTelemetrySnapshot& destination,
                                          MidReadHook&& hook,
                                          int maxAttempts = kDefaultMaxReadAttempts) const noexcept {
        return tryReadImpl(destination, maxAttempts, hook);
    }

    // Isolated wait-free atomic read of primary lamp brightness in [0.0f, 1.0f].
    // Intentionally NOT synchronized with other snapshot fields; callers requiring
    // cross-field coherence MUST use tryRead().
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

    void storePayloadRelaxed(float leftBrightness,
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
    }

    template <class MidReadHook>
    bool tryReadImpl(OpticalTelemetrySnapshot& destination,
                     int maxAttempts,
                     MidReadHook&& midReadHook) const noexcept {
        if (maxAttempts <= 0) {
            return false;
        }

        OpticalTelemetrySnapshot candidate {};
        std::array<float, 4> maxOhms = kDafxMaxOhms;
        uint32_t packedFlags = 0u;

        for (int attempt = 0; attempt < maxAttempts; ++attempt) {
            const uint32_t s1 = sequence.load(std::memory_order_acquire);
            if ((s1 & 1u) != 0u) {
                continue;
            }

            candidate.lampBrightness = lampBrightness.load(std::memory_order_relaxed);
            candidate.rightLampBrightness = rightLampBrightness.load(std::memory_order_relaxed);
            candidate.lampDrive = lampDrive.load(std::memory_order_relaxed);
            candidate.rightLampDrive = rightLampDrive.load(std::memory_order_relaxed);
            candidate.lfoPhase = lfoPhase.load(std::memory_order_relaxed);
            candidate.rightLfoPhase = rightLfoPhase.load(std::memory_order_relaxed);
            candidate.sampleRateHz = sampleRateHz.load(std::memory_order_relaxed);
            for (std::size_t i = 0; i < 4u; ++i) {
                candidate.ldrResistanceOhms[i] = ldrResistanceOhms[i].load(std::memory_order_relaxed);
                maxOhms[i] = cellMaxOhms[i].load(std::memory_order_relaxed);
            }
            packedFlags = flags.load(std::memory_order_relaxed);

            midReadHook(attempt, s1);

            std::atomic_thread_fence(std::memory_order_acquire);
            const uint32_t s2 = sequence.load(std::memory_order_relaxed);
            if (s1 == s2) {
                // Re-sanitize as defense-in-depth and derive conductances outside the audio thread.
                candidate.lampBrightness = sanitizeUnit(candidate.lampBrightness);
                candidate.rightLampBrightness = sanitizeUnit(candidate.rightLampBrightness);
                candidate.lampDrive = sanitizeUnit(candidate.lampDrive);
                candidate.rightLampDrive = sanitizeUnit(candidate.rightLampDrive);
                candidate.lfoPhase = sanitizePhase(candidate.lfoPhase);
                candidate.rightLfoPhase = sanitizePhase(candidate.rightLfoPhase);
                candidate.sampleRateHz = sanitizeSampleRate(candidate.sampleRateHz);
                for (std::size_t i = 0; i < 4u; ++i) {
                    candidate.ldrResistanceOhms[i] = sanitizeResistance(candidate.ldrResistanceOhms[i], i);
                    candidate.ldrConductance[i] = resistanceToNormalizedConductance(
                        candidate.ldrResistanceOhms[i], maxOhms[i], i);
                }
                candidate.bypassed = (packedFlags & kFlagBypassed) != 0u;
                candidate.tempoSynced = (packedFlags & kFlagTempoSynced) != 0u;
                candidate.phaseLocked = (packedFlags & kFlagPhaseLocked) != 0u;
                candidate.publicationCount = s1 >> 1u;
                destination = candidate;
                return true;
            }
        }

        return false;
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
