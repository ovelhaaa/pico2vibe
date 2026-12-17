#include "PluginProcessor.h"
#include "TestHarness.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

namespace {

void setParam(Pico2VibeAudioProcessor& p, const char* id, float val) {
    auto* param = p.parameters.getParameter(id);
    if (param) param->setValueNotifyingHost(param->convertTo0to1(val));
}

struct BenchStats {
    double medianNsPerFrame = 0.0;
    double worstCallbackUs = 0.0;
};

BenchStats runBench(const std::string& scenario, int quality, double sr, int bs, int repeats = 5) {
    std::vector<double> means;
    double worstUs = 0.0;
    const int warmupBlocks = 32;
    const int measureFrames = static_cast<int>(sr);
    const int iters = std::max(16, measureFrames / bs);

    juce::AudioBuffer<float> buf(2, bs);
    juce::MidiBuffer midi;

    for (int rep = 0; rep < repeats; ++rep) {
        Pico2VibeAudioProcessor proc;
        proc.prepareToPlay(sr, bs);
        setParam(proc, "quality", static_cast<float>(quality));
        setParam(proc, "noise_amount", 0.0f);

        auto fillBuf = [&](int blockIdx) {
            for (int i = 0; i < bs; ++i) {
                const float x = 0.2f * std::sin(0.031f * static_cast<float>((blockIdx * bs + i) & 4095));
                buf.setSample(0, i, x);
                buf.setSample(1, i, x);
            }
        };

        for (int w = 0; w < warmupBlocks; ++w) {
            fillBuf(w);
            proc.processBlock(buf, midi);
        }

        double totalNs = 0.0;
        for (int k = 0; k < iters; ++k) {
            if (scenario == "automation") {
                const float phase = static_cast<float>(k % 64) / 63.0f;
                setParam(proc, "depth", 0.1f + 0.8f * phase);
                setParam(proc, "feedback", 0.05f + 0.5f * phase);
                setParam(proc, "mix", 0.2f + 0.6f * phase);
                setParam(proc, "input_drive", 1.0f + 3.0f * phase);
                setParam(proc, "stereo_width", 0.2f + 0.9f * phase);
            } else if (scenario == "quality_transition") {
                if ((k % 4) == 0) {
                    setParam(proc, "quality", static_cast<float>((k / 4) % 3));
                }
            } else if (scenario == "voicing_transition") {
                if ((k % 8) == 0) {
                    setParam(proc, "voicing", static_cast<float>((k / 8) % 16));
                }
            }
            fillBuf(k + warmupBlocks);
            const auto t0 = std::chrono::steady_clock::now();
            proc.processBlock(buf, midi);
            const auto t1 = std::chrono::steady_clock::now();
            const double ns = static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
            totalNs += ns;
            worstUs = std::max(worstUs, ns / 1000.0);
        }
        means.push_back(totalNs / static_cast<double>(iters * bs));
    }

    std::sort(means.begin(), means.end());
    BenchStats s;
    s.medianNsPerFrame = means[means.size() / 2];
    s.worstCallbackUs = worstUs;
    return s;
}

BenchStats runSyncBench(bool activeCorrection, int quality, double sr, int bs, int repeats = 5) {
    std::vector<double> means;
    double worstUs = 0.0;
    const int warmupBlocks = 32;
    const int measureFrames = static_cast<int>(sr);
    const int iters = std::max(16, measureFrames / bs);

    juce::AudioBuffer<float> buf(2, bs);
    juce::MidiBuffer midi;

    for (int rep = 0; rep < repeats; ++rep) {
        pico2vibe::test::SimPlayHead ph;
        Pico2VibeAudioProcessor proc;
        proc.setPlayHead(&ph);
        proc.prepareToPlay(sr, bs);
        setParam(proc, "quality", static_cast<float>(quality));
        setParam(proc, "tempo_sync", 1.0f);
        setParam(proc, "phase_lock", 1.0f);
        setParam(proc, "tempo_division_beats", 0.25f);
        setParam(proc, "drift_amount", 0.0f);
        setParam(proc, "noise_amount", 0.0f);

        auto fillBuf = [&](int blockIdx) {
            for (int i = 0; i < bs; ++i) {
                const float x = 0.2f * std::sin(0.031f * static_cast<float>((blockIdx * bs + i) & 4095));
                buf.setSample(0, i, x);
                buf.setSample(1, i, x);
            }
        };

        const double bps = 120.0 / (60.0 * sr);
        int64_t samplePos = 0;
        for (int w = 0; w < warmupBlocks; ++w) {
            ph.set(120.0, static_cast<double>(samplePos) * bps, true);
            fillBuf(w);
            proc.processBlock(buf, midi);
            samplePos += bs;
        }

        double totalNs = 0.0;
        double offsetPpq = 0.0;
        for (int k = 0; k < iters; ++k) {
            if (activeCorrection && (k % 8) == 0) {
                offsetPpq += 0.005 * 0.25;
            }
            ph.set(120.0, static_cast<double>(samplePos) * bps + offsetPpq, true);
            fillBuf(k + warmupBlocks);
            const auto t0 = std::chrono::steady_clock::now();
            proc.processBlock(buf, midi);
            const auto t1 = std::chrono::steady_clock::now();
            const double ns = static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
            totalNs += ns;
            worstUs = std::max(worstUs, ns / 1000.0);
            samplePos += bs;
        }
        means.push_back(totalNs / static_cast<double>(iters * bs));
    }

    std::sort(means.begin(), means.end());
    BenchStats s;
    s.medianNsPerFrame = means[means.size() / 2];
    s.worstCallbackUs = worstUs;
    return s;
}

}  // namespace

