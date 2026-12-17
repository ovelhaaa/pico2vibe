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
        std::ofstream bypassCsv;
        std::ofstream tailCsv;
        for (int i = 1; i + 1 < argc; i += 2) {
            if (std::string(argv[i]) == "--csv") bypassCsv.open(argv[i + 1]);
            else if (std::string(argv[i]) == "--tail-csv") tailCsv.open(argv[i + 1]);
        }
        if (bypassCsv) {
            bypassCsv << "case,sample_rate,dry_converge_err,unbypass_obsolete_peak,param_edit_respected,passed\n";
        }
        if (tailCsv) {
            tailCsv << "preset,sample_rate,t60_sec,t80_sec,t96_sec,reported_tail_sec,passed\n";
        }

        for (double sr : { 44100.0, 48000.0, 96000.0 }) {
            Pico2VibeAudioProcessor proc;
            proc.prepareToPlay(sr, 64);
            proc.setCurrentProgram(11); // Psychedelic Slow
            setParameter(proc, "feedback", 0.65f);
            setParameter(proc, "mix", 1.0f);
            setParameter(proc, "noise_amount", 0.0f);

            // 1. Excite high-feedback loop
            for (int b = 0; b < 400; ++b) {
                juce::AudioBuffer<float> buf(2, 64);
                for (int i = 0; i < 64; ++i) {
                    const float x = 0.4f * static_cast<float>(std::sin(2.0 * kPiD * 220.0 * static_cast<double>(b * 64 + i) / sr));
                    buf.setSample(0, i, x);
                    buf.setSample(1, i, x);
                }
                juce::MidiBuffer midi;
                proc.processBlock(buf, midi);
            }

            // 2. Engage bypass and feed loud 1 kHz input during bypass; check convergence to exact dry
            setParameter(proc, "bypass", 1.0f);
            double dryErr = 0.0;
            const int bypassBlocks = static_cast<int>(std::ceil(0.100 * sr / 64.0));
            const int settledStart = static_cast<int>(std::ceil(0.030 * sr / 64.0));
            for (int b = 0; b < bypassBlocks; ++b) {
                juce::AudioBuffer<float> buf(2, 64);
                juce::AudioBuffer<float> dry(2, 64);
                for (int i = 0; i < 64; ++i) {
                    const float x = 0.4f * static_cast<float>(std::sin(2.0 * kPiD * 1000.0 * static_cast<double>(b * 64 + i) / sr));
                    buf.setSample(0, i, x);
                    buf.setSample(1, i, x);
                    dry.setSample(0, i, x);
                    dry.setSample(1, i, x);
                }
                juce::MidiBuffer midi;
                proc.processBlock(buf, midi);
                if (b >= settledStart) {
                    for (int ch = 0; ch < 2; ++ch) {
                        for (int i = 0; i < 64; ++i) {
                            const float s = buf.getSample(ch, i);
                            require(std::isfinite(s), "non-finite sample during settled bypass");
                            dryErr = std::max(dryErr, static_cast<double>(std::abs(s - dry.getSample(ch, i))));
                        }
                    }
                }
            }

            // Edit a musical parameter while bypassed (must take effect on un-bypass)
            setParameter(proc, "depth", 0.25f);
            setParameter(proc, "feedback", 0.10f);

            // 3. Un-bypass onto digital silence: must NOT reproduce obsolete audio!
            setParameter(proc, "bypass", 0.0f);
            double obsoletePeak = 0.0;
            const int silenceBlocks = static_cast<int>(std::ceil(0.150 * sr / 64.0));
            for (int b = 0; b < silenceBlocks; ++b) {
                juce::AudioBuffer<float> buf(2, 64);
                buf.clear();
                juce::MidiBuffer midi;
                proc.processBlock(buf, midi);
                for (int ch = 0; ch < 2; ++ch) {
                    for (int i = 0; i < 64; ++i) {
                        const float s = buf.getSample(ch, i);
                        require(std::isfinite(s), "non-finite sample after un-bypass onto silence");
                        obsoletePeak = std::max(obsoletePeak, static_cast<double>(std::abs(s)));
                    }
                }
            }

            // 4. Verify depth=0.25/feedback=0.10 edit during bypass took effect compared to fresh instance
            Pico2VibeAudioProcessor ref;
            ref.prepareToPlay(sr, 64);
            ref.setCurrentProgram(11);
            setParameter(ref, "depth", 0.25f);
            setParameter(ref, "feedback", 0.10f);
            setParameter(ref, "mix", 1.0f);
            setParameter(ref, "noise_amount", 0.0f);

            double sumProc = 0.0, sumRef = 0.0;
            for (int b = 0; b < 500; ++b) {
                juce::AudioBuffer<float> b1(2, 64), b2(2, 64);
                for (int i = 0; i < 64; ++i) {
                    const float x = 0.2f * static_cast<float>(std::sin(2.0 * kPiD * 220.0 * static_cast<double>(b * 64 + i) / sr));
                    b1.setSample(0, i, x); b1.setSample(1, i, x);
                    b2.setSample(0, i, x); b2.setSample(1, i, x);
                }
                juce::MidiBuffer midi;
                proc.processBlock(b1, midi);
                ref.processBlock(b2, midi);
                if (b >= 300) {
                    for (int i = 0; i < 64; ++i) {
                        const float p0 = b1.getSample(0, i);
                        const float p1 = b1.getSample(1, i);
                        const float r0 = b2.getSample(0, i);
                        const float r1 = b2.getSample(1, i);
                        require(std::isfinite(p0) && std::isfinite(p1) && std::isfinite(r0) && std::isfinite(r1),
                                "non-finite sample after bypass resume");
                        sumProc += static_cast<double>(p0) * p0;
                        sumRef += static_cast<double>(r0) * r0;
                    }
                }
            }
            const double rmsRatio = std::sqrt(sumProc / std::max(1.0e-20, sumRef));
            const bool paramRespected = (rmsRatio > 0.85 && rmsRatio < 1.15);
            const bool ok = (dryErr <= 0.0) && (obsoletePeak < 1.0e-6) && paramRespected;
            if (bypassCsv) {
                bypassCsv << "high_fb_bypass_and_resume," << static_cast<int>(sr) << ','
                          << std::scientific << dryErr << ',' << obsoletePeak << ','
                          << (paramRespected ? 1 : 0) << ',' << (ok ? 1 : 0) << '\n';
            }
            require(ok, "bypass transition / obsolete audio check failed at sr=" + std::to_string(static_cast<int>(sr)));
        }

        // Global bypass & quality across A/B and preset recall
        {
            Pico2VibeAudioProcessor proc;
            setParameter(proc, "bypass", 1.0f);
            setParameter(proc, "quality", 0.0f);
            proc.selectComparisonSlot(1);
            requireNear(getParameterValue(proc, "bypass"), 1.0f, 0.0, "A/B altered global bypass");
            requireNear(getParameterValue(proc, "quality"), 0.0f, 0.0, "A/B altered global quality");
            proc.setCurrentProgram(5);
            requireNear(getParameterValue(proc, "bypass"), 1.0f, 0.0, "preset altered global bypass");
            requireNear(getParameterValue(proc, "quality"), 0.0f, 0.0, "preset altered global quality");
        }

        // Tail decay measurements across all 12 factory presets + worst-case feedback=0.65 (noise=0)
        const auto names = Pico2VibeAudioProcessor::factoryPresetNames();
        for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 }) {
            for (int p = -1; p < names.size(); ++p) {
                Pico2VibeAudioProcessor proc;
                proc.prepareToPlay(sr, 64);
                setParameter(proc, "quality", 2.0f);
                if (p >= 0) {
                    proc.setCurrentProgram(p);
                } else {
                    proc.setCurrentProgram(11);
                    setParameter(proc, "feedback", 0.65f);
                    setParameter(proc, "mix", 1.0f);
                    setParameter(proc, "pre_hpf_hz", 8.0f);
                }
                setParameter(proc, "noise_amount", 0.0f);

                const int exciteBlocks = static_cast<int>(std::llround(0.5 * sr / 64.0));
                for (int b = 0; b < exciteBlocks; ++b) {
                    juce::AudioBuffer<float> buf(2, 64);
                    for (int i = 0; i < 64; ++i) {
                        const double t = static_cast<double>(b * 64 + i) / sr;
                        const float x = 0.5f * static_cast<float>(std::sin(2.0 * kPiD * 180.0 * t))
                                      + 0.3f * static_cast<float>(std::sin(2.0 * kPiD * 620.0 * t));
                        buf.setSample(0, i, x);
                        buf.setSample(1, i, x);
                    }
                    juce::MidiBuffer midi;
                    proc.processBlock(buf, midi);
                }

                const int tailSamples = static_cast<int>(std::llround(5.0 * sr));
                int last60 = -1, last80 = -1, last96 = -1;
                for (int pos = 0; pos < tailSamples; pos += 64) {
                    const int n = std::min(64, tailSamples - pos);
                    juce::AudioBuffer<float> buf(2, n);
                    buf.clear();
                    juce::MidiBuffer midi;
                    proc.processBlock(buf, midi);
                    for (int i = 0; i < n; ++i) {
                        const float l = buf.getSample(0, i);
                        const float r = buf.getSample(1, i);
                        require(std::isfinite(l) && std::isfinite(r), "non-finite tail sample");
                        const float a = std::max(std::abs(l), std::abs(r));
                        if (a > 1.0e-3f) last60 = pos + i;
                        if (a > 1.0e-4f) last80 = pos + i;
                        if (a > 1.58489e-5f) last96 = pos + i;
                    }
                }
                const double t60 = (last60 + 1) / sr;
                const double t80 = (last80 + 1) / sr;
                const double t96 = (last96 + 1) / sr;
                const double reported = proc.getTailLengthSeconds();
                const bool ok = (t96 <= reported);
                if (tailCsv) {
                    tailCsv << (p < 0 ? juce::String("WORST_CASE_FB65_HPF8") : names[p]) << ','
                            << static_cast<int>(sr) << ',' << std::fixed << std::setprecision(4)
                            << t60 << ',' << t80 << ',' << t96 << ',' << reported << ',' << (ok ? 1 : 0) << '\n';
                }
                require(ok, "measured -96 dBFS tail exceeded reported getTailLengthSeconds()");
            }
        }

        std::cout << "bypass_transition_test passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "bypass_transition_test failed: " << e.what() << "\n";
        return 1;
    }
}
