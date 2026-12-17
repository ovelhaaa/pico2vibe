#include "dsp/vibe_core.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

struct SilenceHistoryResult {
    bool priorHigh = false;
    double preSwitchPeak = 0.0;
    double firstBlockPeak = 0.0;
    double postSwitchPeak = 0.0;
    double postSwitchMeanDc = 0.0;
    double postSwitchPeakDbfs = -300.0;
};

double toDbfs(double amp) {
    return 20.0 * std::log10(std::max(1.0e-15, amp));
}

SilenceHistoryResult runSequence(bool priorHigh) {
    constexpr float sr = 48000.0f;
    constexpr int kBlock = 32;
    std::array<float, PERIOD> inL{}, inR{}, outL{}, outR{};
    Vibe vibe(outL.data(), outR.data());
    vibe.prepare(sr);
    vibe.set_voicing(VibeVoicing::ClassicChorus);
    vibe.set_param(VibeParamId::Feedback, 0.0f);
    vibe.set_param(VibeParamId::NoiseAmount, 0.0f);
    vibe.reseed(1u);
    vibe.set_quality_mode(priorHigh ? VibeQualityMode::High : VibeQualityMode::Standard);

    VibeOutputConditioner conditioner;
    conditioner.reset(sr, 0xC001C0DEu);

    auto processBlock = [&](int sampleOffset, bool activeSignal, double& dcAccum, int& count) {
        for (int i = 0; i < kBlock; ++i) {
            float x = 0.0f;
            if (activeSignal) {
                const float t = static_cast<float>(sampleOffset + i) / sr;
                x = 0.25f * std::cos(2.0f * kPi * 220.0f * t);
            }
            inL[static_cast<size_t>(i)] = x;
            inR[static_cast<size_t>(i)] = x;
        }
        vibe.out(inL.data(), inR.data(), kBlock);
        double peak = 0.0;
        for (int i = 0; i < kBlock; ++i) {
            float l = 0.0f, r = 0.0f;
            conditioner.process_frame(outL[static_cast<size_t>(i)], outR[static_cast<size_t>(i)], &l, &r);
            if (!std::isfinite(l) || !std::isfinite(r)) {
                throw std::runtime_error("Non-finite sample in quality_silence_history_test");
            }
            peak = std::max(peak, std::max(static_cast<double>(std::abs(l)), static_cast<double>(std::abs(r))));
            dcAccum += 0.5 * (static_cast<double>(l) + static_cast<double>(r));
            ++count;
        }
        return peak;
    };

    double dummyDc = 0.0;
    int dummyCount = 0;
    // 1. 1s active signal
    for (int pos = 0; pos < 48000; pos += kBlock) {
        processBlock(pos, true, dummyDc, dummyCount);
    }

    // 2. Switch to Standard
    vibe.set_quality_mode(VibeQualityMode::Standard);

    // 3. 3s digital silence
    double preSwitchPeak = 0.0;
    for (int pos = 0; pos < 3 * 48000; pos += kBlock) {
        const double p = processBlock(pos, false, dummyDc, dummyCount);
        if (pos >= 3 * 48000 - kBlock) {
            preSwitchPeak = p;
        }
    }

    // 4. Switch back to High
    vibe.set_quality_mode(VibeQualityMode::High);

    // 5. 500ms digital silence
    SilenceHistoryResult res;
    res.priorHigh = priorHigh;
    res.preSwitchPeak = preSwitchPeak;
    double dcSum = 0.0;
    int dcSamples = 0;
    for (int pos = 0; pos < 24000; pos += kBlock) {
        const double p = processBlock(pos, false, dcSum, dcSamples);
        if (pos == 0) res.firstBlockPeak = p;
        res.postSwitchPeak = std::max(res.postSwitchPeak, p);
    }
    res.postSwitchMeanDc = dcSum / std::max(1, dcSamples);
    res.postSwitchPeakDbfs = toDbfs(res.postSwitchPeak);
    return res;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        std::ofstream csv;
        if (argc > 2 && std::string(argv[1]) == "--csv") {
            csv.open(argv[2]);
            csv << "case,prior_high,pre_switch_peak,first_block_peak,post_switch_peak,post_switch_peak_dbfs,post_switch_mean_dc,passed\n";
        }

        const auto withPriorHigh = runSequence(true);
        const auto control = runSequence(false);

        auto verify = [&](const char* name, const SilenceHistoryResult& r) {
            const bool ok = (r.preSwitchPeak < 1.0e-6)
                && (r.postSwitchPeak < 1.0e-6)
                && (r.postSwitchPeakDbfs < -120.0)
                && (std::abs(r.postSwitchMeanDc) < 1.0e-8);
            if (csv) {
                csv << name << ',' << (r.priorHigh ? 1 : 0) << ','
                    << std::setprecision(9) << r.preSwitchPeak << ','
                    << r.firstBlockPeak << ',' << r.postSwitchPeak << ','
                    << std::fixed << std::setprecision(3) << r.postSwitchPeakDbfs << ','
                    << std::scientific << r.postSwitchMeanDc << ',' << (ok ? 1 : 0) << '\n';
            }
            std::cout << name << ": pre_peak=" << r.preSwitchPeak
                      << " first_block_peak=" << r.firstBlockPeak
                      << " post_peak_dbfs=" << r.postSwitchPeakDbfs << "\n";
            if (!ok) {
                throw std::runtime_error(std::string(name) + " leaked historical High-quality audio after silence");
            }
        };

        verify("prior_high_to_standard_silence_to_high", withPriorHigh);
        verify("control_standard_silence_to_high", control);

        std::cout << "quality_silence_history_test passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "quality_silence_history_test failed: " << e.what() << "\n";
        return 1;
    }
}
