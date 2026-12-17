#include "dsp/vibe_core.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

enum class SignalKind { Silence, Sine, Impulse, Multitone };

const char* signalName(SignalKind k) {
    switch (k) {
        case SignalKind::Silence: return "silence";
        case SignalKind::Sine: return "sine";
        case SignalKind::Impulse: return "impulse";
        case SignalKind::Multitone: return "multitone";
        default: return "unknown";
    }
}

const char* qualityName(VibeQualityMode q) {
    switch (q) {
        case VibeQualityMode::Eco: return "eco";
        case VibeQualityMode::Standard: return "standard";
        case VibeQualityMode::High: return "high";
        default: return "unknown";
    }
}

struct SequenceCase {
    const char* label;
    std::vector<VibeQualityMode> modes;
};

void fillSignal(SignalKind kind, float sr, int sampleOffset, bool stereoDiff,
                std::array<float, PERIOD>& inL, std::array<float, PERIOD>& inR, int n) {
    for (int i = 0; i < n; ++i) {
        const int idx = sampleOffset + i;
        const float t = static_cast<float>(idx) / sr;
        float xl = 0.0f, xr = 0.0f;
        switch (kind) {
            case SignalKind::Silence:
                break;
            case SignalKind::Sine:
                xl = 0.25f * std::sin(2.0f * kPi * 220.0f * t);
                xr = stereoDiff ? 0.25f * std::sin(2.0f * kPi * 330.0f * t) : xl;
                break;
            case SignalKind::Impulse:
                xl = (idx == 0) ? 0.8f : 0.0f;
                xr = stereoDiff ? ((idx == 3) ? -0.7f : 0.0f) : xl;
                break;
            case SignalKind::Multitone:
                xl = 0.10f * (std::sin(2.0f * kPi * 190.0f * t)
                            + 0.7f * std::sin(2.0f * kPi * 680.0f * t)
                            + 0.4f * std::sin(2.0f * kPi * 2310.0f * t));
                xr = stereoDiff
                    ? 0.10f * (std::sin(2.0f * kPi * 240.0f * t)
                             + 0.7f * std::sin(2.0f * kPi * 810.0f * t)
                             + 0.4f * std::sin(2.0f * kPi * 2900.0f * t))
                    : xl;
                break;
        }
        inL[static_cast<size_t>(i)] = xl;
        inR[static_cast<size_t>(i)] = xr;
    }
}

