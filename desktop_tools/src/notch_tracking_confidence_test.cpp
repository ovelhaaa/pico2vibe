#include "notch_branch_tracker.hpp"
#include "notch_cycle_scheduler.hpp"
#include "optical_calibrations.hpp"

#include <array>
#include <cmath>
#include <complex>
#include <iostream>
#include <vector>

namespace {

using namespace pico2vibe_analysis;

constexpr double kPiD = 3.14159265358979323846;

DetectedMinimum make_det(double hz, double depth_db = -18.0, double prom_db = 12.0, bool near_b = false) {
    DetectedMinimum d;
    d.freq_hz = hz;
    d.log2_f = std::log2(hz);
    d.depth_db = depth_db;
    d.prominence_db = prom_db;
    d.bw_oct = 0.45;
    d.near_boundary = near_b;
    return d;
}

std::complex<double> eval_cascade(const std::array<GreyBoxStageCoefficients, 4>& c, std::complex<double> z1) {
    std::complex<double> h(1.0, 0.0);
    for (int i = 0; i < 4; ++i) {
        h *= (static_cast<double>(c[i].b0) + static_cast<double>(c[i].b1) * z1) /
             (1.0 + static_cast<double>(c[i].a1) * z1);
    }
    return h;
}

}  // namespace

int main() {
    int failures = 0;

    // 1. 147 / 192 continuous branch must distinguish temporal_coverage (0.7656) from assignment & detection confidence
    {
        NotchBranchTracker tr(0.50, 8);
        for (int i = 0; i < 192; ++i) {
            const double ph = static_cast<double>(i) / 192.0;
            std::vector<DetectedMinimum> dets;
            if (i < 147) {
                const double f = 450.0 * std::pow(2.0, 0.3 * std::sin(2.0 * kPiD * ph));
                dets.push_back(make_det(f, -20.0, 15.0, false));
            }
            tr.push_frame(i, ph, ph, dets, 1000.0, 0.5);
        }
        const auto sum = tr.summarize(4, 1.0);
        if (sum.size() != 1) {
            std::cerr << "[FAIL] Expected 1 branch for 147/192 test, got " << sum.size() << '\n';
            ++failures;
        } else {
            const auto& b = sum[0];
            const double exp_cov = 147.0 / 192.0;
            if (b.obs_count != 147 || b.total_frames != 192 ||
                std::abs(b.temporal_coverage - exp_cov) > 1e-6 ||
                b.assignment_confidence < 0.99 ||
                b.detection_confidence < 0.99) {
                std::cerr << "[FAIL] 147/192 confidence separation wrong: cov=" << b.temporal_coverage
                          << " assign=" << b.assignment_confidence
                          << " det=" << b.detection_confidence << '\n';
                ++failures;
            }
        }
    }

    // 2. Temporary disappearance / reappearance gap must NOT cause unphysical velocity/acceleration jump
    {
        NotchBranchTracker tr(0.50, 6);
        const int total = 100;
        const double dt = 0.01;
        for (int i = 0; i < total; ++i) {
            const double t = i * dt;
            std::vector<DetectedMinimum> dets;
            // Disappear for frames 40..42 (inside max_coast=6), jump 0.35 oct across gap (continuous vel = 1.0 oct/s)
            if (i < 40 || i > 42) {
                const double logf = std::log2(400.0) + ((i > 42) ? 0.35 : 0.0) + 0.01 * i;
                dets.push_back(make_det(std::pow(2.0, logf), -16.0, 10.0, false));
            }
            tr.push_frame(i, t, static_cast<double>(i) / total, dets, 1000.0, 0.5);
        }
        const auto sum = tr.summarize(4, 0.0);
        if (sum.empty()) {
            std::cerr << "[FAIL] Disappearance/reappearance branch lost\n";
            ++failures;
        } else {
            const auto& b = sum[0];
            // Continuous slope is 0.01 / 0.01 = 1.0 oct/s; naive differentiation across gap would be ~35 oct/s
            if (b.missing_obs != 3 || b.max_vel_oct_s > 1.5 || b.max_accel_oct_s2 > 1.0) {
                std::cerr << "[FAIL] Gap corrupted derivative or miss count: misses=" << b.missing_obs
                          << " vel=" << b.max_vel_oct_s << " accel=" << b.max_accel_oct_s2 << '\n';
                ++failures;
            }
        }
    }

    // 3. Merged minima & boundary hits
    {
        NotchBranchTracker tr(0.50, 4);
        for (int i = 0; i < 40; ++i) {
            std::vector<DetectedMinimum> dets;
            if (i >= 18 && i <= 21) {
                // Two branches within 0.31 oct coalesce into one detection at 520 Hz
                dets.push_back(make_det(520.0, -15.0, 9.0, false));
            } else {
                dets.push_back(make_det(500.0, -15.0, 9.0, i < 4));
                dets.push_back(make_det(620.0, -14.0, 8.0, i > 35));
            }
            tr.push_frame(i, i * 0.02, i / 40.0, dets, 1000.0, 0.5);
        }
        const auto sum = tr.summarize(4, 0.8);
        if (sum.size() != 2) {
            std::cerr << "[FAIL] Merged/split test expected 2 branches, got " << sum.size() << '\n';
            ++failures;
        } else {
            bool saw_merge = false, saw_boundary = false;
            for (const auto& b : sum) {
                if (b.merged_events > 0) saw_merge = true;
                if (b.boundary_hits > 0) saw_boundary = true;
            }
            if (!saw_merge || !saw_boundary) {
                std::cerr << "[FAIL] Expected merged_events & boundary_hits to be recorded\n";
                ++failures;
            }
        }
    }

    // 4. Domain A (Target) vs Domain B (Effective) coefficient & mix distinction
    {
        std::array<float, PERIOD> ol{}, orr{};
        Vibe v(ol.data(), orr.data());
        v.prepare(44100.0f);
        v.set_voicing(VibeVoicing::ClassicChorus);
        v.set_quality_mode(VibeQualityMode::Standard); // update cadence 4 + smoothing shows target vs effective delta
        v.set_nominal_components(true);
        v.set_processing_variant(ProcessingVariant::Studio);
        v.set_optical_calibration(pico2vibe_cal::get_optical_calibration("cand_a_m41", true));
        v.set_param(VibeParamId::LfoRateHz, 4.0f);
        v.set_param(VibeParamId::Depth, 0.85f);
        v.snap_smoothed_params();

        const auto sched = run_sample_aware_cycle_schedule(v, 4.0f, 44100.0f, 64);
        double max_target_vs_eff_db = 0.0;
        const std::complex<double> z1 = std::polar(1.0, -2.0 * kPiD * 800.0 / 44100.0);
        for (const auto& s : sched.samples) {
            const double d_t = 20.0 * std::log10(std::max(1e-12, std::abs(0.5 + 0.5 * eval_cascade(s.target, z1))));
            const double d_e = 20.0 * std::log10(std::max(1e-12, std::abs(0.5 + 0.5 * eval_cascade(s.effective, z1))));
            max_target_vs_eff_db = std::max(max_target_vs_eff_db, std::abs(d_t - d_e));
        }
        if (max_target_vs_eff_db <= 1e-4) {
            std::cerr << "[FAIL] Domain A target vs Domain B effective showed zero difference in Studio Standard @ 4 Hz\n";
            ++failures;
        }
    }

    if (failures > 0) {
        std::cerr << "notch_tracking_confidence_test FAILED (" << failures << " failures)\n";
        return 1;
    }
    std::cout << "[PASS] notch_tracking_confidence_test (147/192 coverage, gap derivatives, merges, Domain A vs B)\n";
    return 0;
}
