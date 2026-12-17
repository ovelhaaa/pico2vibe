#include "TestHarness.h"

#include <fstream>
#include <iomanip>
#include <iostream>

namespace {
using namespace pico2vibe::test;
}

int main(int argc, char** argv) {
    try {
        juce::ScopedJuceInitialiser_GUI juceInit;
        std::ofstream csv;
        if (argc > 2 && std::string(argv[1]) == "--csv") {
            csv.open(argv[2]);
            csv << "preset,sample_rate,mono_rms,stereo_l_rms,mono_vs_stereo_l_diff,meter_l,meter_r,meter_diff,bypass_exact_err,passed\n";
        }

        const auto names = Pico2VibeAudioProcessor::factoryPresetNames();
        for (double sr : { 44100.0, 48000.0, 96000.0 }) {
            for (int preset = 0; preset < names.size(); ++preset) {
                Pico2VibeAudioProcessor monoProc;
                juce::AudioProcessor::BusesLayout monoLayout;
                monoLayout.inputBuses.add(juce::AudioChannelSet::mono());
                monoLayout.outputBuses.add(juce::AudioChannelSet::mono());
                require(monoProc.setBusesLayout(monoLayout), "mono layout rejected");
                monoProc.prepareToPlay(sr, 256);
                setParameter(monoProc, "quality", 2.0f);
                monoProc.setCurrentProgram(preset);
                setParameter(monoProc, "noise_amount", 0.0f);

                Pico2VibeAudioProcessor stereoProc;
                stereoProc.prepareToPlay(sr, 256);
                setParameter(stereoProc, "quality", 2.0f);
                stereoProc.setCurrentProgram(preset);
                setParameter(stereoProc, "noise_amount", 0.0f);

                double monoSq = 0.0, stereoLSq = 0.0, maxDiff = 0.0;
                const int total = static_cast<int>(sr);
                const int skip = total / 4;
                int measured = 0;
                for (int pos = 0; pos < total; pos += 256) {
                    const int n = std::min(256, total - pos);
                    juce::AudioBuffer<float> mBuf(1, n);
                    juce::AudioBuffer<float> sBuf(2, n);
                    for (int i = 0; i < n; ++i) {
                        const double t = static_cast<double>(pos + i) / sr;
                        const float x = 0.12f * static_cast<float>(
                            std::sin(2.0 * kPiD * 110.0 * t)
                            + 0.5 * std::sin(2.0 * kPiD * 330.0 * t)
                            + 0.3 * std::sin(2.0 * kPiD * 880.0 * t));
                        mBuf.setSample(0, i, x);
                        sBuf.setSample(0, i, x);
                        sBuf.setSample(1, i, x);
                    }
                    juce::MidiBuffer midi;
                    monoProc.processBlock(mBuf, midi);
                    stereoProc.processBlock(sBuf, midi);

                    for (int i = 0; i < n; ++i) {
                        const float ml = mBuf.getSample(0, i);
                        const float sl = sBuf.getSample(0, i);
                        const float srSample = sBuf.getSample(1, i);
                        require(std::isfinite(ml) && std::isfinite(sl) && std::isfinite(srSample), "non-finite mono/stereo sample");
                        maxDiff = std::max(maxDiff, static_cast<double>(std::abs(ml - sl)));
                        if (pos + i >= skip) {
                            monoSq += static_cast<double>(ml) * ml;
                            stereoLSq += static_cast<double>(sl) * sl;
                            ++measured;
                        }
                    }
                }

                const float meterL = monoProc.getOutputMeterLeft();
                const float meterR = monoProc.getOutputMeterRight();
                const double meterDiff = std::abs(meterL - meterR);

                // Verify exact dry bypass after settling in mono
                setParameter(monoProc, "bypass", 1.0f);
                double bypassErr = 0.0;
                for (int b = 0; b < 32; ++b) {
                    juce::AudioBuffer<float> bBuf(1, 256);
                    juce::AudioBuffer<float> dryCopy(1, 256);
                    for (int i = 0; i < 256; ++i) {
                        const float x = 0.25f * static_cast<float>(std::sin(2.0 * kPiD * 220.0 * static_cast<double>(b * 256 + i) / sr));
                        bBuf.setSample(0, i, x);
                        dryCopy.setSample(0, i, x);
                    }
                    juce::MidiBuffer midi;
                    monoProc.processBlock(bBuf, midi);
                    if (b >= 16) {
                        for (int i = 0; i < 256; ++i) {
                            const float s = bBuf.getSample(0, i);
                            require(std::isfinite(s), "non-finite sample in mono bypass");
                            bypassErr = std::max(bypassErr, static_cast<double>(std::abs(s - dryCopy.getSample(0, i))));
                        }
                    }
                }

                const double monoRms = std::sqrt(monoSq / std::max(1, measured));
                const double stereoLRms = std::sqrt(stereoLSq / std::max(1, measured));
                const bool ok = (maxDiff < 1.0e-6) && (meterDiff < 1.0e-6) && (bypassErr <= 0.0) && (monoRms < 0.45);
                if (csv) {
                    csv << names[preset] << ',' << static_cast<int>(sr) << ','
                        << std::fixed << std::setprecision(6) << monoRms << ',' << stereoLRms << ','
                        << std::scientific << maxDiff << ',' << std::fixed << meterL << ',' << meterR << ','
                        << std::scientific << meterDiff << ',' << bypassErr << ',' << (ok ? 1 : 0) << '\n';
                }
                require(ok, std::string("mono layout check failed for ") + names[preset].toStdString());
            }
        }

        // Width automation on mono must stay finite, level-consistent, and mirror L/R meters
        {
            Pico2VibeAudioProcessor monoProc;
            juce::AudioProcessor::BusesLayout monoLayout;
            monoLayout.inputBuses.add(juce::AudioChannelSet::mono());
            monoLayout.outputBuses.add(juce::AudioChannelSet::mono());
            require(monoProc.setBusesLayout(monoLayout), "mono layout rejected");
            monoProc.prepareToPlay(48000.0, 128);
            monoProc.setCurrentProgram(3); // Voodoo Wide
            setParameter(monoProc, "noise_amount", 0.0f);
            for (int b = 0; b < 60; ++b) {
                setParameter(monoProc, "stereo_width", 1.35f * static_cast<float>(b % 20) / 19.0f);
                juce::AudioBuffer<float> buf(1, 128);
                for (int i = 0; i < 128; ++i) {
                    buf.setSample(0, i, 0.2f * static_cast<float>(std::sin(2.0 * kPiD * 220.0 * static_cast<double>(b * 128 + i) / 48000.0)));
                }
                juce::MidiBuffer midi;
                monoProc.processBlock(buf, midi);
                for (int i = 0; i < 128; ++i) {
                    require(std::isfinite(buf.getSample(0, i)), "non-finite mono sample during width automation");
                }
                requireNear(monoProc.getOutputMeterLeft(), monoProc.getOutputMeterRight(), 1.0e-6,
                            "mono meters diverged during width automation");
            }
        }

        std::cout << "mono_layout_test passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "mono_layout_test failed: " << e.what() << "\n";
        return 1;
    }
}
