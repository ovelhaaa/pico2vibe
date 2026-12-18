#define private public
#include "dsp/vibe_core.hpp"
#undef private
#include "dsp/factory_presets.hpp"
#include "notch_branch_tracker.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr double kPiD = 3.14159265358979323846;

struct ProbeCase {
    std::string id;
    std::string variant;
    std::string calibration_id;
    float rate_hz;
    float depth;
    float sweep_min;
    float sweep_max;
    float mix;
    float sample_rate_hz;
    VibeQualityMode quality;
    VibeVoicing voicing;
    bool nominal;
    bool has_custom_cal;
    OpticalCalibration custom_cal;
};

OpticalCalibration default_m41_cal() {
    const auto base = make_vibe_preset(VibeVoicing::ClassicChorus);
    OpticalCalibration c;
    c.lampAttack = base.tuning.lamp_attack_sec * 2.4f;
    c.lampRelease = base.tuning.lamp_release_sec * 1.75f;
    c.ldrCurve = 1.2f * std::max(0.5f, std::min(2.0f, base.tuning.ldr_curve / 7.6009f));
    c.tolerance = 0.012f;
    return c;
}

void run_case(const ProbeCase& pc,
              const std::vector<double>& freqs,
              std::ostream& summary_csv,
              std::ostream* trace_csv) {
    using namespace pico2vibe_analysis;
    std::array<float, PERIOD> z{}, ol{}, orr{};
    Vibe v(ol.data(), orr.data());
    v.prepare(pc.sample_rate_hz);
    v.set_voicing(pc.voicing);
    v.set_quality_mode(pc.quality);
    v.set_nominal_components(pc.nominal);
    v.set_processing_variant(pc.variant == "reference" ? ProcessingVariant::Reference : ProcessingVariant::Studio);
    if (pc.has_custom_cal) {
        v.set_optical_calibration(pc.custom_cal);
    }
    v.set_param(VibeParamId::Depth, pc.depth);
    v.set_param(VibeParamId::LfoRateHz, pc.rate_hz);
    v.set_param(VibeParamId::SweepMin, pc.sweep_min);
    v.set_param(VibeParamId::SweepMax, pc.sweep_max);
    v.set_param(VibeParamId::Mix, pc.mix);
    v.set_param(VibeParamId::Feedback, 0.0f);
    v.set_param(VibeParamId::DriftAmount, 0.0f);
    v.set_param(VibeParamId::StereoWidth, 0.0f);
    v.reseed(1u);
    v.snap_smoothed_params();

    const int settle_samples = static_cast<int>(std::ceil(std::max(5.0 / std::max(0.1f, pc.rate_hz), 3.0) * pc.sample_rate_hz));
    for (int s = 0; s < settle_samples; s += PERIOD) {
        v.out(z.data(), z.data(), PERIOD);
    }

    const int cycle_samples = static_cast<int>(std::ceil(static_cast<double>(pc.sample_rate_hz) / std::max(0.1f, pc.rate_hz)));
    const int n_frames = 192;
    const int step_blocks = std::max(1, cycle_samples / (PERIOD * n_frames));
    const double dt_frame = static_cast<double>(step_blocks * PERIOD) / static_cast<double>(pc.sample_rate_hz);

    std::vector<std::complex<double>> delay(freqs.size());
    for (size_t j = 0; j < freqs.size(); ++j) {
        delay[j] = std::polar(1.0, -2.0 * kPiD * freqs[j] / static_cast<double>(pc.sample_rate_hz));
    }

    NotchBranchTracker tracker(0.55, 4);
    const double wet_w = static_cast<double>(pc.mix);
    const double dry_w = 1.0 - wet_w;

    for (int fi = 0; fi < n_frames; ++fi) {
        for (int b = 0; b < step_blocks; ++b) {
            v.out(z.data(), z.data(), PERIOD);
        }
        std::vector<double> mag_db(freqs.size());
        for (size_t j = 0; j < freqs.size(); ++j) {
            std::complex<double> h(1.0, 0.0);
            for (int c = 0; c < 4; ++c) {
                const auto& coef = v.greybox_targets[c];
                h *= (static_cast<double>(coef.b0) + static_cast<double>(coef.b1) * delay[j]) /
                     (1.0 + static_cast<double>(coef.a1) * delay[j]);
            }
            mag_db[j] = 20.0 * std::log10(std::max(1e-12, std::abs(dry_w + wet_w * h)));
        }
        const auto dets = detect_spectrum_minima(freqs, mag_db, 1.0, -0.8);
        const auto& opt = v.optical_frame(0);
        tracker.push_frame(fi, fi * dt_frame, static_cast<double>(opt.phase), dets,
                           static_cast<double>(opt.resistance[0]), static_cast<double>(opt.brightness));
    }

    const auto summaries = tracker.summarize(8);
    if (trace_csv) {
        for (const auto& br : tracker.branches()) {
            if (br.obs.size() < 8) continue;
            for (const auto& o : br.obs) {
                *trace_csv << pc.id << ',' << pc.variant << ',' << pc.calibration_id << ','
                           << pc.rate_hz << ',' << pc.depth << ',' << pc.sample_rate_hz << ','
                           << br.id << ',' << o.phase << ',' << o.freq_hz << ',' << o.depth_db << ','
                           << o.bw_oct << ',' << o.r1_ohms << ',' << o.brightness << '\n';
            }
        }
    }

    for (const auto& s : summaries) {
        summary_csv << pc.id << ',' << pc.variant << ',' << pc.calibration_id << ','
                    << pc.rate_hz << ',' << pc.depth << ',' << pc.sample_rate_hz << ','
                    << (pc.nominal ? 1 : 0) << ','
                    << (pc.quality == VibeQualityMode::High ? "high" : "standard") << ','
                    << s.branch_id << ',' << s.obs_count << ',' << s.missing_obs << ',' << s.merged_events << ','
                    << s.tracking_confidence << ',' << s.min_hz << ',' << s.max_hz << ','
                    << s.median_hz << ',' << s.geom_mean_hz << ',' << s.excursion_oct << ','
                    << s.min_depth_db << ',' << s.max_depth_db << ',' << s.avg_depth_db << ','
                    << s.avg_bw_oct << ',' << s.max_vel_oct_s << ',' << s.max_accel_oct_s2 << ','
                    << s.frac_low << ',' << s.frac_mid << ',' << s.frac_high << ','
                    << s.rise_fall_asym << ',' << s.rel_phase_cycles << '\n';
    }
}

}  // namespace

