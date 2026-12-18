#include "notch_branch_tracker.hpp"
#define private public
#include "dsp/vibe_core.hpp"
#undef private

#include <array>
#include <cmath>
#include <complex>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {

void require(bool cond, const char* msg) {
    if (!cond) throw std::runtime_error(msg);
}

std::vector<double> make_log_grid(double f0, double f1, int bins) {
    std::vector<double> f(static_cast<size_t>(bins));
    for (int i = 0; i < bins; ++i) {
        f[static_cast<size_t>(i)] = f0 * std::pow(f1 / f0, static_cast<double>(i) / (bins - 1));
    }
    return f;
}

std::vector<double> synth_spectrum(const std::vector<double>& freqs,
                                   const std::vector<std::pair<double, double>>& notches_hz_db) {
    std::vector<double> mag(freqs.size(), 0.0);
    for (size_t i = 0; i < freqs.size(); ++i) {
        const double lf = std::log2(freqs[i]);
        double v = 0.0;
        for (const auto& nd : notches_hz_db) {
            const double d = (lf - std::log2(nd.first)) / 0.14;
            v -= std::abs(nd.second) * std::exp(-0.5 * d * d);
        }
        mag[i] = v;
    }
    return mag;
}

}  // namespace

int main() {
    try {
        using namespace pico2vibe_analysis;
        const auto freqs = make_log_grid(20.0, 20000.0, 1536);

        // Fixture 1: Two non-crossing independent branches (100..200 Hz and 3000..6000 Hz)
        // Aggregate span across all detections is log2(6000/100) = 5.91 oct, whereas each
        // tracked branch MUST report ~1.00 octave.
        {
            NotchBranchTracker tr;
            for (int f = 0; f < 64; ++f) {
                const double ph = static_cast<double>(f) / 64.0;
                const double u = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * ph);
                const double f1 = 100.0 * std::pow(2.0, u);
                const double f2 = 3000.0 * std::pow(2.0, u);
                auto dets = detect_spectrum_minima(freqs, synth_spectrum(freqs, {{f1, -18.0}, {f2, -14.0}}));
                tr.push_frame(f, f * 0.01, ph, dets);
            }
            const auto sum = tr.summarize();
            require(sum.size() == 2, "Fixture 1 expected 2 tracked branches");
            require(std::abs(sum[0].excursion_oct - 1.0) < 0.05, "Fixture 1 branch 1 excursion mismatch");
            require(std::abs(sum[1].excursion_oct - 1.0) < 0.05, "Fixture 1 branch 2 excursion mismatch");
            require(sum[0].tracking_confidence > 0.99 && sum[1].tracking_confidence > 0.99, "Fixture 1 confidence drop");
        }

        // Fixture 2: Appearing and disappearing secondary shallow branch
        {
            NotchBranchTracker tr;
            for (int f = 0; f < 64; ++f) {
                const double ph = static_cast<double>(f) / 64.0;
                std::vector<std::pair<double, double>> spec{{180.0 * std::pow(2.0, 0.5 * std::sin(2.0 * 3.14159 * ph)), -16.0}};
                if (f >= 16 && f < 48) {
                    spec.push_back({1600.0 + 15.0 * (f - 16), -4.5});
                }
                auto dets = detect_spectrum_minima(freqs, synth_spectrum(freqs, spec));
                tr.push_frame(f, f * 0.01, ph, dets);
            }
            const auto sum = tr.summarize();
            require(sum.size() == 2, "Fixture 2 expected 2 branches with intermittent second branch");
            require(sum[0].obs_count == 64 && sum[1].obs_count == 32, "Fixture 2 observation counts mismatch");
        }

        // Fixture 3: Crossing / temporarily merged branches (one sweeps up, one sweeps down cleanly)
        {
            NotchBranchTracker tr;
            for (int f = 0; f < 64; ++f) {
                const double u = static_cast<double>(f) / 63.0;
                const double f1 = 250.0 * std::pow(8.0, u);    // 250 -> 2000 Hz
                const double f2 = 2000.0 / std::pow(8.0, u);   // 2000 -> 250 Hz
                auto dets = detect_spectrum_minima(freqs, synth_spectrum(freqs, {{f1, -15.0}, {f2, -11.0}}));
                tr.push_frame(f, f * 0.01, u, dets);
            }
            const auto sum = tr.summarize(10);
            require(sum.size() == 2, "Fixture 3 should keep 2 identities through brief crossing merge");
            require(sum[0].excursion_oct > 2.5 && sum[1].excursion_oct > 2.5, "Fixture 3 swapped identities across crossing");
        }

        // Fixture 4: Zero minima + sub-threshold tiny ripples (< 1 dB) produce 0 false notches
        {
            NotchBranchTracker tr;
            for (int f = 0; f < 16; ++f) {
                auto dets = detect_spectrum_minima(freqs, synth_spectrum(freqs, {{500.0, -0.4}}));
                tr.push_frame(f, f * 0.01, f / 16.0, dets);
            }
            require(tr.summarize(1).empty(), "Fixture 4 detected sub-threshold ripple as notch");
        }

        // Real Reference 4-stage frozen linear cycle check
        {
            std::array<float, PERIOD> z{}, ol{}, orr{};
            Vibe v(ol.data(), orr.data());
            v.prepare(44100.0f);
            v.set_processing_variant(ProcessingVariant::Reference);
            v.set_nominal_components(true);
            v.set_param(VibeParamId::LfoRateHz, 1.0f);
            v.set_param(VibeParamId::Depth, 0.85f);
            v.set_param(VibeParamId::SweepMin, 0.58f);
            v.set_param(VibeParamId::SweepMax, 0.98f);
            for (int i = 0; i < 44100 * 3; i += PERIOD) v.out(z.data(), z.data(), PERIOD);
            NotchBranchTracker tr;
            for (int f = 0; f < 128; ++f) {
                for (int k = 0; k < 11; ++k) v.out(z.data(), z.data(), PERIOD);
                std::vector<double> mag(freqs.size());
                for (size_t j = 0; j < freqs.size(); ++j) {
                    const std::complex<double> dl = std::polar(1.0, -2.0 * 3.14159265358979323846 * freqs[j] / 44100.0);
                    std::complex<double> h(1.0, 0.0);
                    for (int c = 0; c < 4; ++c) {
                        const auto& a = v.greybox_targets[c];
                        h *= (static_cast<double>(a.b0) + static_cast<double>(a.b1) * dl) / (1.0 + static_cast<double>(a.a1) * dl);
                    }
                    mag[j] = 20.0 * std::log10(std::max(1e-12, std::abs(0.5 + 0.5 * h)));
                }
                tr.push_frame(f, f * (11.0 * PERIOD / 44100.0), v.optical_frame(0).phase, detect_spectrum_minima(freqs, mag));
            }
            const auto sum = tr.summarize(16);
            require(!sum.empty(), "Real Reference frozen probe expected >= 1 tracked branch");
            for (const auto& b : sum) {
                require(std::isfinite(b.geom_mean_hz) && b.min_hz >= 19.0 && b.max_hz <= 20050.0, "Invalid branch summary");
            }
        }

        std::cout << "notch_branch_tracking_test passed (4 synthetic fixtures + real Reference cycle)\n";
        return EXIT_SUCCESS;
    } catch (const std::exception& e) {
        std::cerr << "notch_branch_tracking_test failed: " << e.what() << '\n';
        return EXIT_FAILURE;
    }
}
