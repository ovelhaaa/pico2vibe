#include "audio_analysis.hpp"
#include "notch_cycle_scheduler.hpp"
#include "optical_calibrations.hpp"
#include "spectral_metrics.hpp"
#include "dsp/vibe_core.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <iostream>
#include <vector>

namespace {

constexpr double kPiD = 3.14159265358979323846;

void prepare_frozen(Vibe& v, bool is_ref, const OpticalCalibration& cal, float sr_hz, float rate_hz, double phase) {
    v.prepare(sr_hz);
    v.set_voicing(VibeVoicing::ClassicChorus);
    v.set_quality_mode(VibeQualityMode::High);
    v.set_nominal_components(true);
    v.set_processing_variant(is_ref ? ProcessingVariant::Reference : ProcessingVariant::Studio);
    v.set_optical_calibration(cal);
    v.set_param(VibeParamId::LfoRateHz, rate_hz);
    v.set_param(VibeParamId::Depth, 0.85f);
    v.set_param(VibeParamId::SweepMin, 0.58f);
    v.set_param(VibeParamId::SweepMax, 0.98f);
    v.set_param(VibeParamId::Mix, 0.50f);
    v.set_param(VibeParamId::Feedback, is_ref ? 0.0f : 0.25f);
    v.set_param(VibeParamId::DriftAmount, 0.0f);
    v.set_param(VibeParamId::StereoWidth, 0.0f);
    v.set_param(VibeParamId::OutputGain, 1.0f);
    v.reseed(1u);
    v.snap_smoothed_params();

    pico2vibe_analysis::advance_vibe_zero_samples(
        v, static_cast<long long>(std::ceil(std::max(5.0 / rate_hz, 3.0) * sr_hz)));

    double prev = static_cast<double>(v.optical_frame(0).phase);
    const long long max_seek = static_cast<long long>(std::ceil(2.5 * sr_hz / rate_hz)) + 16;
    for (long long k = 0; k < max_seek; ++k) {
        pico2vibe_analysis::advance_vibe_zero_samples(v, 1);
        const double cur = static_cast<double>(v.optical_frame(0).phase);
        if (cur < prev) break;
        prev = cur;
    }

    const double cyc = pico2vibe_analysis::exact_reference_oscillator_cycle_samples(rate_hz, sr_hz);
    pico2vibe_analysis::advance_vibe_zero_samples(v, static_cast<long long>(std::llround(phase * cyc)));

    v.analysis_set_freeze_modulation(true);
    v.analysis_settle_greybox_coefficients();
    v.clear_audio_history_keep_modulation();
}

}  // namespace