int main(int argc, char** argv) {
    try {
        fs::path out_csv = "docs/regression/m5/notch-branch-summary.csv";
        fs::path trace_path = "build/m5/notch_traces.csv";
        OpticalCalibration cand_b = default_m41_cal();
        OpticalCalibration cand_c = default_m41_cal();
        bool has_b = false, has_c = false;

        for (int i = 1; i < argc; ++i) {
            std::string arg = argv[i];
            auto next = [&]() -> std::string {
                if (i + 1 >= argc) throw std::runtime_error("Missing value for " + arg);
                return argv[++i];
            };
            if (arg == "--out-csv") out_csv = next();
            else if (arg == "--trace-csv") trace_path = next();
            else if (arg == "--cand-b") {
                std::istringstream iss(next());
                iss >> cand_b.lampBias >> cand_b.intensityBias >> cand_b.lampDrive >> cand_b.regionPower;
                cand_b.lampAttack = 0.024f;
                cand_b.lampRelease = 0.070f;
                has_b = true;
            } else if (arg == "--cand-c") {
                std::istringstream iss(next());
                iss >> cand_c.lampAttack >> cand_c.lampRelease >> cand_c.lampGamma
                    >> cand_c.lampBias >> cand_c.intensityBias >> cand_c.ldrAttack
                    >> cand_c.ldrRelease >> cand_c.ldrCurve >> cand_c.regionPower;
                has_c = true;
            }
        }

        fs::create_directories(out_csv.parent_path());
        fs::create_directories(trace_path.parent_path());
        std::ofstream sum(out_csv);
        std::ofstream trc(trace_path);
        sum << std::setprecision(7);
        trc << std::setprecision(7);
        sum << "case_id,variant,calibration_id,rate_hz,depth,sample_rate_hz,nominal,quality,branch_id,obs_count,missing_obs,merged_events,tracking_confidence,min_hz,max_hz,median_hz,geom_mean_hz,excursion_oct,min_depth_db,max_depth_db,avg_depth_db,avg_bw_oct,max_vel_oct_s,max_accel_oct_s2,frac_low,frac_mid,frac_high,rise_fall_asym,rel_phase_cycles\n";
        trc << "case_id,variant,calibration_id,rate_hz,depth,sample_rate_hz,branch_id,phase,freq_hz,depth_db,bw_oct,r1_ohms,brightness\n";

        const OpticalCalibration m41 = default_m41_cal();
        std::vector<ProbeCase> cases;

        // 1. Studio Baseline (Classic & Hendrix, Standard & High) vs Reference Cand A across speeds & intensities
        cases.push_back({"studio_classic_1hz", "studio", "cand_a_m41", 1.0f, 0.76f, 0.56f, 0.96f, 0.50f, 44100.0f, VibeQualityMode::High, VibeVoicing::ClassicChorus, true, false, m41});
        cases.push_back({"ref_classic_win_1hz", "reference", "cand_a_m41", 1.0f, 0.76f, 0.56f, 0.96f, 0.50f, 44100.0f, VibeQualityMode::High, VibeVoicing::ClassicChorus, true, true, m41});
        for (float sp : {0.2f, 1.0f, 4.0f, 7.0f}) {
            cases.push_back({"ref_m41_sp_" + std::to_string(sp), "reference", "cand_a_m41", sp, 0.85f, 0.58f, 0.98f, 0.50f, 44100.0f, VibeQualityMode::High, VibeVoicing::ClassicChorus, true, true, m41});
        }
        for (float dp : {0.2f, 0.5f, 0.85f, 1.0f}) {
            cases.push_back({"ref_m41_dp_" + std::to_string(dp), "reference", "cand_a_m41", 1.0f, dp, 0.58f, 0.98f, 0.50f, 44100.0f, VibeQualityMode::High, VibeVoicing::ClassicChorus, true, true, m41});
        }
        // Nominal vs varied, sample rates, quality modes
        cases.push_back({"ref_varied_1hz", "reference", "cand_a_m41", 1.0f, 0.85f, 0.58f, 0.98f, 0.50f, 44100.0f, VibeQualityMode::High, VibeVoicing::ClassicChorus, false, true, m41});
        cases.push_back({"ref_std_1hz", "reference", "cand_a_m41", 1.0f, 0.85f, 0.58f, 0.98f, 0.50f, 44100.0f, VibeQualityMode::Standard, VibeVoicing::ClassicChorus, true, true, m41});
        cases.push_back({"ref_48k_1hz", "reference", "cand_a_m41", 1.0f, 0.85f, 0.58f, 0.98f, 0.50f, 48000.0f, VibeQualityMode::High, VibeVoicing::ClassicChorus, true, true, m41});
        cases.push_back({"ref_96k_1hz", "reference", "cand_a_m41", 1.0f, 0.85f, 0.58f, 0.98f, 0.50f, 96000.0f, VibeQualityMode::High, VibeVoicing::ClassicChorus, true, true, m41});
        // Full 0..1 sweep comparison
        cases.push_back({"ref_fullspan_1hz", "reference", "cand_a_m41", 1.0f, 0.85f, 0.0f, 1.0f, 0.50f, 44100.0f, VibeQualityMode::High, VibeVoicing::ClassicChorus, true, true, m41});
        if (has_b) {
            cases.push_back({"ref_cand_b_1hz", "reference", "cand_b", 1.0f, 0.85f, 0.58f, 0.98f, 0.50f, 44100.0f, VibeQualityMode::High, VibeVoicing::ClassicChorus, true, true, cand_b});
        }
        if (has_c) {
            cases.push_back({"ref_cand_c_1hz", "reference", "cand_c", 1.0f, 0.85f, 0.58f, 0.98f, 0.50f, 44100.0f, VibeQualityMode::High, VibeVoicing::ClassicChorus, true, true, cand_c});
        }

        for (const auto& pc : cases) {
            const double f_max = std::min(20000.0, 0.48 * static_cast<double>(pc.sample_rate_hz));
            constexpr int kBins = 2048;
            std::vector<double> freqs(kBins);
            for (int j = 0; j < kBins; ++j) {
                freqs[static_cast<size_t>(j)] = 10.0 * std::pow(f_max / 10.0, static_cast<double>(j) / (kBins - 1));
            }
            const bool write_trace = (pc.id == "studio_classic_1hz" || pc.id == "ref_classic_win_1hz" ||
                                    pc.id == "ref_m41_dp_0.850000" || pc.id == "ref_cand_b_1hz" || pc.id == "ref_cand_c_1hz");
            run_case(pc, freqs, sum, write_trace ? &trc : nullptr);
        }

        std::cout << "notch_branch_analysis complete: " << out_csv << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "notch_branch_analysis error: " << e.what() << '\n';
        return 1;
    }
}
