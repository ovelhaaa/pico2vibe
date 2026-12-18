#include "notch_branch_tracker.hpp"
#include "notch_cycle_scheduler.hpp"
#include "optical_calibrations.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <vector>

namespace {

void configure_ref_vibe(Vibe& v, float sr_hz, float rate_hz) {
    v.prepare(sr_hz);
    v.set_voicing(VibeVoicing::ClassicChorus);
    v.set_quality_mode(VibeQualityMode::High);
    v.set_nominal_components(true);
    v.set_processing_variant(ProcessingVariant::Reference);
    v.set_optical_calibration(pico2vibe_cal::get_optical_calibration("cand_b_m5", true));
    v.set_param(VibeParamId::LfoRateHz, rate_hz);
    v.set_param(VibeParamId::Depth, 0.85f);
    v.set_param(VibeParamId::SweepMin, 0.58f);
    v.set_param(VibeParamId::SweepMax, 0.98f);
    v.set_param(VibeParamId::Mix, 0.50f);
    v.set_param(VibeParamId::DriftAmount, 0.0f);
    v.set_param(VibeParamId::StereoWidth, 0.0f);
    v.snap_smoothed_params();
}

}  // namespace

int main() {
    using namespace pico2vibe_analysis;
    int failures = 0;

    // 1. Confirm legacy M5 block truncation defect at 44100 Hz / 4.0 Hz / 192 frames
    {
        std::array<float, PERIOD> ol{}, orr{};
        Vibe v(ol.data(), orr.data());
        configure_ref_vibe(v, 44100.0f, 4.0f);
        const auto legacy = run_legacy_truncated_cycle_schedule(v, 4.0f, 44100.0f, 192);
        if (legacy.stats.raw_phase_span >= 0.65 || legacy.stats.cycle_coverage >= 0.65) {
            std::cerr << "[FAIL] Expected legacy 4 Hz truncation (< 0.65), got span="
                      << legacy.stats.raw_phase_span << " cov=" << legacy.stats.cycle_coverage << '\n';
            ++failures;
        }
    }

    // 2. Representative combinations spanning all 6 sample rates, 14 speeds, and 6 observation counts
    struct Combo { float sr; float speed; int n_frames; };
    const std::vector<Combo> combos = {
        {44100.0f, 0.10f, 192}, {44100.0f, 0.20f, 192}, {44100.0f, 0.50f, 128},
        {44100.0f, 0.78f, 192}, {44100.0f, 1.00f, 64},  {44100.0f, 1.00f, 96},
        {44100.0f, 1.00f, 128}, {44100.0f, 1.00f, 192}, {44100.0f, 1.00f, 256},
        {44100.0f, 1.00f, 512}, {44100.0f, 1.50f, 192}, {44100.0f, 2.00f, 192},
        {44100.0f, 3.00f, 192}, {44100.0f, 4.00f, 192}, {44100.0f, 5.00f, 192},
        {44100.0f, 6.00f, 192}, {44100.0f, 7.00f, 192}, {44100.0f, 8.00f, 192},
        {44100.0f, 12.0f, 192},
        {48000.0f, 4.00f, 192}, {88200.0f, 4.00f, 192}, {96000.0f, 1.00f, 192},
        {176400.0f, 7.00f, 192}, {192000.0f, 4.00f, 256}, {192000.0f, 12.0f, 128},
    };

    double r_min_44k_1hz = 0.0, r_max_44k_1hz = 0.0;
    double r_min_96k_1hz = 0.0, r_max_96k_1hz = 0.0;

    for (const auto& c : combos) {
        std::array<float, PERIOD> ol{}, orr{};
        Vibe v(ol.data(), orr.data());
        configure_ref_vibe(v, c.sr, c.speed);
        const auto res = run_sample_aware_cycle_schedule(v, c.speed, c.sr, c.n_frames);
        const double max_allowed_gap = 2.5 / static_cast<double>(c.n_frames);

        bool monotonic = true;
        for (size_t i = 1; i < res.samples.size(); ++i) {
            if (res.samples[i].phase + 1e-6 < res.samples[i - 1].phase) {
                monotonic = false;
                break;
            }
        }
        const bool ok = (res.stats.cycle_coverage >= 0.99) &&
                        (res.stats.max_phase_gap <= max_allowed_gap) &&
                        !res.stats.duplicate_endpoint &&
                        monotonic;
        if (!ok) {
            std::cerr << "[FAIL] Coverage check sr=" << c.sr << " rate=" << c.speed
                      << " n=" << c.n_frames << " cov=" << res.stats.cycle_coverage
                      << " max_gap=" << res.stats.max_phase_gap
                      << " dup=" << res.stats.duplicate_endpoint
                      << " mono=" << monotonic << '\n';
            ++failures;
        }
        if (c.speed == 1.0f && c.n_frames == 192 && (c.sr == 44100.0f || c.sr == 96000.0f)) {
            double mn = std::numeric_limits<double>::infinity();
            double mx = 0.0;
            for (const auto& s : res.samples) {
                mn = std::min(mn, s.r1_ohms);
                mx = std::max(mx, s.r1_ohms);
            }
            if (c.sr == 44100.0f) { r_min_44k_1hz = mn; r_max_44k_1hz = mx; }
            else { r_min_96k_1hz = mn; r_max_96k_1hz = mx; }
        }
    }

    // 3. Consistency across sample rates (44.1 vs 96 kHz at 1 Hz)
    if (std::abs(r_min_44k_1hz - r_min_96k_1hz) / r_min_44k_1hz > 0.01 ||
        std::abs(r_max_44k_1hz - r_max_96k_1hz) / r_max_44k_1hz > 0.01) {
        std::cerr << "[FAIL] Sample-rate resistance extrema divergence 44.1k ["
                  << r_min_44k_1hz << ", " << r_max_44k_1hz << "] vs 96k ["
                  << r_min_96k_1hz << ", " << r_max_96k_1hz << "]\n";
        ++failures;
    }

    // 4. Analytical synthetic fixture with known extrema (octave sine 250 Hz .. 1000 Hz)
    {
        const int n_bins = 480;
        const double log_min = std::log(35.0);
        const double log_max = std::log(12000.0);
        std::vector<double> freqs(static_cast<size_t>(n_bins));
        for (int b = 0; b < n_bins; ++b) {
            freqs[static_cast<size_t>(b)] = std::exp(log_min + (log_max - log_min) * static_cast<double>(b) / static_cast<double>(n_bins - 1));
        }
        NotchBranchTracker tracker(0.50, 8);
        const int n_frames = 192;
        const double period_s = 1.0;
        for (int i = 0; i < n_frames; ++i) {
            const double ph = static_cast<double>(i) / static_cast<double>(n_frames);
            const double t = ph * period_s;
            const double fn = 500.0 * std::pow(2.0, std::sin(2.0 * 3.14159265358979323846 * ph));
            std::vector<double> mag_db(freqs.size(), 0.0);
            for (size_t k = 0; k < freqs.size(); ++k) {
                const double dist_oct = std::log2(freqs[k] / fn);
                mag_db[k] = -18.0 * std::exp(-(dist_oct * dist_oct) / (2.0 * 0.14 * 0.14));
            }
            const auto dets = detect_spectrum_minima(freqs, mag_db);
            tracker.push_frame(i, t, ph, dets, 1000.0, 0.5);
        }
        const auto summaries = tracker.summarize(10, period_s);
        if (summaries.empty()) {
            std::cerr << "[FAIL] Analytical notch fixture produced no tracked branch\n";
            ++failures;
        } else {
            const auto& b = summaries.front();
            if (b.temporal_coverage < 0.99 ||
                std::abs(b.min_hz - 250.0) > 8.0 ||
                std::abs(b.max_hz - 1000.0) > 25.0 ||
                std::abs(b.excursion_oct - 2.0) > 0.08) {
                std::cerr << "[FAIL] Analytical fixture extrema mismatch: [" << b.min_hz
                          << ", " << b.max_hz << "] exc=" << b.excursion_oct
                          << " cov=" << b.temporal_coverage << '\n';
                ++failures;
            }
        }
    }

    if (failures > 0) {
        std::cerr << "notch_cycle_coverage_test FAILED (" << failures << " failures)\n";
        return 1;
    }
    std::cout << "[PASS] notch_cycle_coverage_test (" << combos.size() << " rate/speed/frame combos + analytical fixture)\n";
    return 0;
}
