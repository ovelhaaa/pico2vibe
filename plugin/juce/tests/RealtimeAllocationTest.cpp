#include "TestHarness.h"

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <new>

namespace {

thread_local bool gCountAllocs = false;
thread_local std::size_t gAllocCount = 0;

struct ScopedAllocGuard {
    ScopedAllocGuard() noexcept {
        gAllocCount = 0;
        gCountAllocs = true;
    }
    ~ScopedAllocGuard() noexcept {
        gCountAllocs = false;
    }
    std::size_t count() const noexcept {
        return gAllocCount;
    }
};

}  // namespace

void* operator new(std::size_t size) {
    if (gCountAllocs) ++gAllocCount;
    if (void* p = std::malloc(size == 0 ? 1 : size)) return p;
    throw std::bad_alloc();
}

void* operator new[](std::size_t size) {
    return ::operator new(size);
}

void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
    if (gCountAllocs) ++gAllocCount;
    return std::malloc(size == 0 ? 1 : size);
}

void* operator new[](std::size_t size, const std::nothrow_t& tag) noexcept {
    return ::operator new(size, tag);
}

void operator delete(void* ptr) noexcept {
    std::free(ptr);
}

void operator delete[](void* ptr) noexcept {
    std::free(ptr);
}

void operator delete(void* ptr, std::size_t) noexcept {
    std::free(ptr);
}

void operator delete[](void* ptr, std::size_t) noexcept {
    std::free(ptr);
}

int main() {
    try {
        using namespace pico2vibe::test;
        juce::ScopedJuceInitialiser_GUI juceInit;

        SimPlayHead ph;
        Pico2VibeAudioProcessor proc;
        proc.setPlayHead(&ph);
        proc.prepareToPlay(48000.0, 512);

        juce::AudioBuffer<float> buf(2, 512);
        juce::AudioBuffer<float> monoBuf(1, 64);
        juce::AudioBuffer<float> zeroBuf(2, 0);
        juce::MidiBuffer midi;

        auto fill = [](juce::AudioBuffer<float>& b) {
            for (int ch = 0; ch < b.getNumChannels(); ++ch) {
                for (int i = 0; i < b.getNumSamples(); ++i) {
                    b.setSample(ch, i, 0.2f * static_cast<float>(std::sin(0.05 * i)));
                }
            }
        };

        auto runGuarded = [&](juce::AudioBuffer<float>& b, const char* stage) {
            fill(b);
            std::size_t allocs = 0;
            {
                ScopedAllocGuard guard;
                proc.processBlock(b, midi);
                allocs = guard.count();
            }
            if (allocs != 0u) {
                throw std::runtime_error(std::string("Heap allocation detected in processBlock during ")
                                         + stage + ": count=" + std::to_string(allocs));
            }
        };

        // 1. Steady state across Eco, Standard, High with transport sync active
        setParameter(proc, "tempo_sync", 1.0f);
        setParameter(proc, "phase_lock", 1.0f);
        ph.set(140.0, 1.0, true);
        for (int q = 0; q < 3; ++q) {
            setParameter(proc, "quality", static_cast<float>(q));
            runGuarded(buf, "steady_state");
        }

        // 2. Zero-length callback
        runGuarded(zeroBuf, "zero_length_callback");

        // 3. Preset change & voicing crossfade start/mid/end
        proc.setCurrentProgram(6);
        for (int i = 0; i < 6; ++i) {
            ph.set(140.0, 2.0 + i * 0.025, true);
            runGuarded(buf, "voicing_crossfade");
        }

        // 4. Mid-fade reversal & A/B switch
        proc.setCurrentProgram(3);
        runGuarded(buf, "crossfade_start");
        proc.selectComparisonSlot(1);
        runGuarded(buf, "ab_switch");

        // 5. Bypass transitions (enter, settled, exit)
        setParameter(proc, "bypass", 1.0f);
        for (int i = 0; i < 4; ++i) runGuarded(buf, "bypass_enter");
        setParameter(proc, "bypass", 0.0f);
        for (int i = 0; i < 4; ++i) runGuarded(buf, "bypass_exit");

        // 6. Transport discontinuities (loop wrap, missing playhead, stopped)
        ph.set(240.0, 0.1, true, true);
        runGuarded(buf, "transport_loop");
        ph.set(240.0, 0.5, false);
        runGuarded(buf, "transport_stopped");
        proc.setPlayHead(nullptr);
        runGuarded(buf, "transport_missing");

        // 7. Mono layout
        Pico2VibeAudioProcessor monoProc;
        juce::AudioProcessor::BusesLayout layout;
        layout.inputBuses.add(juce::AudioChannelSet::mono());
        layout.outputBuses.add(juce::AudioChannelSet::mono());
        require(monoProc.setBusesLayout(layout), "mono layout rejected");
        monoProc.prepareToPlay(48000.0, 64);
        fill(monoBuf);
        std::size_t monoAllocs = 0;
        {
            ScopedAllocGuard guard;
            monoProc.processBlock(monoBuf, midi);
            monoAllocs = guard.count();
        }
        require(monoAllocs == 0u, "allocation in mono processBlock");

        std::cout << "realtime_allocation_test passed: 0 heap allocations inside processBlock\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "realtime_allocation_test failed: " << e.what() << "\n";
        return 1;
    }
}
