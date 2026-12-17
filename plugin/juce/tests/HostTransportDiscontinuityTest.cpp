#include "TestHarness.h"

#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <vector>

namespace {

using namespace pico2vibe::test;

float maxBlockStep(const juce::AudioBuffer<float>& buf, float& prevL, float& prevR) {
    float maxD = 0.0f;
    for (int i = 0; i < buf.getNumSamples(); ++i) {
        const float l = buf.getSample(0, i);
        const float r = buf.getSample(1, i);
        require(std::isfinite(l) && std::isfinite(r), "non-finite output during transport discontinuity");
        maxD = std::max(maxD, std::max(std::abs(l - prevL), std::abs(r - prevR)));
        prevL = l;
        prevR = r;
    }
    return maxD;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        juce::ScopedJuceInitialiser_GUI juceInit;
        std::ofstream csv;
        if (argc > 2 && std::string(argv[1]) == "--csv") {
            csv.open(argv[2]);
            csv << "scenario,expected_phase_or_mode,observed_phase,observed_host_bpm,max_sample_delta,passed\n";
        }

        constexpr double sr = 48000.0;
        constexpr int bs = 128;
        SimPlayHead playHead;
        Pico2VibeAudioProcessor proc;
        proc.setPlayHead(&playHead);
        proc.prepareToPlay(sr, bs);
        setParameter(proc, "tempo_sync", 1.0f);
        setParameter(proc, "phase_lock", 1.0f);
        setParameter(proc, "tempo_division_beats", 1.0f);
        setParameter(proc, "drift_amount", 0.0f);
        setParameter(proc, "noise_amount", 0.0f);

        float prevL = 0.0f, prevR = 0.0f;
        int64_t sampleTime = 0;
        auto runBlock = [&](double bpm, double ppq, bool playing, bool looping, const char* mode) {
            if (std::string(mode) == "normal") playHead.set(bpm, ppq, playing, looping);
            else if (std::string(mode) == "no_bpm") playHead.setWithoutBpm(ppq, playing);
            else if (std::string(mode) == "no_ppq") playHead.setWithoutPpq(bpm, playing);
            else if (std::string(mode) == "missing") playHead.clear();

            juce::AudioBuffer<float> buf(2, bs);
            for (int i = 0; i < bs; ++i) {
                const double t = static_cast<double>(sampleTime + i) / sr;
                const float x = 0.2f * static_cast<float>(std::sin(2.0 * kPiD * 220.0 * t));
                buf.setSample(0, i, x);
                buf.setSample(1, i, x);
            }
            juce::MidiBuffer midi;
            proc.processBlock(buf, midi);
            sampleTime += bs;
            return maxBlockStep(buf, prevL, prevR);
        };

        auto record = [&](const char* name, double expectedPhase, float delta, bool ok) {
            if (csv) {
                csv << name << ',' << std::fixed << std::setprecision(5) << expectedPhase << ','
                    << proc.getTransportPhase() << ',' << proc.getHostTempoBpm() << ','
                    << delta << ',' << (ok ? 1 : 0) << '\n';
            }
            std::cout << name << " phase=" << proc.getTransportPhase()
                      << " bpm=" << proc.getHostTempoBpm() << " max_delta=" << delta << "\n";
            require(ok, std::string("transport test failed: ") + name);
        };

        // 1. Constant 120 BPM contiguous progression
        double ppq = 0.0;
        float delta = 0.0f;
        for (int b = 0; b < 30; ++b) {
            delta = runBlock(120.0, ppq, true, false, "normal");
            ppq += static_cast<double>(bs) * (120.0 / (60.0 * sr));
        }
        const double expectedP = std::fmod(ppq - static_cast<double>(bs) * (120.0 / (60.0 * sr)), 1.0);
        record("constant_tempo_120", expectedP, delta, std::abs(proc.getTransportPhase() - expectedP) < 1.0e-4);

        // 2. Smooth tempo ramp 120 -> 240 BPM across 40 blocks (also verify invariance across 64 vs 512)
        for (int b = 0; b < 40; ++b) {
            const double curBpm = 120.0 + 3.0 * b;
            delta = runBlock(curBpm, ppq, true, false, "normal");
            ppq += static_cast<double>(bs) * (curBpm / (60.0 * sr));
        }
        record("tempo_ramp_to_240", std::fmod(ppq, 1.0), delta,
               std::abs(proc.getHostTempoBpm() - 237.0f) < 0.01f && proc.getTransportPhase() >= 0.0f);

        auto expectedEndPhase = [&](double startHostPhase, double bpm) {
            double p = startHostPhase + static_cast<double>(bs - 1) * (bpm / (60.0 * sr));
            p -= std::floor(p);
            if (p < 0.0 || p >= 1.0) p = 0.0;
            return p;
        };

        // 3. Loop wrap backward (PPQ 4.5 -> 0.25)
        delta = runBlock(240.0, 0.25, true, true, "normal");
        record("loop_wrap_backward", 0.25, delta,
               std::abs(proc.getTransportPhase() - 0.25f) < 1.0e-5f
                   && circularPhaseDiff(proc.getActiveDspPhaseForTesting(), expectedEndPhase(0.25, 240.0)) < 1.0e-4);

        // 4. Forward seek (PPQ jump +10.625)
        delta = runBlock(240.0, 10.625, true, false, "normal");
        record("forward_seek", 0.625, delta,
               std::abs(proc.getTransportPhase() - 0.625f) < 1.0e-5f
                   && circularPhaseDiff(proc.getActiveDspPhaseForTesting(), expectedEndPhase(0.625, 240.0)) < 1.0e-4);

        // 5. Negative PPQ (count-in -1.25 -> phase 0.75)
        delta = runBlock(120.0, -1.25, true, false, "normal");
        record("negative_ppq", 0.75, delta,
               std::abs(proc.getTransportPhase() - 0.75f) < 1.0e-5f
                   && circularPhaseDiff(proc.getActiveDspPhaseForTesting(), expectedEndPhase(0.75, 120.0)) < 1.0e-4);

        // 6. Transport stop & restart
        delta = runBlock(120.0, 2.0, false, false, "normal");
        record("transport_stopped", -1.0, delta, proc.getTransportPhase() < 0.0f);
        delta = runBlock(120.0, 3.125, true, false, "normal");
        record("transport_restart", 0.125, delta,
               std::abs(proc.getTransportPhase() - 0.125f) < 1.0e-5f
                   && circularPhaseDiff(proc.getActiveDspPhaseForTesting(), expectedEndPhase(0.125, 120.0)) < 1.0e-4);

        // 7. Missing PPQ fallback (keeps host BPM, releases phase lock cleanly)
        delta = runBlock(145.0, 0.0, true, false, "no_ppq");
        record("missing_ppq_fallback", -1.0, delta,
               std::abs(proc.getHostTempoBpm() - 145.0f) < 1.0e-4f && proc.getTransportPhase() < 0.0f);

        // 8. Missing BPM fallback (reports host BPM 0, releases phase lock cleanly)
        delta = runBlock(0.0, 4.5, true, false, "no_bpm");
        record("missing_bpm_fallback", -1.0, delta,
               proc.getHostTempoBpm() <= 0.0f && proc.getTransportPhase() < 0.0f);

        // 9. Invalid NaN / Inf / negative BPM from broken host
        delta = runBlock(std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), true, false, "normal");
        record("invalid_nan_inf_transport", -1.0, delta,
               proc.getHostTempoBpm() <= 0.0f && proc.getTransportPhase() < 0.0f);

