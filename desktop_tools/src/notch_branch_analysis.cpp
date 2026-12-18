#include "dsp/vibe_core.hpp"
#include "dsp/factory_presets.hpp"
#include "notch_branch_tracker.hpp"
#include "notch_cycle_scheduler.hpp"
#include "optical_calibrations.hpp"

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

enum class MeasurementDomain {
    TargetNetwork,     // Domain A: frozen greybox_targets + idealized linear mix
    EffectiveNetwork,  // Domain B: actual interpolated greybox_coefs + pre-HPF + applicable mix/conditioning law
};

const char* domain_name(MeasurementDomain d) {
    return (d == MeasurementDomain::TargetNetwork) ? "domain_a_target_network" : "domain_b_effective_network";
}

struct ProbeCase {
    std::string id;
    std::string variant;
    std::string calibration_id;
    MeasurementDomain domain;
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

double bjt_small_signal_slope(double drive, double asym, double gain_trim, double out_trim) {
    const double xa = asym * drive;
    const double xa2 = xa * xa;
    const double den = 27.0 + 9.0 * xa2;
    const double dsat = (729.0 - 162.0 * xa2 + 9.0 * xa2 * xa2) / (den * den);
    return 0.84 * drive * dsat * gain_trim * out_trim;
}

std::complex<double> eval_domain_transfer(const Vibe& v,
                                          const pico2vibe_analysis::CycleScheduleSample& sample,
                                          const ProbeCase& pc,
                                          std::complex<double> z1) {
    const bool is_target = (pc.domain == MeasurementDomain::TargetNetwork);
    const auto& coefs = is_target ? sample.target : sample.effective;
    std::complex<double> h_gb(1.0, 0.0);
    for (int c = 0; c < 4; ++c) {
        const auto& cf = coefs[static_cast<size_t>(c)];
        h_gb *= (static_cast<double>(cf.b0) + static_cast<double>(cf.b1) * z1) /
                (1.0 + static_cast<double>(cf.a1) * z1);
    }

    if (is_target) {
        const double wet_w = static_cast<double>(pc.mix);
        const double dry_w = 1.0 - wet_w;
        return dry_w + wet_w * h_gb;
    }

    // Domain B: Effective network includes input AC coupling, actual mix law, and Studio linear wet filters
    const auto& vp = v.analysis_vibe_params();
    const double sr = static_cast<double>(pc.sample_rate_hz);
    const double inv_sr = 1.0 / sr;
    const double hpf_hz = std::max<double>(vp.tuning.pre_hpf_hz_min,
                                           std::min<double>(vp.tuning.pre_hpf_hz_max, vp.user.pre_hpf_hz));
    const double a_hp = std::exp(-2.0 * kPiD * hpf_hz * inv_sr);
    const std::complex<double> h_hp = a_hp * (1.0 - z1) / (1.0 - a_hp * z1);

    if (pc.variant == "reference") {
        const double wet_w = static_cast<double>(pc.mix);
        const double dry_w = 1.0 - wet_w;
        return dry_w + wet_w * h_hp * h_gb;
    }

    // Studio linear small-signal wet chain & power-normalized chorus mix law (feedback=0)
    const double tilt_fc = std::max(350.0, std::min(2600.0, static_cast<double>(vp.tuning.tilt_hz)));
    const double a_tilt = 1.0 - std::exp(-2.0 * kPiD * tilt_fc * inv_sr);
    const std::complex<double> h_lp_tilt = a_tilt / (1.0 - (1.0 - a_tilt) * z1);
    const double tilt_amt = std::max(-1.0, std::min(1.0, static_cast<double>(vp.user.tone_tilt)));
    const std::complex<double> h_tilt = 1.0 + tilt_amt * (0.85 * (1.0 - h_lp_tilt) - 0.65 * h_lp_tilt);

    const double wet_smooth_base = (vp.profile == VibeProfile::Modern) ? 7200.0 : 5400.0;
    const double q_scale = (pc.quality == VibeQualityMode::High) ? 1.18 : ((pc.quality == VibeQualityMode::Eco) ? 0.76 : 1.0);
    const double a_aa = 1.0 - std::exp(-2.0 * kPiD * wet_smooth_base * q_scale * inv_sr);
    const std::complex<double> h_aa = a_aa / (1.0 - (1.0 - a_aa) * z1);

    // Small-signal BJT linear gains & wet makeup (when legacy_saturation == false)
    const double dyn_base = std::max(0.80, std::min(2.20, 0.80 + 0.34 * vp.user.input_drive));
    const double dyn_drive = std::max(0.75, std::min(3.10, dyn_base + 0.36 * pc.depth));
    const double out_drive = std::max(0.85, std::min(1.35, 0.82 + 0.18 * dyn_drive));
    const double g_in = bjt_small_signal_slope(dyn_drive, vp.user.sat_asymmetry, vp.tuning.bjt_gain_trim, vp.user.sat_out_trim);
    const double g_out = bjt_small_signal_slope(out_drive, vp.user.sat_asymmetry, vp.tuning.bjt_gain_trim, vp.user.sat_out_trim);
    const double wet_makeup = std::max(1.0, std::min(3.6, 1.0 / std::max(0.25, static_cast<double>(vp.tuning.bjt_gain_trim * vp.user.sat_out_trim))));
    const double linear_stage_gain = g_in * g_out * wet_makeup;

    const double mix = static_cast<double>(pc.mix);
    const double mix_center = 4.0 * mix * (1.0 - mix);
    const double notch_mix_window = 0.20 + 0.80 * mix_center;
    const double chorus_notch_depth = vp.musical.chorus_notch_depth;
    const double chorus_stereo_focus = vp.musical.chorus_stereo_focus;
    const double notch_focus = std::max(0.0, std::min(1.20, chorus_notch_depth * pc.depth * notch_mix_window));
    const double wet_gain_raw = std::sqrt(std::max(0.0, mix)) * (1.0 + 0.22 * notch_focus * (0.70 + 0.30 * chorus_stereo_focus));
    const double dry_gain_raw = std::sqrt(std::max(0.0, 1.0 - mix)) * (1.0 - 0.070 * notch_focus * (0.35 + 0.65 * mix));
    const double norm = 1.0 / std::sqrt(std::max(0.20, dry_gain_raw * dry_gain_raw + wet_gain_raw * wet_gain_raw));
    const double dry_gain = dry_gain_raw * norm;
    const double wet_gain = wet_gain_raw * norm;

    // High uses one midpoint average and one smoother at each BJT stage.
    std::complex<double> wrappers = 1.0;
    if (pc.quality == VibeQualityMode::High && !vp.legacy_saturation) {
        const auto stage = 0.5 * (1.0 + z1) * 0.72 / (1.0 - 0.28 * z1);
        wrappers = stage * stage;
    }
    // run_case fixes stereo width at zero. The wide-voice term vanishes,
    // but studio_process_wet still scales the common signal before mixing.
    const double wet_mid_anchor = 1.0 + pc.depth * 0.045 * chorus_stereo_focus *
                                       (0.55 + 0.45 * mix_center);
    return dry_gain + wet_gain * wet_mid_anchor * wrappers * linear_stage_gain * h_hp * h_gb * h_tilt * h_aa;
}

void run_case(const ProbeCase& pc,
              int n_frames,
              const std::vector<double>& freqs,
              std::ostream& summary_csv,
              std::ostream* confidence_csv,
              std::ostream* trace_csv) {
    using namespace pico2vibe_analysis;
    std::array<float, PERIOD> ol{}, orr{};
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

    const auto sched = run_sample_aware_cycle_schedule(v, pc.rate_hz, pc.sample_rate_hz, n_frames);

    std::vector<std::complex<double>> delay(freqs.size());
    for (size_t j = 0; j < freqs.size(); ++j) {
        delay[j] = std::polar(1.0, -2.0 * kPiD * freqs[j] / static_cast<double>(pc.sample_rate_hz));
    }

    NotchBranchTracker tracker(0.55, 4);
    for (const auto& s : sched.samples) {
        std::vector<double> mag_db(freqs.size());
        for (size_t j = 0; j < freqs.size(); ++j) {
            const auto h = eval_domain_transfer(v, s, pc, delay[j]);
            mag_db[j] = 20.0 * std::log10(std::max(1e-12, std::abs(h)));
        }
        const auto dets = detect_spectrum_minima(freqs, mag_db, 1.0, -0.8);
        tracker.push_frame(s.frame_index, s.time_s, s.phase, dets, s.r1_ohms, s.brightness);
    }

    const auto summaries = tracker.summarize(8, sched.stats.period_s);
    const std::string fp = pico2vibe_cal::optical_calibration_fingerprint(
        pc.nominal ? OpticalModel::make_nominal(v.optical_calibration()) : v.optical_calibration());

    if (trace_csv) {
        for (const auto& br : tracker.branches()) {
            if (br.obs.size() < 8) continue;
            for (const auto& o : br.obs) {
                *trace_csv << pc.id << ',' << domain_name(pc.domain) << ',' << pc.variant << ',' << pc.calibration_id << ','
                           << pc.rate_hz << ',' << pc.depth << ',' << pc.sample_rate_hz << ','
                           << br.id << ',' << o.time_s << ',' << o.phase << ',' << o.freq_hz << ',' << o.depth_db << ','
                           << o.bw_oct << ',' << o.r1_ohms << ',' << o.brightness << '\n';
            }
        }
    }

    for (const auto& s : summaries) {
        summary_csv << pc.id << ',' << domain_name(pc.domain) << ',' << pc.variant << ',' << pc.calibration_id << ',' << fp << ','
                    << pc.rate_hz << ',' << pc.depth << ',' << pc.sample_rate_hz << ','
                    << (pc.nominal ? 1 : 0) << ','
                    << (pc.quality == VibeQualityMode::High ? "high" : "standard") << ','
                    << n_frames << ',' << sched.stats.cycle_coverage << ',' << sched.stats.max_phase_gap << ','
                    << s.branch_id << ',' << s.obs_count << ',' << s.total_frames << ','
                    << s.missing_obs << ',' << s.merged_events << ','
                    << s.detection_confidence << ',' << s.assignment_confidence << ',' << s.temporal_coverage << ','
                    << s.min_hz << ',' << s.max_hz << ','
                    << s.median_hz << ',' << s.geom_mean_hz << ',' << s.excursion_oct << ','
                    << s.min_depth_db << ',' << s.max_depth_db << ',' << s.avg_depth_db << ','
                    << s.avg_bw_oct << ',' << s.max_vel_oct_s << ',' << s.max_accel_oct_s2 << ','
                    << s.frac_low << ',' << s.frac_mid << ',' << s.frac_high << ','
                    << s.rise_fall_asym << ',' << s.rel_phase_cycles << '\n';

        if (confidence_csv) {
            *confidence_csv << pc.id << ',' << domain_name(pc.domain) << ',' << pc.calibration_id << ','
                            << pc.rate_hz << ',' << pc.sample_rate_hz << ',' << s.branch_id << ','
                            << s.obs_count << ',' << s.total_frames << ',' << s.first_frame << ',' << s.last_frame << ','
                            << s.missing_obs << ',' << s.merged_events << ',' << s.boundary_hits << ','
                            << s.detection_confidence << ',' << s.assignment_confidence << ',' << s.temporal_coverage << ','
                            << s.min_hz << ',' << s.max_hz << ',' << s.avg_depth_db << '\n';
        }
    }
}

void write_coverage_before_after(const fs::path& cov_path) {
    pico2vibe_cal::detail::ensure_parent_dir(cov_path);
    std::ofstream out(cov_path);
    if (!out) throw std::runtime_error("Failed to open coverage CSV: " + cov_path.string());
    out << std::setprecision(8);
    out << "sample_rate_hz,rate_hz,n_frames,nominal_cycle_samples,exact_cycle_samples,"
        << "before_total_samples,before_raw_span,before_cycle_coverage,before_max_gap,"
        << "after_total_samples,after_raw_span,after_cycle_coverage,after_max_gap,after_duplicate_endpoint\n";

    struct CovPoint { float sr; float rate; int n_frames; };
    const std::vector<CovPoint> pts = {
        {44100.0f, 0.2f, 192},
        {44100.0f, 1.0f, 192},
        {44100.0f, 4.0f, 192},
        {44100.0f, 7.0f, 192},
        {44100.0f, 12.0f, 192},
        {48000.0f, 1.0f, 192},
        {48000.0f, 4.0f, 192},
        {88200.0f, 4.0f, 192},
        {96000.0f, 1.0f, 192},
        {96000.0f, 4.0f, 192},
        {176400.0f, 4.0f, 192},
        {192000.0f, 4.0f, 192},
        {44100.0f, 4.0f, 64},
        {44100.0f, 4.0f, 128},
        {44100.0f, 4.0f, 256},
        {44100.0f, 4.0f, 512},
    };

    const OpticalCalibration cand_a = pico2vibe_cal::get_optical_calibration("cand_a_m41", true);
    for (const auto& pt : pts) {
        std::array<float, PERIOD> ol{}, orr{};
        auto make_v = [&]() {
            Vibe v(ol.data(), orr.data());
            v.prepare(pt.sr);
            v.set_nominal_components(true);
            v.set_processing_variant(ProcessingVariant::Reference);
            v.set_optical_calibration(cand_a);
            v.set_param(VibeParamId::Depth, 0.85f);
            v.set_param(VibeParamId::LfoRateHz, pt.rate);
            v.set_param(VibeParamId::SweepMin, 0.58f);
            v.set_param(VibeParamId::SweepMax, 0.98f);
            v.set_param(VibeParamId::Mix, 0.50f);
            v.set_param(VibeParamId::Feedback, 0.0f);
            v.set_param(VibeParamId::DriftAmount, 0.0f);
            v.set_param(VibeParamId::StereoWidth, 0.0f);
            v.reseed(1u);
            v.snap_smoothed_params();
            return v;
        };

        Vibe v_before = make_v();
        const auto res_before = pico2vibe_analysis::run_legacy_truncated_cycle_schedule(v_before, pt.rate, pt.sr, pt.n_frames);
        Vibe v_after = make_v();
        const auto res_after = pico2vibe_analysis::run_sample_aware_cycle_schedule(v_after, pt.rate, pt.sr, pt.n_frames);

        out << pt.sr << ',' << pt.rate << ',' << pt.n_frames << ','
            << res_after.stats.nominal_cycle_samples << ',' << res_after.stats.exact_cycle_samples << ','
            << res_before.stats.total_samples_advanced << ',' << res_before.stats.raw_phase_span << ','
            << res_before.stats.cycle_coverage << ',' << res_before.stats.max_phase_gap << ','
            << res_after.stats.total_samples_advanced << ',' << res_after.stats.raw_phase_span << ','
            << res_after.stats.cycle_coverage << ',' << res_after.stats.max_phase_gap << ','
            << (res_after.stats.duplicate_endpoint ? 1 : 0) << '\n';
    }
    out.flush();
    if (!out) throw std::runtime_error("Failed writing coverage CSV");
}

}  // namespace