void verifySameModeNoOp() {
    for (auto q : { VibeQualityMode::Eco, VibeQualityMode::Standard, VibeQualityMode::High }) {
        std::array<float, PERIOD> inL{}, inR{}, outLA{}, outRA{}, outLB{}, outRB{};
        Vibe a(outLA.data(), outRA.data());
        Vibe b(outLB.data(), outRB.data());
        a.prepare(48000.0f);
        b.prepare(48000.0f);
        a.set_quality_mode(q);
        b.set_quality_mode(q);
        a.reseed(1u);
        b.reseed(1u);

        for (int blk = 0; blk < 200; ++blk) {
            fillSignal(SignalKind::Multitone, 48000.0f, blk * PERIOD, true, inL, inR, PERIOD);
            if (blk == 50 || blk == 100 || blk == 150) {
                b.set_quality_mode(q); // Switching to already active quality must be exact no-op.
            }
            a.out(inL.data(), inR.data(), PERIOD);
            b.out(inL.data(), inR.data(), PERIOD);
            for (int i = 0; i < PERIOD; ++i) {
                if (outLA[static_cast<size_t>(i)] != outLB[static_cast<size_t>(i)]
                    || outRA[static_cast<size_t>(i)] != outRB[static_cast<size_t>(i)]) {
                    throw std::runtime_error("Switching to already active quality mode altered output");
                }
            }
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    try {
        std::ofstream csv;
        if (argc > 2 && std::string(argv[1]) == "--csv") {
            csv.open(argv[2]);
            csv << "sample_rate,sequence,signal,feedback,stereo,peak_post_switch,dc_post_switch,optical_temp_delta,lfo_phase_delta,passed\n";
        }

        verifySameModeNoOp();

        const std::vector<SequenceCase> sequences = {
            { "H_S_H", { VibeQualityMode::High, VibeQualityMode::Standard, VibeQualityMode::High } },
            { "H_E_H", { VibeQualityMode::High, VibeQualityMode::Eco, VibeQualityMode::High } },
            { "E_H_S", { VibeQualityMode::Eco, VibeQualityMode::High, VibeQualityMode::Standard } },
            { "S_H_E", { VibeQualityMode::Standard, VibeQualityMode::High, VibeQualityMode::Eco } },
            { "RAPID", { VibeQualityMode::High, VibeQualityMode::Eco, VibeQualityMode::High, VibeQualityMode::Standard, VibeQualityMode::High, VibeQualityMode::Eco, VibeQualityMode::High } },
        };

        int totalChecks = 0;
        for (float sr : { 44100.0f, 48000.0f, 96000.0f, 192000.0f }) {
            for (const auto& seq : sequences) {
                for (SignalKind sig : { SignalKind::Silence, SignalKind::Sine, SignalKind::Impulse, SignalKind::Multitone }) {
                    for (float fb : { 0.0f, 0.48f }) {
                        for (bool stereo : { false, true }) {
                            std::array<float, PERIOD> inL{}, inR{}, outL{}, outR{};
                            Vibe vibe(outL.data(), outR.data());
                            vibe.prepare(sr);
                            vibe.set_voicing(VibeVoicing::ClassicChorus);
                            vibe.set_param(VibeParamId::Feedback, fb);
                            vibe.set_param(VibeParamId::NoiseAmount, 0.0f);
                            vibe.reseed(1u);

                            VibeOutputConditioner cond;
                            cond.reset(sr, 0xC001C0DEu);

                            double maxTempDelta = 0.0;
                            double maxPhaseDelta = 0.0;
                            double peakPost = 0.0;
                            double dcAccum = 0.0;
                            int dcCount = 0;

                            if (std::string(seq.label) == "RAPID") {
                                // Rapidly switch every 7 samples across active signal then silence
                                const int activeSamples = static_cast<int>(sr * 0.1f);
                                int pos = 0;
                                size_t mIdx = 0;
                                while (pos < activeSamples) {
                                    const int n = std::min(7, activeSamples - pos);
                                    fillSignal(sig, sr, pos, stereo, inL, inR, n);
                                    const float tempBefore = vibe.optical_frame(0).brightness;
                                    const float phaseBefore = vibe.lfo_phase();
                                    vibe.set_quality_mode(seq.modes[mIdx % seq.modes.size()]);
                                    maxTempDelta = std::max(maxTempDelta, static_cast<double>(std::abs(vibe.optical_frame(0).brightness - tempBefore)));
                                    maxPhaseDelta = std::max(maxPhaseDelta, static_cast<double>(std::abs(vibe.lfo_phase() - phaseBefore)));
                                    vibe.out(inL.data(), inR.data(), n);
                                    for (int i = 0; i < n; ++i) {
                                        float l = 0.0f, r = 0.0f;
                                        cond.process_frame(outL[static_cast<size_t>(i)], outR[static_cast<size_t>(i)], &l, &r);
                                        if (!std::isfinite(l) || !std::isfinite(r)) {
                                            throw std::runtime_error("Non-finite output during rapid quality transition");
                                        }
                                    }
                                    pos += n;
                                    ++mIdx;
                                }
                            } else {
                                // Phase 0: 0.25s active signal in mode[0]
                                const int seg0 = static_cast<int>(sr * 0.25f);
                                for (int pos = 0; pos < seg0; pos += PERIOD) {
                                    const int n = std::min<int>(PERIOD, seg0 - pos);
                                    vibe.set_quality_mode(seq.modes[0]);
                                    fillSignal(sig, sr, pos, stereo, inL, inR, n);
                                    vibe.out(inL.data(), inR.data(), n);
                                    for (int i = 0; i < n; ++i) {
                                        float l = 0.0f, r = 0.0f;
                                        cond.process_frame(outL[static_cast<size_t>(i)], outR[static_cast<size_t>(i)], &l, &r);
                                        if (!std::isfinite(l) || !std::isfinite(r)) {
                                            throw std::runtime_error("Non-finite output in phase 0");
                                        }
                                    }
                                }

                                // Switch to mode[1] + 2.5s silence (lets feedback & DC blocker settle cleanly)
                                const float tempBefore1 = vibe.optical_frame(0).brightness;
                                const float phaseBefore1 = vibe.lfo_phase();
                                vibe.set_quality_mode(seq.modes[1]);
                                maxTempDelta = std::max(maxTempDelta, static_cast<double>(std::abs(vibe.optical_frame(0).brightness - tempBefore1)));
                                maxPhaseDelta = std::max(maxPhaseDelta, static_cast<double>(std::abs(vibe.lfo_phase() - phaseBefore1)));

                                const int seg1 = static_cast<int>(sr * 2.5f);
                                std::fill(inL.begin(), inL.end(), 0.0f);
                                std::fill(inR.begin(), inR.end(), 0.0f);
                                for (int pos = 0; pos < seg1; pos += PERIOD) {
                                    const int n = std::min<int>(PERIOD, seg1 - pos);
                                    vibe.out(inL.data(), inR.data(), n);
                                    for (int i = 0; i < n; ++i) {
                                        float l = 0.0f, r = 0.0f;
                                        cond.process_frame(outL[static_cast<size_t>(i)], outR[static_cast<size_t>(i)], &l, &r);
                                        if (!std::isfinite(l) || !std::isfinite(r)) {
                                            throw std::runtime_error("Non-finite output in silence phase");
                                        }
                                    }
                                }

                                // Switch to mode[2] + 0.25s silence (check no historical audio reappears)
                                const float tempBefore2 = vibe.optical_frame(0).brightness;
                                const float phaseBefore2 = vibe.lfo_phase();
                                vibe.set_quality_mode(seq.modes[2]);
                                maxTempDelta = std::max(maxTempDelta, static_cast<double>(std::abs(vibe.optical_frame(0).brightness - tempBefore2)));
                                maxPhaseDelta = std::max(maxPhaseDelta, static_cast<double>(std::abs(vibe.lfo_phase() - phaseBefore2)));

                                const int seg2 = static_cast<int>(sr * 0.25f);
                                for (int pos = 0; pos < seg2; pos += PERIOD) {
                                    const int n = std::min<int>(PERIOD, seg2 - pos);
                                    vibe.out(inL.data(), inR.data(), n);
                                    for (int i = 0; i < n; ++i) {
                                        float l = 0.0f, r = 0.0f;
                                        cond.process_frame(outL[static_cast<size_t>(i)], outR[static_cast<size_t>(i)], &l, &r);
                                        if (!std::isfinite(l) || !std::isfinite(r)) {
                                            throw std::runtime_error("Non-finite output after transition");
                                        }
                                        peakPost = std::max(peakPost, std::max(static_cast<double>(std::abs(l)), static_cast<double>(std::abs(r))));
                                        dcAccum += 0.5 * (static_cast<double>(l) + static_cast<double>(r));
                                        ++dcCount;
                                    }
                                }
                            }

                            const double dcMean = (dcCount > 0) ? (dcAccum / dcCount) : 0.0;
                            const bool silencePass = (std::string(seq.label) == "RAPID") || (peakPost < 1.0e-6 && std::abs(dcMean) < 1.0e-7);
                            const bool optPass = (maxTempDelta == 0.0 && maxPhaseDelta == 0.0);
                            const bool ok = silencePass && optPass;
                            if (csv) {
                                csv << static_cast<int>(sr) << ',' << seq.label << ','
                                    << signalName(sig) << ',' << fb << ',' << (stereo ? 1 : 0) << ','
                                    << std::scientific << std::setprecision(4) << peakPost << ','
                                    << dcMean << ',' << maxTempDelta << ',' << maxPhaseDelta << ','
                                    << (ok ? 1 : 0) << '\n';
                            }
                            if (!ok) {
                                throw std::runtime_error(
                                    std::string("Matrix failure sr=") + std::to_string(static_cast<int>(sr))
                                    + " seq=" + seq.label + " sig=" + signalName(sig)
                                    + " peakPost=" + std::to_string(peakPost));
                            }
                            ++totalChecks;
                        }
                    }
                }
            }
        }

        std::cout << "quality_transition_test passed: " << totalChecks << " matrix scenarios verified (same-mode no-op="
                  << qualityName(VibeQualityMode::High) << ")\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "quality_transition_test failed: " << e.what() << "\n";
        return 1;
    }
}
