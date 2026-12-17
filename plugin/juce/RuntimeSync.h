#pragma once

#include <array>
#include <atomic>
#include <cstdint>

namespace pico2vibe::runtime {

constexpr std::size_t kVibeParamCount = 20u;

struct AudioParamSnapshot {
    int voicing = 0;
    int quality = 1;
    bool bypass = false;
    bool phaseLock = true;
    bool preserveLiveGlobals = false;
    std::array<float, kVibeParamCount> vibeParams {};
    uint64_t sequence = 0;
};

// Bounded wait-free parameter publication bridge between non-RT state mutations
// (factory presets, A/B recall, DAW state restoration) and the audio callback.
//
// Invariant:
// - Single audio-thread consumer reads either a consistent un-batched snapshot
//   directly from cached APVTS atomics (when batchEpoch is even and unchanged)
//   or the latest complete triple-buffered snapshot published prior to the active
//   batch write.
// - Multiple non-RT producers must serialize through the processor's
//   stateControlLock before calling initialize/beginBatchPublish/endBatchPublish.
// - Zero locks, zero retry loops, zero allocations on the audio thread.
class CoherentParamSync {
public:
    class ScopedBatchPublish {
    public:
        ScopedBatchPublish(CoherentParamSync& s, AudioParamSnapshot snap) noexcept : sync(s) {
            sync.beginBatchPublish(snap);
        }
        ~ScopedBatchPublish() noexcept {
            sync.endBatchPublish();
        }
        ScopedBatchPublish(const ScopedBatchPublish&) = delete;
        ScopedBatchPublish& operator=(const ScopedBatchPublish&) = delete;

    private:
        CoherentParamSync& sync;
    };

    void initialize(const AudioParamSnapshot& initial) noexcept {
        for (auto& slot : slots) {
            slot = initial;
            slot.sequence = 1;
        }
        producerIdx = 1;
        consumerIdx = 2;
        activeBatchDepth = 0u;
        middle.store(0u, std::memory_order_relaxed);
        batchEpoch.store(0u, std::memory_order_release);
        nextSequence.store(2u, std::memory_order_release);
    }

    void beginBatchPublish(AudioParamSnapshot snap) noexcept {
        snap.sequence = nextSequence.fetch_add(1u, std::memory_order_relaxed);
        slots[static_cast<std::size_t>(producerIdx)] = snap;
        const uint8_t packed = static_cast<uint8_t>(static_cast<uint8_t>(producerIdx) | kDirtyMask);
        const uint8_t prev = middle.exchange(packed, std::memory_order_acq_rel);
        producerIdx = static_cast<int>(prev & kSlotMask);
        // First level transitions epoch even -> odd; nested batches advance by 2
        // to preserve odd parity while still invalidating concurrent raw reads.
        batchEpoch.fetch_add(activeBatchDepth == 0u ? 1u : 2u, std::memory_order_seq_cst);
        ++activeBatchDepth;
    }

    void endBatchPublish() noexcept {
        if (activeBatchDepth == 0u) return;
        --activeBatchDepth;
        if (activeBatchDepth == 0u) {
            batchEpoch.fetch_add(1u, std::memory_order_seq_cst);
        }
    }

    template <class RawReader>
    AudioParamSnapshot readCoherent(RawReader&& readRaw) noexcept {
        const uint64_t epochBefore = batchEpoch.load(std::memory_order_acquire);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if ((epochBefore & 1u) != 0u) {
            return consumeMailbox();
        }

        AudioParamSnapshot rawSnap {};
        readRaw(rawSnap);

        std::atomic_thread_fence(std::memory_order_seq_cst);
        const uint64_t epochAfter = batchEpoch.load(std::memory_order_acquire);
        if (epochAfter != epochBefore) {
            return consumeMailbox();
        }

        rawSnap.sequence = slots[static_cast<std::size_t>(consumerIdx)].sequence;
        return rawSnap;
    }

    uint64_t publishedCount() const noexcept {
        return nextSequence.load(std::memory_order_acquire) - 1u;
    }

    uint64_t currentBatchEpoch() const noexcept {
        return batchEpoch.load(std::memory_order_acquire);
    }

private:
    static constexpr uint8_t kSlotMask = 0x03u;
    static constexpr uint8_t kDirtyMask = 0x04u;

    AudioParamSnapshot consumeMailbox() noexcept {
        const uint8_t currentMiddle = middle.load(std::memory_order_acquire);
        if ((currentMiddle & kDirtyMask) != 0u) {
            const uint8_t prev = middle.exchange(static_cast<uint8_t>(consumerIdx), std::memory_order_acq_rel);
            consumerIdx = static_cast<int>(prev & kSlotMask);
        }
        return slots[static_cast<std::size_t>(consumerIdx)];
    }

    std::array<AudioParamSnapshot, 3> slots {};
    int producerIdx = 1;
    int consumerIdx = 2;
    uint32_t activeBatchDepth = 0u;
    std::atomic<uint8_t> middle { 0u };
    std::atomic<uint64_t> batchEpoch { 0u };
    std::atomic<uint64_t> nextSequence { 2u };
};

} // namespace pico2vibe::runtime