int main(int argc, char** argv) {
    try {
        fs::path out_csv = "docs/regression/m5-1/notch-branch-summary.csv";
        fs::path confidence_csv = "docs/regression/m5-1/notch-tracking-confidence.csv";
        fs::path coverage_csv = "docs/regression/m5-1/cycle-coverage-before-after.csv";
        fs::path trace_path = "build/m5-1/notch_traces.csv";
        int n_frames = 192;

        for (int i = 1; i < argc; ++i) {
            std::string arg = argv[i];
            auto next = [&]() -> std::string {
                if (i + 1 >= argc) throw std::runtime_error("Missing value for " + arg);
                return argv[++i];
            };
            if (arg == "--out-csv") out_csv = next();
            else if (arg == "--confidence-csv") confidence_csv = next();
            else if (arg == "--coverage-csv") coverage_csv = next();
            else if (arg == "--trace-csv") trace_path = next();
            else if (arg == "--n-frames") {
                n_frames = std::stoi(next());
                if (n_frames < 16) throw std::runtime_error("--n-frames must be >= 16");
            } else {
                throw std::runtime_error("Unknown arg: " + arg);
            }
        }

        const fs::path outputs[] = {out_csv, confidence_csv, trace_path, coverage_csv};
        for (int i = 0; i < 4; ++i) {
            for (int j = 0; j < i; ++j) {
                const auto& a = outputs[i];
                const auto& b = outputs[j];
                if (fs::weakly_canonical(fs::absolute(a)) == fs::weakly_canonical(fs::absolute(b)) ||
                    (fs::exists(a) && fs::exists(b) && fs::equivalent(a, b)))
                    throw std::runtime_error("Notch CSV paths must be distinct");
            }
        }
        pico2vibe_cal::detail::ensure_parent_dir(out_csv);
        pico2vibe_cal::detail::ensure_parent_dir(confidence_csv);
        pico2vibe_cal::detail::ensure_parent_dir(trace_path);

        std::ofstream sum(out_csv);
        std::ofstream conf(confidence_csv);
        std::ofstream trc(trace_path);
        if (!sum || !conf || !trc) {
            throw std::runtime_error("Failed to open notch analysis output streams");
        }
        sum << std::setprecision(7);
        conf << std::setprecision(7);
        trc << std::setprecision(7);

        sum << "case_id,domain,variant,calibration_id,calibration_fingerprint,rate_hz,depth,sample_rate_hz,nominal,quality,"
            << "n_frames,cycle_coverage,max_phase_gap,"
            << "branch_id,obs_count,total_frames,missing_obs,merged_events,"
            << "detection_confidence,assignment_confidence,temporal_coverage,"
            << "min_hz,max_hz,median_hz,geom_mean_hz,excursion_oct,"
            << "min_depth_db,max_depth_db,avg_depth_db,avg_bw_oct,max_vel_oct_s,max_accel_oct_s2,"
            << "frac_low,frac_mid,frac_high,rise_fall_asym,rel_phase_cycles\n";
        conf << "case_id,domain,calibration_id,rate_hz,sample_rate_hz,branch_id,"
             << "obs_count,total_frames,first_frame,last_frame,missing_obs,merged_events,boundary_hits,"
             << "detection_confidence,assignment_confidence,temporal_coverage,min_hz,max_hz,avg_depth_db\n";
        trc << "case_id,domain,variant,calibration_id,rate_hz,depth,sample_rate_hz,branch_id,time_s,phase,freq_hz,depth_db,bw_oct,r1_ohms,brightness\n";

        const OpticalCalibration cal_a = pico2vibe_cal::get_optical_calibration("cand_a_m41");
        std::vector<ProbeCase> cases;

        // 1. Domain A vs Domain B comparison on Studio vs Reference (Classic window)
        for (MeasurementDomain dom : {MeasurementDomain::TargetNetwork, MeasurementDomain::EffectiveNetwork}) {
            cases.push_back({"studio_classic_1hz", "studio", "cand_a_m41", dom, 1.0f, 0.76f, 0.56f, 0.96f, 0.50f, 44100.0f, VibeQualityMode::High, VibeVoicing::ClassicChorus, true, false, cal_a});
            cases.push_back({"studio_classic_std_1hz", "studio", "cand_a_m41", dom, 1.0f, 0.76f, 0.56f, 0.96f, 0.50f, 44100.0f, VibeQualityMode::Standard, VibeVoicing::ClassicChorus, true, false, cal_a});
            cases.push_back({"ref_classic_win_1hz", "reference", "cand_a_m41", dom, 1.0f, 0.76f, 0.56f, 0.96f, 0.50f, 44100.0f, VibeQualityMode::High, VibeVoicing::ClassicChorus, true, true, cal_a});
        }

        // 2. Speed sweep (including 4 Hz previously truncated to 55.7%) & depth sweep in Domain A
        for (float sp : {0.2f, 1.0f, 4.0f, 7.0f}) {
            cases.push_back({"ref_m41_sp_" + std::to_string(sp), "reference", "cand_a_m41", MeasurementDomain::TargetNetwork, sp, 0.85f, 0.58f, 0.98f, 0.50f, 44100.0f, VibeQualityMode::High, VibeVoicing::ClassicChorus, true, true, cal_a});
        }
        for (float dp : {0.2f, 0.5f, 0.85f, 1.0f}) {
            cases.push_back({"ref_m41_dp_" + std::to_string(dp), "reference", "cand_a_m41", MeasurementDomain::TargetNetwork, 1.0f, dp, 0.58f, 0.98f, 0.50f, 44100.0f, VibeQualityMode::High, VibeVoicing::ClassicChorus, true, true, cal_a});
        }

        // 3. Varied vs nominal, quality update cadence (Standard vs High), and sample rates (44.1 / 48 / 96 / 192 kHz)
        cases.push_back({"ref_varied_1hz", "reference", "cand_a_m41", MeasurementDomain::TargetNetwork, 1.0f, 0.85f, 0.58f, 0.98f, 0.50f, 44100.0f, VibeQualityMode::High, VibeVoicing::ClassicChorus, false, true, cal_a});
        cases.push_back({"ref_std_1hz", "reference", "cand_a_m41", MeasurementDomain::EffectiveNetwork, 1.0f, 0.85f, 0.58f, 0.98f, 0.50f, 44100.0f, VibeQualityMode::Standard, VibeVoicing::ClassicChorus, true, true, cal_a});
        cases.push_back({"ref_high_eff_1hz", "reference", "cand_a_m41", MeasurementDomain::EffectiveNetwork, 1.0f, 0.85f, 0.58f, 0.98f, 0.50f, 44100.0f, VibeQualityMode::High, VibeVoicing::ClassicChorus, true, true, cal_a});
        for (float sr : {48000.0f, 96000.0f, 192000.0f}) {
            cases.push_back({"ref_" + std::to_string(static_cast<int>(sr / 1000)) + "k_1hz", "reference", "cand_a_m41", MeasurementDomain::TargetNetwork, 1.0f, 0.85f, 0.58f, 0.98f, 0.50f, sr, VibeQualityMode::High, VibeVoicing::ClassicChorus, true, true, cal_a});
        }
        cases.push_back({"ref_fullspan_1hz", "reference", "cand_a_m41", MeasurementDomain::TargetNetwork, 1.0f, 0.85f, 0.0f, 1.0f, 0.50f, 44100.0f, VibeQualityMode::High, VibeVoicing::ClassicChorus, true, true, cal_a});

        // 4. All 6 authoritative ablation calibration candidates across 1 Hz and 7 Hz (to expose thermal lag & speed compression)
        for (const auto& rec : pico2vibe_cal::calibration_registry()) {
            for (float sp : {1.0f, 7.0f}) {
                const std::string sp_tag = (sp > 2.0f) ? "7hz" : "1hz";
                cases.push_back({"ablation_" + rec.candidate_id + "_" + sp_tag, "reference", rec.candidate_id, MeasurementDomain::TargetNetwork,
                                 sp, 0.85f, 0.58f, 0.98f, 0.50f, 44100.0f, VibeQualityMode::High, VibeVoicing::ClassicChorus, true, true, rec.cal});
            }
        }

        for (const auto& pc : cases) {
            const double f_max = std::min(20000.0, 0.48 * static_cast<double>(pc.sample_rate_hz));
            constexpr int kBins = 2048;
            std::vector<double> freqs(kBins);
            for (int j = 0; j < kBins; ++j) {
                freqs[static_cast<size_t>(j)] = 10.0 * std::pow(f_max / 10.0, static_cast<double>(j) / (kBins - 1));
            }
            const bool write_trace = (pc.id.rfind("ablation_", 0) == 0 || pc.id == "studio_classic_1hz" || pc.id == "ref_classic_win_1hz");
            run_case(pc, n_frames, freqs, sum, &conf, write_trace ? &trc : nullptr);
        }

        sum.flush();
        conf.flush();
        trc.flush();
        if (!sum || !conf || !trc) {
            throw std::runtime_error("Failed writing notch analysis CSV files");
        }

        write_coverage_before_after(coverage_csv);

        std::cout << "notch_branch_analysis complete: " << out_csv << " (" << cases.size() << " cases)\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "notch_branch_analysis error: " << e.what() << '\n';
        return 1;
    }
}