        // 10. Missing playhead completely
        delta = runBlock(0.0, 0.0, false, false, "missing");
        record("missing_playhead", -1.0, delta,
               proc.getHostTempoBpm() <= 0.0f && proc.getTransportPhase() < 0.0f);

        // 11. Phase Lock OFF free-running mode preserves host BPM without resetting phase
        setParameter(proc, "phase_lock", 0.0f);
        delta = runBlock(150.0, 0.0, true, false, "normal");
        record("phase_lock_disabled_freerun", -1.0, delta,
               std::abs(proc.getHostTempoBpm() - 150.0f) < 1.0e-4f && proc.getTransportPhase() < 0.0f);

        // 12. Verify smooth tempo ramp invariance across 64 vs 512 buffers
        auto runRampWithBlockSize = [&](int blockSz) {
            SimPlayHead ph;
            Pico2VibeAudioProcessor p;
            p.setPlayHead(&ph);
            p.prepareToPlay(sr, blockSz);
            setParameter(p, "tempo_sync", 1.0f);
            setParameter(p, "phase_lock", 1.0f);
            setParameter(p, "tempo_division_beats", 0.5f);
            setParameter(p, "drift_amount", 0.0f);
            setParameter(p, "noise_amount", 0.0f);

            const int total = 48000;
            StereoBuffer out;
            out.left.resize(static_cast<std::size_t>(total));
            out.right.resize(static_cast<std::size_t>(total));
            double curPpq = 0.0;
            int pos = 0;
            while (pos < total) {
                const int n = std::min(blockSz, total - pos);
                const double tSec = static_cast<double>(pos) / sr;
                const double curBpm = 90.0 + 90.0 * tSec; // 90 -> 180 BPM linear
                ph.set(curBpm, curPpq, true);
                juce::AudioBuffer<float> buf(2, n);
                for (int i = 0; i < n; ++i) {
                    const float x = 0.15f * static_cast<float>(std::sin(2.0 * kPiD * 220.0 * static_cast<double>(pos + i) / sr));
                    buf.setSample(0, i, x);
                    buf.setSample(1, i, x);
                }
                juce::MidiBuffer midi;
                p.processBlock(buf, midi);
                for (int i = 0; i < n; ++i) {
                    out.left[static_cast<std::size_t>(pos + i)] = buf.getSample(0, i);
                    out.right[static_cast<std::size_t>(pos + i)] = buf.getSample(1, i);
                }
                // Integral of bpm(t)/60 over [t, t + n/sr]
                const double avgBpm = 90.0 + 90.0 * (tSec + 0.5 * static_cast<double>(n) / sr);
                curPpq += (static_cast<double>(n) / sr) * (avgBpm / 60.0);
                pos += n;
            }
            return out;
        };
        const double rampDiff = relativeRmsDiffDb(runRampWithBlockSize(64), runRampWithBlockSize(512), 12000);
        std::cout << "tempo_ramp_64_vs_512 rel_rms_diff_db=" << rampDiff << "\n";
        if (csv) {
            csv << "tempo_ramp_64_vs_512," << std::fixed << std::setprecision(5) << rampDiff
                << ',' << proc.getTransportPhase() << ',' << proc.getHostTempoBpm()
                << ",0.0," << (rampDiff < -40.0 ? 1 : 0) << '\n';
        }
        require(rampDiff < -40.0, "tempo_ramp_64_vs_512 diverged excessively: " + std::to_string(rampDiff));

        std::cout << "host_transport_discontinuity_test passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "host_transport_discontinuity_test failed: " << e.what() << "\n";
        return 1;
    }
}