int main(int argc, char** argv) {
    juce::ScopedJuceInitialiser_GUI juceInit;
    std::ofstream csv;
    if (argc > 1) {
        csv.open(argv[1]);
        csv << "scenario,quality,sample_rate,block_size,median_ns_per_frame,worst_callback_us\n";
    }

    std::cout << "sizeof(Pico2VibeAudioProcessor)=" << sizeof(Pico2VibeAudioProcessor)
              << " sizeof(DspState)=" << Pico2VibeAudioProcessor::dspStateSizeBytes() << "\n";

    const int blocks[] = { 32, 64, 128, 256, 512, 1024 };
    const double rates[] = { 44100.0, 48000.0, 96000.0 };
    for (int q = 0; q < 3; ++q) {
        for (double sr : rates) {
            for (int bs : blocks) {
                auto s = runBench("steady", q, sr, bs);
                if (csv) csv << "steady," << q << "," << sr << "," << bs << ","
                             << std::fixed << std::setprecision(3) << s.medianNsPerFrame << "," << s.worstCallbackUs << "\n";
                std::cout << "steady q=" << q << " sr=" << sr << " bs=" << bs
                          << " median_ns=" << std::fixed << std::setprecision(2) << s.medianNsPerFrame
                          << " worst_us=" << s.worstCallbackUs << "\n";
            }
        }
    }

    for (const std::string& sc : { std::string("automation"), std::string("quality_transition"), std::string("voicing_transition") }) {
        for (int bs : { 64, 256 }) {
            auto s = runBench(sc, 2, 48000.0, bs);
            if (csv) csv << sc << ",2,48000," << bs << ","
                         << std::fixed << std::setprecision(3) << s.medianNsPerFrame << "," << s.worstCallbackUs << "\n";
            std::cout << sc << " q=2 sr=48000 bs=" << bs
                      << " median_ns=" << std::fixed << std::setprecision(2) << s.medianNsPerFrame
                      << " worst_us=" << s.worstCallbackUs << "\n";
        }
    }

    for (bool activeCorr : { false, true }) {
        const std::string sc = activeCorr ? "sync_active_correction" : "sync_steady";
        for (int bs : { 64, 256, 2048 }) {
            auto s = runSyncBench(activeCorr, 1, 48000.0, bs);
            if (csv) csv << sc << ",1,48000," << bs << ","
                         << std::fixed << std::setprecision(3) << s.medianNsPerFrame << "," << s.worstCallbackUs << "\n";
            std::cout << sc << " q=1 sr=48000 bs=" << bs
                      << " median_ns=" << std::fixed << std::setprecision(2) << s.medianNsPerFrame
                      << " worst_us=" << s.worstCallbackUs << "\n";
        }
    }
    return 0;
}
