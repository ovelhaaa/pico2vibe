#include "TestHarness.h"

#include <array>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <vector>

namespace {
using namespace pico2vibe::test;
}

int main(int argc, char** argv) {
    try {
        juce::ScopedJuceInitialiser_GUI juceInit;
        std::ofstream csv;
        if (argc > 2 && std::string(argv[1]) == "--csv") {
            csv.open(argv[2]);
            csv << "scenario,callbacks,peak_output,nan_count,passed\n";
        }

        const char* allParamIds[] = {
            "voicing", "quality", "bypass", "phase_lock",
            "depth", "feedback", "mix", "input_drive", "output_gain",
            "sweep_min", "sweep_max", "lfo_rate_hz", "drift_amount", "drift_rate_hz",
            "pre_hpf_hz", "tone_tilt", "sat_asymmetry", "sat_out_trim",
            "stereo_width", "lamp_lag", "tempo_sync", "tempo_bpm",
            "tempo_division_beats", "noise_amount"
        };

        auto runAudioCheck = [&](Pico2VibeAudioProcessor& proc, const char* label,
                                 int blocks, const std::vector<int>& blockSizes,
                                 auto&& onBlock) {
            double peak = 0.0;
            int nonFinite = 0;
            int64_t pos = 0;
            for (int b = 0; b < blocks; ++b) {
                onBlock(b);
                const int n = blockSizes[static_cast<std::size_t>(b) % blockSizes.size()];
                juce::AudioBuffer<float> buf(2, n);
                for (int i = 0; i < n; ++i) {
                    const float x = 0.25f * static_cast<float>(std::sin(2.0 * kPiD * 220.0 * static_cast<double>(pos + i) / 48000.0));
                    buf.setSample(0, i, x);
                    buf.setSample(1, i, x);
                }
                juce::MidiBuffer midi;
                proc.processBlock(buf, midi);
                for (int ch = 0; ch < 2; ++ch) {
                    for (int i = 0; i < n; ++i) {
                        const float v = buf.getSample(ch, i);
                        if (!std::isfinite(v)) ++nonFinite;
                        else peak = std::max(peak, static_cast<double>(std::abs(v)));
                    }
                }
                pos += n;
            }
            const bool ok = (nonFinite == 0) && (peak < 2.0);
            if (csv) {
                csv << label << ',' << blocks << ',' << std::fixed << std::setprecision(6)
                    << peak << ',' << nonFinite << ',' << (ok ? 1 : 0) << '\n';
            }
            require(ok, std::string("automation stress failure in ") + label);
        };

        // 1. Continuous ramps across all 24 parameters + variable block sizes + zero-length callbacks
        {
            SimPlayHead ph;
            Pico2VibeAudioProcessor proc;
            proc.setPlayHead(&ph);
            proc.prepareToPlay(48000.0, 2049);
            runAudioCheck(proc, "continuous_ramps_all_24_params", 300, { 0, 1, 7, 32, 63, 128, 513, 2049 }, [&](int b) {
                const float norm = static_cast<float>(b % 100) / 99.0f;
                ph.set(60.0 + 180.0 * norm, static_cast<double>(b) * 0.125, true);
                for (const char* id : allParamIds) {
                    auto* p = proc.parameters.getParameter(id);
                    require(p != nullptr, std::string("missing param ") + id);
                    p->setValueNotifyingHost(norm);
                }
            });
        }

        // 2. Alternating min/max + simultaneous extreme jumps
        {
            Pico2VibeAudioProcessor proc;
            proc.prepareToPlay(48000.0, 128);
            runAudioCheck(proc, "alternating_min_max", 240, { 32, 128, 64, 256 }, [&](int b) {
                const float norm = (b % 2 == 0) ? 0.0f : 1.0f;
                for (const char* id : allParamIds) {
                    auto* p = proc.parameters.getParameter(id);
                    p->setValueNotifyingHost(norm);
                }
            });
        }

        // 3. Deterministic pseudo-random automation + bypass + quality + preset transitions + active state restore
        {
            Pico2VibeAudioProcessor proc;
            proc.prepareToPlay(48000.0, 128);
            juce::MemoryBlock saved;
            proc.getStateInformation(saved);
            uint32_t rng = 0xCAFEBABEu;
            auto nextUnit = [&]() {
                rng = rng * 1664525u + 1013904223u;
                return static_cast<float>((rng >> 8) & 0x00FFFFFFu) / 16777215.0f;
            };
            runAudioCheck(proc, "fast_random_and_state_restore", 400, { 16, 64, 127, 512 }, [&](int b) {
                for (const char* id : allParamIds) {
                    auto* p = proc.parameters.getParameter(id);
                    p->setValueNotifyingHost(nextUnit());
                }
                if (b % 47 == 0) {
                    proc.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
                }
                if (b % 53 == 0) {
                    proc.setCurrentProgram(b % Pico2VibeAudioProcessor::customProgramIndex());
                }
            });
        }

        // 4. Sequential SweepMin / SweepMax update order must never permanently clamp SweepMax!
        {
            auto renderAfterSweepOrder = [&](bool invertOrder) {
                Pico2VibeAudioProcessor proc;
                proc.prepareToPlay(48000.0, 128);
                setParameter(proc, "noise_amount", 0.0f);
                setParameter(proc, "sweep_min", 0.80f);
                setParameter(proc, "sweep_max", 0.90f);
                juce::AudioBuffer<float> warm(2, 128);
                warm.clear();
                juce::MidiBuffer midi;
                proc.processBlock(warm, midi);

                if (invertOrder) {
                    setParameter(proc, "sweep_max", 0.45f);
                    proc.processBlock(warm, midi);
                    setParameter(proc, "sweep_min", 0.20f);
                    proc.processBlock(warm, midi);
                } else {
                    setParameter(proc, "sweep_min", 0.20f);
                    proc.processBlock(warm, midi);
                    setParameter(proc, "sweep_max", 0.45f);
                    proc.processBlock(warm, midi);
                }

                // Wait for smoothing to settle (1s)
                for (int b = 0; b < 375; ++b) {
                    juce::AudioBuffer<float> buf(2, 128);
                    for (int i = 0; i < 128; ++i) {
                        const float x = 0.2f * static_cast<float>(std::sin(2.0 * kPiD * 220.0 * static_cast<double>(b * 128 + i) / 48000.0));
                        buf.setSample(0, i, x);
                        buf.setSample(1, i, x);
                    }
                    proc.processBlock(buf, midi);
                }
                juce::AudioBuffer<float> out(2, 512);
                for (int i = 0; i < 512; ++i) {
                    const float x = 0.2f * static_cast<float>(std::sin(2.0 * kPiD * 220.0 * static_cast<double>(i) / 48000.0));
                    out.setSample(0, i, x);
                    out.setSample(1, i, x);
                }
                proc.processBlock(out, midi);
                requireNear(getParameterValue(proc, "sweep_min"), 0.20f, 1.0e-5, "sweep_min diverged");
                requireNear(getParameterValue(proc, "sweep_max"), 0.45f, 1.0e-5, "sweep_max diverged");
                return out;
            };

            const auto inverted = renderAfterSweepOrder(true);
            const auto direct = renderAfterSweepOrder(false);
            double rmsDiffSq = 0.0;
            for (int i = 0; i < 512; ++i) {
                const double d = static_cast<double>(inverted.getSample(0, i)) - direct.getSample(0, i);
                rmsDiffSq += d * d;
            }
            const double rmsDiff = std::sqrt(rmsDiffSq / 512.0);
            if (csv) {
                csv << "sweep_min_max_order_convergence,377," << std::scientific << rmsDiff
                    << ",0," << (rmsDiff < 1.0e-4 ? 1 : 0) << '\n';
            }
            require(rmsDiff < 1.0e-4, "sequential SweepMax->SweepMin update diverged from authoritative target");
        }

        // 5. Repeated prepareToPlay / releaseResources cycles
        {
            Pico2VibeAudioProcessor proc;
            for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 }) {
                proc.prepareToPlay(sr, 256);
                runAudioCheck(proc, "prepare_release_cycle", 20, { 256 }, [&](int b) {
                    setParameter(proc, "feedback", (b % 2 == 0) ? 0.65f : 0.1f);
                });
                proc.releaseResources();
            }
        }

        std::cout << "automation_stress_test passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "automation_stress_test failed: " << e.what() << "\n";
        return 1;
    }
}