int main() {
    int failures = 0;
    constexpr float kSr = 44100.0f;
    constexpr float kRate = 1.0f;
    constexpr size_t kIrLen = 8192;
    const auto cal = pico2vibe_cal::get_optical_calibration("cand_b_m5", true);
    const std::array<double, 8> phases = {0.0, 0.125, 0.250, 0.375, 0.500, 0.625, 0.750, 0.875};

    // 1. Validate frozen linear Reference impulse response across all 8 phases
    std::vector<double> r1_across_phases;
    for (double ph : phases) {
        std::array<float, PERIOD> ol{}, orr{}, inb{};
        Vibe v(ol.data(), orr.data());
        prepare_frozen(v, true, cal, kSr, kRate, ph);

        const auto pre_opt = v.optical_frame(0);
        const auto pre_c0 = v.analysis_greybox_target(0);
        const auto pre_e0 = v.analysis_greybox_effective(0);
        r1_across_phases.push_back(pre_opt.resistance[0]);

        if (!v.analysis_is_modulation_frozen() ||
            std::abs(pre_c0.a1 - pre_e0.a1) > 1e-6f ||
            std::abs(pre_c0.b0 - pre_e0.b0) > 1e-6f) {
            std::cerr << "[FAIL] Frozen settle check failed at phase " << ph << '\n';
            ++failures;
        }

        std::vector<double> ir(kIrLen, 0.0);
        for (size_t pos = 0; pos < kIrLen; pos += PERIOD) {
            std::fill(inb.begin(), inb.end(), 0.0f);
            if (pos == 0) inb[0] = 1.0f;
            v.out(inb.data(), inb.data(), PERIOD);
            for (size_t j = 0; j < PERIOD; ++j) ir[pos + j] = static_cast<double>(ol[j]);
        }

        const auto post_opt = v.optical_frame(0);
        const auto post_c0 = v.analysis_greybox_target(0);
        const double delta = std::abs(post_opt.brightness - pre_opt.brightness) +
                             std::abs(post_opt.resistance[0] - pre_opt.resistance[0]) +
                             std::abs(post_opt.phase - pre_opt.phase) +
                             std::abs(post_c0.b0 - pre_c0.b0);
        if (delta != 0.0) {
            std::cerr << "[FAIL] Optical state mutated while frozen at phase " << ph << " delta=" << delta << '\n';
            ++failures;
        }

        std::vector<std::complex<double>> fft(kIrLen);
        for (size_t i = 0; i < kIrLen; ++i) fft[i] = {ir[i], 0.0};
        pico2vibe_audio::fft_radix2(fft);

        const auto& vp = v.analysis_vibe_params();
        const double hpf_hz = std::max<double>(vp.tuning.pre_hpf_hz_min, std::min<double>(vp.tuning.pre_hpf_hz_max, vp.user.pre_hpf_hz));
        const double hp_a = std::exp(-2.0 * kPiD * hpf_hz / kSr);
        double max_err_db = 0.0;
        for (size_t k = 1; k < kIrLen / 2; ++k) {
            const double f = static_cast<double>(k) * kSr / static_cast<double>(kIrLen);
            if (f < 40.0 || f > 12000.0) continue;
            const std::complex<double> z1 = std::polar(1.0, -2.0 * kPiD * f / kSr);
            std::complex<double> h_gb(1.0, 0.0);
            for (int c = 0; c < 4; ++c) {
                const auto cf = v.analysis_greybox_target(c);
                h_gb *= (static_cast<double>(cf.b0) + static_cast<double>(cf.b1) * z1) /
                        (1.0 + static_cast<double>(cf.a1) * z1);
            }
            const std::complex<double> h_hp = hp_a * (1.0 - z1) / (1.0 - hp_a * z1);
            const double ana_db = 20.0 * std::log10(std::max(1e-12, std::abs(0.5 + 0.5 * h_hp * h_gb)));
            const double meas_db = 20.0 * std::log10(std::max(1e-12, std::abs(fft[k])));
            max_err_db = std::max(max_err_db, std::abs(meas_db - ana_db));
        }
        if (max_err_db > 0.05) {
            std::cerr << "[FAIL] Frozen Reference IR FFT diverged from analytical TF at phase " << ph
                      << " max_err_db=" << max_err_db << '\n';
            ++failures;
        }
    }

    // Check phases actually span optical oscillation (not all collapsed to one state)
    const auto mm = std::minmax_element(r1_across_phases.begin(), r1_across_phases.end());
    if (*mm.second - *mm.first < 1000.0) {
        std::cerr << "[FAIL] Frozen phase sweep did not span distinct resistance points\n";
        ++failures;
    }

    // 2. Small-signal vs large-signal Studio distortion vs linear Reference at phase 0.250
    auto measure_frozen_thd = [&](bool is_ref, double amp) {
        std::array<float, PERIOD> ol{}, orr{};
        Vibe v(ol.data(), orr.data());
        prepare_frozen(v, is_ref, cal, kSr, kRate, 0.250);
        const size_t n = 44100;
        std::vector<float> y(n);
        for (size_t pos = 0; pos < n; pos += PERIOD) {
            std::array<float, PERIOD> inb{};
            const int take = static_cast<int>(std::min<size_t>(PERIOD, n - pos));
            for (int j = 0; j < take; ++j) {
                inb[j] = static_cast<float>(amp * std::sin(2.0 * kPiD * 440.0 * static_cast<double>(pos + j) / kSr));
            }
            v.out(inb.data(), inb.data(), take);
            for (int j = 0; j < take; ++j) y[pos + j] = ol[j];
        }
        return pico2vibe_audio::analyze_tone_distortion(
            y, static_cast<uint32_t>(kSr), 440.0, 0.0, pico2vibe_audio::SpectralWindow::BlackmanHarris4, 0, 32768u, 8192u);
    };
    const auto ref_small = measure_frozen_thd(true, 0.50);
    const auto studio_small = measure_frozen_thd(false, 0.01);
    const auto studio_large = measure_frozen_thd(false, 0.50);
    if (ref_small.thd_db > -90.0 || studio_large.thd_db <= studio_small.thd_db + 10.0) {
        std::cerr << "[FAIL] Frozen Ref/Studio linearity vs distortion check failed: ref="
                  << ref_small.thd_db << " studio(0.01)=" << studio_small.thd_db
                  << " studio(0.50)=" << studio_large.thd_db << '\n';
        ++failures;
    }

    // 3. Moving effect mutates optical state during processing (unlike frozen)
    {
        std::array<float, PERIOD> ol{}, orr{};
        Vibe v(ol.data(), orr.data());
        prepare_frozen(v, true, cal, kSr, kRate, 0.250);
        v.analysis_set_freeze_modulation(false);
        const auto pre = v.optical_frame(0);
        pico2vibe_analysis::advance_vibe_zero_samples(v, 4410);
        const auto post = v.optical_frame(0);
        if (std::abs(post.resistance[0] - pre.resistance[0]) < 1.0 &&
            std::abs(post.phase - pre.phase) < 0.01) {
            std::cerr << "[FAIL] Unfrozen moving effect remained stationary\n";
            ++failures;
        }
    }

    if (failures > 0) {
        std::cerr << "frozen_modulation_analysis_test FAILED (" << failures << " failures)\n";
        return 1;
    }
    std::cout << "[PASS] frozen_modulation_analysis_test (8 phases IR FFT < 0.05 dB, zero state mutation, small vs large Studio THD)\n";
    return 0;
}
