#include "TestHarness.h"

#include <fstream>
#include <iomanip>
#include <iostream>
#include <vector>

namespace {

using namespace pico2vibe::test;

StereoBuffer renderPattern(double sampleRate,
                           double bpm,
                           double division,
                           float drift,
                           const std::vector<int>& pattern,
                           int totalSamples,
                           bool nonRealtime = false) {
    SimPlayHead playHead;
    Pico2VibeAudioProcessor proc;
    proc.setPlayHead(&playHead);
    proc.setNonRealtime(nonRealtime);
    proc.prepareToPlay(sampleRate, *std::max_element(pattern.begin(), pattern.end()));

    setParameter(proc, "tempo_sync", 1.0f);
    setParameter(proc, "phase_lock", 1.0f);
    setParameter(proc, "tempo_division_beats", static_cast<float>(division));
    setParameter(proc, "drift_amount", drift);
    setParameter(proc, "noise_amount", 0.0f);

    StereoBuffer out;
    out.left.resize(static_cast<std::size_t>(totalSamples));
    out.right.resize(static_cast<std::size_t>(totalSamples));

    int pos = 0;
    std::size_t patIdx = 0;
    while (pos < totalSamples) {
        const int req = pattern[patIdx % pattern.size()];
        const int n = std::min(req, totalSamples - pos);
        const double ppq = (static_cast<double>(pos) / sampleRate) * (bpm / 60.0);
        playHead.set(bpm, ppq, true);

        juce::AudioBuffer<float> buf(2, n);
        for (int i = 0; i < n; ++i) {
            const double t = static_cast<double>(pos + i) / sampleRate;
            const float x = 0.1f * static_cast<float>(std::sin(2.0 * kPiD * 220.0 * t));
            buf.setSample(0, i, x);
            buf.setSample(1, i, x);
        }
        juce::MidiBuffer midi;
        proc.processBlock(buf, midi);
        for (int i = 0; i < n; ++i) {
            out.left[static_cast<std::size_t>(pos + i)] = buf.getSample(0, i);
            out.right[static_cast<std::size_t>(pos + i)] = buf.getSample(1, i);
        }
        pos += n;
        ++patIdx;
    }
    requireFiniteStereo(out, "host_sync_invariance");
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        juce::ScopedJuceInitialiser_GUI juceInit;
        std::ofstream csv;
        if (argc > 2 && std::string(argv[1]) == "--csv") {
            csv.open(argv[2]);
            csv << "scenario,sample_rate,bpm,division,drift,block_a,block_b,non_realtime,rel_rms_diff_db,threshold_db,passed\n";
        }

        auto checkCase = [&](const std::string& label,
                             double sr,
                             double bpm,
                             double div,
                             float drift,
                             const std::vector<int>& patA,
                             const std::vector<int>& patB,
                             const std::string& patAName,
                             const std::string& patBName,
                             double seconds,
                             double skipSeconds,
                             double limitDb,
                             bool nonRealtime = false) {
            const int total = static_cast<int>(std::llround(sr * seconds));
            const std::size_t skip = static_cast<std::size_t>(std::llround(sr * skipSeconds));
            const auto a = renderPattern(sr, bpm, div, drift, patA, total, nonRealtime);
            const auto b = renderPattern(sr, bpm, div, drift, patB, total, nonRealtime);
            const double diffDb = relativeRmsDiffDb(a, b, skip);
            const bool ok = std::isfinite(diffDb) && (diffDb < limitDb);
            if (csv) {
                csv << label << ',' << static_cast<int>(sr) << ',' << bpm << ',' << div << ','
                    << drift << ',' << patAName << ',' << patBName << ',' << (nonRealtime ? 1 : 0) << ','
                    << std::fixed << std::setprecision(3) << diffDb << ',' << limitDb << ',' << (ok ? 1 : 0) << '\n';
            }
            std::cout << label << " sr=" << static_cast<int>(sr) << " bpm=" << bpm
                      << " div=" << div << " drift=" << drift
                      << " (" << patAName << " vs " << patBName << ")"
                      << " diff=" << std::fixed << std::setprecision(3) << diffDb << " dB\n";
            require(ok, label + " exceeded threshold " + std::to_string(limitDb) + " dB (got " + std::to_string(diffDb) + ")");
        };

        // Required baseline reproduction scenarios A/B/C/D (48 kHz, 4s, ignore 1s).
        checkCase("A_baseline_120bpm_drift0", 48000.0, 120.0, 0.25, 0.0f, { 64 }, { 2048 }, "64", "2048", 4.0, 1.0, -110.0);
        checkCase("B_baseline_120bpm_drift0.014", 48000.0, 120.0, 0.25, 0.014f, { 64 }, { 2048 }, "64", "2048", 4.0, 1.0, -90.0);
        checkCase("C_baseline_240bpm_drift0", 48000.0, 240.0, 0.25, 0.0f, { 64 }, { 2048 }, "64", "2048", 4.0, 1.0, -110.0);
        checkCase("D_baseline_240bpm_drift0.014", 48000.0, 240.0, 0.25, 0.014f, { 64 }, { 2048 }, "64", "2048", 4.0, 1.0, -90.0);

        // Full block-size sweep against 64-sample reference at 48 kHz, 300 BPM / 0.25 beats (20 Hz).
        for (int bs : { 1, 7, 16, 31, 32, 63, 127, 128, 256, 511, 512, 1024, 2048, 4096 }) {
            checkCase("block_sweep_300bpm_div0.25", 48000.0, 300.0, 0.25, 0.0f, { 64 }, { bs }, "64", std::to_string(bs), 2.5, 0.5, -110.0);
        }

        // Irregular deterministic partition patterns vs 64.
        checkCase("irregular_240bpm_drift0", 48000.0, 240.0, 0.25, 0.0f, { 64 }, { 13, 1, 64, 7, 511, 19, 127, 256, 31 }, "64", "irregular", 3.0, 0.5, -110.0);
        checkCase("irregular_240bpm_drift0.014", 48000.0, 240.0, 0.25, 0.014f, { 64 }, { 13, 1, 64, 7, 511, 19, 127, 256, 31 }, "64", "irregular", 3.0, 0.5, -90.0);

        // Multi-rate checks across 44100, 48000, 96000, 192000 Hz.
        for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 }) {
            checkCase("rate_matrix_drift0", sr, 180.0, 0.5, 0.0f, { 64 }, { 2048 }, "64", "2048", 2.0, 0.5, -110.0);
            checkCase("rate_matrix_drift0.014", sr, 180.0, 0.5, 0.014f, { 64 }, { 2048 }, "64", "2048", 2.0, 0.5, -90.0);
        }

        // Representative tempo x division matrix covering 30..300 BPM and 0.25..16 beats.
        const double tempos[] = { 30.0, 60.0, 90.0, 120.0, 180.0, 240.0, 300.0 };
        const double divisions[] = { 0.25, 0.5, 1.0, 1.5, 2.0, 4.0, 8.0, 16.0 };
        for (int idx = 0; idx < 8; ++idx) {
            const double bpm = tempos[idx % 7];
            const double div = divisions[idx];
            checkCase("tempo_div_matrix", 48000.0, bpm, div, 0.0f, { 64 }, { 1024 }, "64", "1024", 2.5, 0.5, -110.0);
        }

        // Offline rendering invariance (nonRealtime=true vs false).
        {
            const auto rt = renderPattern(48000.0, 240.0, 0.25, 0.014f, { 256 }, 96000, false);
            const auto offline = renderPattern(48000.0, 240.0, 0.25, 0.014f, { 256 }, 96000, true);
            const double diffDb = relativeRmsDiffDb(rt, offline, 24000);
            const bool ok = diffDb < -110.0;
            if (csv) {
                csv << "offline_vs_realtime,48000,240,0.25,0.014,256,256,1,"
                    << std::fixed << std::setprecision(3) << diffDb << ",-110.000," << (ok ? 1 : 0) << '\n';
            }
            require(ok, "offline rendering diverged from realtime");
        }

        std::cout << "host_sync_invariance_test passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "host_sync_invariance_test failed: " << e.what() << "\n";
        return 1;
    }
}
