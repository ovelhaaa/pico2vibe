#include "TestHarness.h"

#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <vector>

namespace {

using namespace pico2vibe::test;

struct TransitionMetrics {
    double preMaxDelta = 0.0;
    double transitionMaxDelta = 0.0;
    double controlMaxDelta = 0.0;
    double transitionWindowRms = 0.0;
    double peakOutput = 0.0;
    double finalTransportPhase = -1.0;
    int fadeBlocksObserved = 0;
    double maxFadeActivePhaseErr = 0.0;
    double maxFadeIncomingPhaseErr = 0.0;
    double maxPostFadePhaseErr = 0.0;
};

enum class InputSignal { Sine220, ChordMultitone, Silence };

void fillInputBuffer(juce::AudioBuffer<float>& buf, InputSignal sig, int64_t sampleOffset, double sr) {
    const int n = buf.getNumSamples();
    for (int i = 0; i < n; ++i) {
        const double t = static_cast<double>(sampleOffset + i) / sr;
        float x = 0.0f;
        if (sig == InputSignal::Sine220) {
            x = 0.25f * static_cast<float>(std::sin(2.0 * kPiD * 220.0 * t));
        } else if (sig == InputSignal::ChordMultitone) {
            x = 0.10f * static_cast<float>(
                std::sin(2.0 * kPiD * 146.83 * t)
                + 0.70 * std::sin(2.0 * kPiD * 220.0 * t)
                + 0.45 * std::sin(2.0 * kPiD * 329.63 * t)
                + 0.30 * std::sin(2.0 * kPiD * 1174.66 * t));
        }
        buf.setSample(0, i, x);
        if (buf.getNumChannels() > 1) buf.setSample(1, i, x);
    }
}

TransitionMetrics measurePresetSwitch(int fromPreset,
                                        int toPreset,
                                        InputSignal sig,
                                        float extraFeedback = -1.0f,
                                        bool bypassed = false,
                                        bool withPlayHead = false) {
    constexpr double sr = 48000.0;
    constexpr int bs = 128;
    constexpr int switchBlock = 200;
    constexpr int totalBlocks = 320;

    SimPlayHead ph;
    Pico2VibeAudioProcessor proc;
    Pico2VibeAudioProcessor controlProc;
    if (withPlayHead) {
        proc.setPlayHead(&ph);
        controlProc.setPlayHead(&ph);
    }
    proc.prepareToPlay(sr, bs);
    controlProc.prepareToPlay(sr, bs);
    setParameter(proc, "quality", 2.0f);
    setParameter(controlProc, "quality", 2.0f);
    proc.setCurrentProgram(fromPreset);
    controlProc.setCurrentProgram(fromPreset);
    if (extraFeedback >= 0.0f) {
        setParameter(proc, "feedback", extraFeedback);
        setParameter(controlProc, "feedback", extraFeedback);
    }
    setParameter(proc, "noise_amount", 0.0f);
    setParameter(controlProc, "noise_amount", 0.0f);
    if (bypassed) {
        setParameter(proc, "bypass", 1.0f);
        setParameter(controlProc, "bypass", 1.0f);
    }

    if (withPlayHead) {
        setParameter(proc, "tempo_sync", 1.0f);
        setParameter(proc, "phase_lock", 1.0f);
        setParameter(proc, "drift_amount", 0.0f);
        setParameter(controlProc, "tempo_sync", 1.0f);
        setParameter(controlProc, "phase_lock", 1.0f);
        setParameter(controlProc, "drift_amount", 0.0f);
    }

    TransitionMetrics m {};
    float prevL = 0.0f, prevR = 0.0f;
    float ctrlPrevL = 0.0f, ctrlPrevR = 0.0f;
    double winSq = 0.0;
    int winCount = 0;

    for (int b = 0; b < totalBlocks; ++b) {
        if (withPlayHead) {
            const double ppq = (static_cast<double>(b * bs) / sr) * (120.0 / 60.0);
            ph.set(120.0, ppq, true);
        }
        if (b == switchBlock) {
            if (withPlayHead) {
                setParameter(proc, "voicing", static_cast<float>(toPreset));
            } else {
                proc.setCurrentProgram(toPreset);
            }
            if (extraFeedback >= 0.0f) setParameter(proc, "feedback", extraFeedback);
            setParameter(proc, "noise_amount", 0.0f);
        }

        juce::AudioBuffer<float> buf(2, bs);
        juce::AudioBuffer<float> ctrlBuf(2, bs);
        fillInputBuffer(buf, sig, static_cast<int64_t>(b) * bs, sr);
        fillInputBuffer(ctrlBuf, sig, static_cast<int64_t>(b) * bs, sr);
        juce::MidiBuffer midi;
        proc.processBlock(buf, midi);
        controlProc.processBlock(ctrlBuf, midi);

        for (int i = 0; i < bs; ++i) {
            const float l = buf.getSample(0, i);
            const float r = buf.getSample(1, i);
            const float cl = ctrlBuf.getSample(0, i);
            const float cr = ctrlBuf.getSample(1, i);
            require(std::isfinite(l) && std::isfinite(r) && std::isfinite(cl) && std::isfinite(cr),
                    "non-finite sample during transition");
            const double d = std::max(std::abs(l - prevL), std::abs(r - prevR));
            const double cd = std::max(std::abs(cl - ctrlPrevL), std::abs(cr - ctrlPrevR));
            m.peakOutput = std::max(m.peakOutput, std::max(static_cast<double>(std::abs(l)), static_cast<double>(std::abs(r))));
            if (b >= switchBlock - 32 && b < switchBlock) {
                m.preMaxDelta = std::max(m.preMaxDelta, d);
            } else if (b >= switchBlock && b < switchBlock + 16) {
                m.transitionMaxDelta = std::max(m.transitionMaxDelta, d);
                m.controlMaxDelta = std::max(m.controlMaxDelta, cd);
                winSq += 0.5 * (static_cast<double>(l) * l + static_cast<double>(r) * r);
                ++winCount;
            }
            prevL = l;
            prevR = r;
            ctrlPrevL = cl;
            ctrlPrevR = cr;
        }
        if (withPlayHead) {
            const double blockStartPpq = (static_cast<double>(b * bs) / sr) * (120.0 / 60.0);
            double expectedEndPhase = blockStartPpq + static_cast<double>(bs - 1) * (120.0 / (60.0 * sr));
            expectedEndPhase -= std::floor(expectedEndPhase);
            const float activeP = proc.getActiveDspPhaseForTesting();
            const float incomingP = proc.getIncomingDspPhaseForTesting();
            if (b >= switchBlock && incomingP >= 0.0f) {
                ++m.fadeBlocksObserved;
                m.maxFadeActivePhaseErr = std::max(m.maxFadeActivePhaseErr, circularPhaseDiff(activeP, expectedEndPhase));
                m.maxFadeIncomingPhaseErr = std::max(m.maxFadeIncomingPhaseErr, circularPhaseDiff(incomingP, expectedEndPhase));
            } else if (b > switchBlock + 20) {
                require(incomingP < 0.0f, "voicing crossfade failed to complete");
                m.maxPostFadePhaseErr = std::max(m.maxPostFadePhaseErr, circularPhaseDiff(activeP, expectedEndPhase));
            }
        }
    }
    m.transitionWindowRms = std::sqrt(winSq / std::max(1, winCount));
    m.finalTransportPhase = proc.getTransportPhase();
    return m;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        juce::ScopedJuceInitialiser_GUI juceInit;
        std::ofstream csv;
        if (argc > 2 && std::string(argv[1]) == "--csv") {
            csv.open(argv[2]);
            csv << "case,pre_max_delta,transition_max_delta,control_max_delta,window_rms,peak_output,passed\n";
        }

        auto logCase = [&](const std::string& name, const TransitionMetrics& m, bool ok) {
            if (csv) {
                csv << name << ',' << std::fixed << std::setprecision(6)
                    << m.preMaxDelta << ',' << m.transitionMaxDelta << ','
                    << m.controlMaxDelta << ',' << m.transitionWindowRms << ','
                    << m.peakOutput << ',' << (ok ? 1 : 0) << '\n';
            }
            std::cout << name << " pre_delta=" << m.preMaxDelta
                      << " trans_delta=" << m.transitionMaxDelta
                      << " ctrl_delta=" << m.controlMaxDelta
                      << " peak=" << m.peakOutput << "\n";
            require(ok, name + " failed transition check");
        };

        // 1. Key cross-voicing preset transitions vs continuous control
        struct Pair { int from; int to; const char* label; };
        const Pair pairs[] = {
            { 0, 3, "ClassicUniVibe->VoodooWide" },
            { 0, 5, "ClassicUniVibe->ClassicVibrato" },
            { 6, 4, "HendrixDeep->ModernHiFi" },
            { 11, 8, "PsychedelicSlow->RotaryFast" },
        };
        for (const auto& p : pairs) {
            const auto m = measurePresetSwitch(p.from, p.to, InputSignal::Sine220);
            // Smooth crossfade avoids the ~0.22 click jump seen on baseline HendrixDeep->ModernHiFi.
            const bool ok = (m.transitionMaxDelta < std::max(0.035, 3.0 * m.controlMaxDelta)) && (m.peakOutput < 1.25);
            logCase(std::string(p.label) + "_sine", m, ok);

            const auto mc = measurePresetSwitch(p.from, p.to, InputSignal::ChordMultitone);
            const bool okc = (mc.transitionMaxDelta < std::max(0.06, 3.0 * mc.controlMaxDelta)) && (mc.peakOutput < 1.25);
            logCase(std::string(p.label) + "_chord", mc, okc);
        }

        // 2. High feedback transition
        {
            const auto m = measurePresetSwitch(6, 4, InputSignal::Sine220, 0.65f);
            const bool ok = (m.transitionMaxDelta < std::max(0.05, 3.0 * m.controlMaxDelta)) && (m.peakOutput < 1.25);
            logCase("high_feedback_HendrixDeep->ModernHiFi", m, ok);
        }

        // 3. Silence transition remains silent
        {
            const auto m = measurePresetSwitch(0, 6, InputSignal::Silence);
            logCase("silence_transition", m, m.peakOutput < 1.0e-6 && m.transitionMaxDelta < 1.0e-6);
        }

        // 4. Bypassed transition remains exact dry
        {
            const auto m = measurePresetSwitch(6, 4, InputSignal::Sine220, -1.0f, true);
            logCase("bypassed_transition", m, m.transitionMaxDelta <= 1.25 * m.controlMaxDelta + 1.0e-4);
        }

        // 5. Same-voicing preset/parameter edit does not jump
        {
            Pico2VibeAudioProcessor proc;
            proc.prepareToPlay(48000.0, 128);
            setParameter(proc, "noise_amount", 0.0f);
            TransitionMetrics m {};
            float prev = 0.0f;
            for (int b = 0; b < 240; ++b) {
                if (b == 120) {
                    setParameter(proc, "depth", 0.35f);
                    setParameter(proc, "mix", 0.80f);
                }
                juce::AudioBuffer<float> buf(2, 128);
                fillInputBuffer(buf, InputSignal::Sine220, static_cast<int64_t>(b) * 128, 48000.0);
                juce::MidiBuffer midi;
                proc.processBlock(buf, midi);
                for (int i = 0; i < 128; ++i) {
                    const float l = buf.getSample(0, i);
                    const float r = buf.getSample(1, i);
                    require(std::isfinite(l) && std::isfinite(r), "non-finite sample during same-voicing edit");
                    const double d = std::abs(l - prev);
                    m.peakOutput = std::max(m.peakOutput, static_cast<double>(std::abs(l)));
                    if (b >= 120 && b < 128) m.transitionMaxDelta = std::max(m.transitionMaxDelta, d);
                    prev = l;
                }
            }
            logCase("same_voicing_edit", m, m.transitionMaxDelta < 0.025);
        }

        // 6. All 12 factory presets and all 16 voicings + rapid A/B + mid-fade reversal + retarget
        {
            Pico2VibeAudioProcessor proc;
            proc.prepareToPlay(48000.0, 128);
            double peakAll = 0.0;
            for (int preset = 0; preset < Pico2VibeAudioProcessor::customProgramIndex(); ++preset) {
                proc.setCurrentProgram(preset);
                setParameter(proc, "noise_amount", 0.0f);
                for (int blk = 0; blk < 4; ++blk) {
                    juce::AudioBuffer<float> buf(2, 128);
                    fillInputBuffer(buf, InputSignal::ChordMultitone, static_cast<int64_t>(preset * 4 + blk) * 128, 48000.0);
                    juce::MidiBuffer midi;
                    proc.processBlock(buf, midi);
                    for (int ch = 0; ch < 2; ++ch) {
                        for (int i = 0; i < 128; ++i) {
                            const float s = buf.getSample(ch, i);
                            require(std::isfinite(s), "non-finite factory transition");
                            peakAll = std::max(peakAll, static_cast<double>(std::abs(s)));
                        }
                    }
                }
            }
            for (int v = 0; v < Pico2VibeAudioProcessor::voicingChoices().size(); ++v) {
                setParameter(proc, "voicing", static_cast<float>(v));
                juce::AudioBuffer<float> buf(2, 128);
                fillInputBuffer(buf, InputSignal::Sine220, static_cast<int64_t>(v) * 128, 48000.0);
                juce::MidiBuffer midi;
                proc.processBlock(buf, midi);
                for (int ch = 0; ch < 2; ++ch) {
                    for (int i = 0; i < 128; ++i) {
                        require(std::isfinite(buf.getSample(ch, i)), "non-finite voicing transition");
                    }
                }
            }
            // Rapid A/B + mid-fade reversal + retarget
            proc.setCurrentProgram(0);
            proc.selectComparisonSlot(1);
            proc.setCurrentProgram(6);
            for (int step = 0; step < 30; ++step) {
                proc.selectComparisonSlot(step % 2);
                juce::AudioBuffer<float> buf(2, 128);
                fillInputBuffer(buf, InputSignal::Sine220, static_cast<int64_t>(step) * 128, 48000.0);
                juce::MidiBuffer midi;
                proc.processBlock(buf, midi);
                for (int ch = 0; ch < 2; ++ch) {
                    for (int i = 0; i < 128; ++i) {
                        const float s = buf.getSample(ch, i);
                        require(std::isfinite(s) && std::abs(s) < 1.3f, "rapid A/B instability");
                    }
                }
            }
            // Verify quality & bypass remain global across A/B
            setParameter(proc, "quality", 2.0f);
            setParameter(proc, "bypass", 1.0f);
            proc.selectComparisonSlot(0);
            requireNear(getParameterValue(proc, "quality"), 2.0f, 0.0, "A/B failed to preserve global quality");
            requireNear(getParameterValue(proc, "bypass"), 1.0f, 0.0, "A/B failed to preserve global bypass");

            // Verify zero-sample mid-fade reversal cancels cleanly without lingering fade
            setParameter(proc, "bypass", 0.0f);
            setParameter(proc, "voicing", 0.0f);
            for (int b = 0; b < 4; ++b) {
                juce::AudioBuffer<float> buf(2, 128);
                fillInputBuffer(buf, InputSignal::Sine220, static_cast<int64_t>(b) * 128, 48000.0);
                juce::MidiBuffer midi;
                proc.processBlock(buf, midi);
            }
            juce::AudioBuffer<float> zeroBuf(2, 0);
            juce::MidiBuffer emptyMidi;
            setParameter(proc, "voicing", 6.0f);
            proc.processBlock(zeroBuf, emptyMidi);
            require(proc.getIncomingDspPhaseForTesting() >= 0.0f, "expected pending crossfade after voicing change");
            setParameter(proc, "voicing", 0.0f);
            proc.processBlock(zeroBuf, emptyMidi);
            require(proc.getIncomingDspPhaseForTesting() < 0.0f, "zero-sample reversal failed to cancel fade");
        }

        // 7. Loading project/preset BEFORE first playback must NOT crossfade from default preset
        {
            Pico2VibeAudioProcessor loaded;
            loaded.prepareToPlay(48000.0, 128);
            loaded.setCurrentProgram(6); // Hendrix Deep
            setParameter(loaded, "noise_amount", 0.0f);

            Pico2VibeAudioProcessor reference;
            reference.setCurrentProgram(6);
            setParameter(reference, "noise_amount", 0.0f);
            reference.prepareToPlay(48000.0, 128);

            juce::AudioBuffer<float> b1(2, 256), b2(2, 256);
            fillInputBuffer(b1, InputSignal::Sine220, 0, 48000.0);
            fillInputBuffer(b2, InputSignal::Sine220, 0, 48000.0);
            juce::MidiBuffer m1, m2;
            loaded.processBlock(b1, m1);
            reference.processBlock(b2, m2);

            double maxDiff = 0.0;
            for (int ch = 0; ch < 2; ++ch) {
                for (int i = 0; i < 256; ++i) {
                    const float s1 = b1.getSample(ch, i);
                    const float s2 = b2.getSample(ch, i);
                    require(std::isfinite(s1) && std::isfinite(s2), "non-finite sample during pre-playback load check");
                    maxDiff = std::max(maxDiff, static_cast<double>(std::abs(s1 - s2)));
                }
            }
            require(maxDiff < 1.0e-6, "pre-playback preset load triggered unwanted crossfade from default preset");
        }

        // 8. Transport sync coherence during transition (DSP phase during fade & after completion)
        {
            const auto mt = measurePresetSwitch(0, 6, InputSignal::Sine220, -1.0f, false, true);
            require(mt.finalTransportPhase >= 0.0 && mt.finalTransportPhase < 1.0,
                    "transport phase lost coherence across preset transition");
            require(mt.fadeBlocksObserved > 0, "did not observe active crossfade blocks");
            require(mt.maxFadeActivePhaseErr < 1.0e-4 && mt.maxFadeIncomingPhaseErr < 1.0e-4,
                    "DSP active/incoming slot phase diverged during voicing crossfade");
            require(mt.maxPostFadePhaseErr < 1.0e-4,
                    "DSP phase diverged after voicing crossfade completed");
        }

        std::cout << "preset_transition_test passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "preset_transition_test failed: " << e.what() << "\n";
        return 1;
    }
}
