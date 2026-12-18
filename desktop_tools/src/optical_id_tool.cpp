#include "dsp/vibe_core.hpp"
#include "optical_calibrations.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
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

std::ofstream open_grid_csv(const fs::path& path) {
    std::ofstream stream(path);
    if (!stream) throw std::runtime_error("Cannot open CSV: " + path.string());
    return stream;
}

void finish_grid_csv(std::ofstream& stream, const fs::path& path) {
    stream.close();  // flush pending data and check both write and close errors
    if (!stream) throw std::runtime_error("Cannot write CSV: " + path.string());
}

constexpr double kPiD = 3.14159265358979323846;

constexpr float kExtendedSpeeds[14] = {
    0.1f, 0.2f, 0.3f, 0.5f, 0.75f, 1.0f, 1.5f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f
};

constexpr float kM21Speeds[6] = {0.2f, 0.5f, 1.0f, 2.0f, 4.0f, 7.0f};
constexpr float kM21Depths[5] = {0.15f, 0.35f, 0.60f, 0.85f, 1.0f};

struct OptConfig {
    std::string mode = "extended-grid";
    fs::path out_dir = "build/m5-1/optics";
    fs::path export_manifest_json;
    fs::path export_manifest_csv;
    fs::path export_fingerprints_csv;
    fs::path ablation_csv;
    fs::path trajectory_csv;
    std::string candidate_id = "cand_a_m41";
    float sample_rate = 44100.0f;
    float sweep_min = 0.58f;
    float sweep_max = 0.98f;
    float lag = 1.0f;
    bool nominal = true;
    uint32_t seed = 1u;
    bool cds_power_law = false;
    bool bench = false;
    OpticalCalibration cal{};
    bool export_trajectories = false;
};

struct TrajectoryResult {
    float speed_hz = 0.0f;
    float intensity = 0.0f;
    std::array<double, 4> r_min{1e30, 1e30, 1e30, 1e30};
    std::array<double, 4> r_max{};
    std::array<double, 4> r_arith{};
    std::array<double, 4> r_geom{};
    std::array<double, 4> g_mean{};
    std::array<double, 4> r_p10{}, r_p25{}, r_p50{}, r_p75{}, r_p90{};
    std::array<double, 4> r_lag_cycles{}, r_rise_s{}, r_fall_s{}, r_asym{};
    double b_min = 1e30, b_max = 0.0, b_mean = 0.0;
    double b_h1 = 0.0, b_h2 = 0.0, b_h3 = 0.0;
    double t_min = 1e30, t_max = 0.0, t_mean = 0.0;
    double lamp_lag_cycles = 0.0, lamp_rise_s = 0.0, lamp_fall_s = 0.0, lamp_asym = 0.0;
    double total_samples = 0.0;
};

// Optional offline-only CdS linear conductance law: G(b) = Gd + (Gl - Gd) * b^exp
struct CdsCellCurve {
    std::array<double, 65> g_lut{};
    double r_min = 1000.0;
    double r_max = 1.0e6;
};

double lookup_65(const std::array<double, 65>& lut, double v) {
    const double clamped = std::max(0.0, std::min(1.0, v));
    const double p = clamped * 64.0;
    const int i = static_cast<int>(p);
    return (i >= 64) ? lut[64] : (lut[i] + (p - i) * (lut[i + 1] - lut[i]));
}

TrajectoryResult run_trajectory(const OpticalCalibration& cal, float rate_hz, float intensity,
                                float sweep_min, float sweep_max, float fs_hz,
                                bool nominal, uint32_t seed, bool cds_power_law,
                                std::ofstream* traj_csv = nullptr, const std::string& label = "",
                                float lag = 1.0f, const std::string& candidate_id = "") {
    if (!std::isfinite(fs_hz) || fs_hz < kMinVibeSampleRateHz || fs_hz > kMaxVibeSampleRateHz) {
        throw std::runtime_error("Sample rate out of supported range [8000..384000]");
    }
    if (!std::isfinite(rate_hz) || rate_hz <= 0.0f) {
        throw std::runtime_error("LFO rate must be positive and finite");
    }
    OpticalCalibration eff = cal;
    if (nominal) eff.tolerance = 0.0f;

    OpticalModel model;
    model.prepare(fs_hz);
    model.configure(eff, seed);
    model.set_lag(lag);
    model.reset();

    std::array<CdsCellCurve, 4> cds{};
    if (cds_power_law) {
        for (int c = 0; c < 4; ++c) {
            const double rmin = model.cell_min(c);
            const double rmax = model.cell_max(c);
            const double rmean = eff.cells[c].measuredMeanResistance;
            const double g_dark = 1.0 / rmax;
            const double g_light = 1.0 / rmin;
            const double g_mean_target = 1.0 / rmean;
            const double frac = std::max(1e-4, std::min(0.9999, (g_mean_target - g_dark) / (g_light - g_dark)));
            const double exp_c = std::max(0.3, std::min(6.0, (std::log(frac) / std::log(0.5)) * (eff.ldrCurve / 1.2) * eff.cells[c].sensitivity));
            cds[c].r_min = rmin;
            cds[c].r_max = rmax;
            for (int j = 0; j <= 64; ++j) {
                const double b = static_cast<double>(j) / 64.0;
                cds[c].g_lut[j] = g_dark + (g_light - g_dark) * std::pow(b, exp_c);
            }
        }
    }

    EffectLFO osc;
    VibeUserParams user{};
    user.lfo_rate_hz = rate_hz;
    user.drift_amount = 0.0f;
    user.stereo_width = 0.0f;
    VibeTuningParams tuning{};

    const float inv_fs = 1.0f / fs_hz;
    const int settle_samples = static_cast<int>(std::ceil(std::max(5.0 / std::max(0.05f, rate_hz), 3.0) * fs_hz));
    const int cycles_to_capture = (intensity <= 1e-6f) ? 1 : 4;
    const int capture_samples = static_cast<int>(std::ceil((cycles_to_capture / std::max(0.05f, rate_hz)) * fs_hz));
    const int obs_stride = std::max(1, std::min(32, capture_samples / 512));
    const int store_mult = std::max(1, (capture_samples / 512) / obs_stride);
    const int store_stride = obs_stride * store_mult;

    std::array<std::vector<double>, 4> r_samples;
    for (int c = 0; c < 4; ++c) r_samples[c].reserve(static_cast<size_t>(capture_samples / store_stride + 8));

    TrajectoryResult res;
    res.speed_hz = rate_hz;
    res.intensity = intensity;
    res.total_samples = static_cast<double>(capture_samples);

    double b_sum = 0.0, t_sum = 0.0;
    double b_cs = 0.0, b_sn = 0.0, d_cs = 0.0, d_sn = 0.0;
    std::array<double, 4> r_cs{}, r_sn{}, r_logsum{}, r_sum{}, g_sum{};
    int obs_count = 0;

    std::array<double, 4> cds_light{};
    const double cds_up = -std::expm1(-1.0 / (fs_hz * std::max(0.0005f, eff.ldrAttack)));
    const double cds_dn = -std::expm1(-1.0 / (fs_hz * std::max(0.0005f, eff.ldrRelease)));

    std::vector<double> b_cycle;
    b_cycle.reserve(512);
    const int one_cycle_samples = std::max(8, static_cast<int>(std::ceil((1.0f / std::max(0.05f, rate_hz)) * fs_hz)));
    const int cycle_stride = std::max(1, one_cycle_samples / 256);
    const int last_cycle_start = std::max(0, capture_samples - one_cycle_samples);
    const int total = settle_samples + capture_samples;
    for (int i = 0; i < total; ++i) {
        float excitation = 0.0f, unused = 0.0f;
        osc.processSample(&excitation, &unused, user, tuning, LfoShape::Sine,
                          VibeProfile::Classic, 0.0f, 0.0f, inv_fs, true);
        const OpticalFrame& f = model.process_sample(osc.phase_left(), excitation, intensity, sweep_min, sweep_max);

        if (i >= settle_samples) {
            const int local = i - settle_samples;
            if (local >= last_cycle_start && ((local - last_cycle_start) % cycle_stride) == 0) {
                b_cycle.push_back(static_cast<double>(f.brightness));
            }
        }

        std::array<double, 4> r_cur{};
        if (cds_power_law) {
            for (int c = 0; c < 4; ++c) {
                const double br = static_cast<double>(f.brightness);
                cds_light[c] += ((br > cds_light[c]) ? cds_up : cds_dn) * (br - cds_light[c]);
                if (i >= settle_samples && ((i - settle_samples) % obs_stride) == 0) {
                    const double g = lookup_65(cds[c].g_lut, cds_light[c]);
                    r_cur[c] = std::max(cds[c].r_min, std::min(cds[c].r_max, 1.0 / std::max(1e-12, g)));
                }
            }
        } else {
            for (int c = 0; c < 4; ++c) r_cur[c] = static_cast<double>(f.resistance[c]);
        }

        if (i >= settle_samples) {
            const int local = i - settle_samples;
            if ((local % obs_stride) != 0) continue;

            const double b = static_cast<double>(f.brightness);
            const double temp = static_cast<double>(model.temperature());
            const double ph = 2.0 * kPiD * static_cast<double>(f.phase);
            const double cp = std::cos(ph), sp = std::sin(ph);

            res.b_min = std::min(res.b_min, b);
            res.b_max = std::max(res.b_max, b);
            b_sum += b;

            res.t_min = std::min(res.t_min, temp);
            res.t_max = std::max(res.t_max, temp);
            t_sum += temp;

            b_cs += b * cp;
            b_sn += b * sp;
            d_cs += static_cast<double>(f.drive) * cp;
            d_sn += static_cast<double>(f.drive) * sp;

            const bool store = (local % store_stride) == 0;
            for (int c = 0; c < 4; ++c) {
                const double rc = r_cur[c];
                res.r_min[c] = std::min(res.r_min[c], rc);
                res.r_max[c] = std::max(res.r_max[c], rc);
                r_sum[c] += rc;
                r_logsum[c] += std::log(rc);
                g_sum[c] += 1.0 / rc;
                r_cs[c] += -rc * cp;
                r_sn[c] += -rc * sp;
                if (store) r_samples[c].push_back(rc);
            }
            if (traj_csv && store && local < capture_samples / 2) {
                if (!candidate_id.empty()) *traj_csv << candidate_id << ',';
                *traj_csv << label << ',' << rate_hz << ',' << intensity << ','
                          << (static_cast<double>(local) / fs_hz) << ',' << f.phase << ','
                          << f.drive << ',' << temp << ',' << b;
                for (int c = 0; c < 4; ++c) *traj_csv << ',' << r_cur[c];
                *traj_csv << '\n';
            }
            ++obs_count;
        }
    }

    const double inv_obs = 1.0 / std::max(1, obs_count);
    res.b_mean = b_sum * inv_obs;
    res.t_mean = t_sum * inv_obs;
    const double d_ang = std::atan2(d_sn, d_cs);
    res.lamp_lag_cycles = (intensity > 1e-6f) ? std::remainder(std::atan2(b_sn, b_cs) - d_ang, 2.0 * kPiD) / (2.0 * kPiD) : 0.0;
    if (intensity > 1e-6f && b_cycle.size() >= 8) {
        auto min_it = std::min_element(b_cycle.begin(), b_cycle.end());
        auto max_it = std::max_element(b_cycle.begin(), b_cycle.end());
        const size_t imin = static_cast<size_t>(min_it - b_cycle.begin());
        const size_t imax = static_cast<size_t>(max_it - b_cycle.begin());
        const size_t ncyc = b_cycle.size();
        const double b10 = *min_it + 0.1 * (*max_it - *min_it);
        const double b90 = *min_it + 0.9 * (*max_it - *min_it);
        const double dt = static_cast<double>(cycle_stride) / fs_hz;
        auto interval = [&](size_t start, bool rise) -> double {
            double t10 = -1.0, t90 = -1.0;
            for (size_t j = 1; j <= ncyc; ++j) {
                const double a = b_cycle[(start + j - 1) % ncyc];
                const double bb = b_cycle[(start + j) % ncyc];
                auto crosses = [&](double lvl) { return rise ? (a < lvl && bb >= lvl) : (a > lvl && bb <= lvl); };
                if (t10 < 0.0 && crosses(b10)) t10 = (static_cast<double>(j - 1) + (b10 - a) / (bb - a)) * dt;
                if (t90 < 0.0 && crosses(b90)) t90 = (static_cast<double>(j - 1) + (b90 - a) / (bb - a)) * dt;
            }
            return (t10 >= 0.0 && t90 >= 0.0) ? std::abs(t90 - t10) : 0.0;
        };
        res.lamp_rise_s = interval(imin, true);
        res.lamp_fall_s = interval(imax, false);
        res.lamp_asym = (res.lamp_rise_s > 1e-9) ? (res.lamp_fall_s / res.lamp_rise_s) : 1.0;

        // First 3 modulation harmonics of brightness over one cycle
        for (int h = 1; h <= 3; ++h) {
            double csum = 0.0, ssum = 0.0;
            for (size_t j = 0; j < ncyc; ++j) {
                const double ang = 2.0 * kPiD * h * static_cast<double>(j) / static_cast<double>(ncyc);
                csum += b_cycle[j] * std::cos(ang);
                ssum += b_cycle[j] * std::sin(ang);
            }
            const double amp = 2.0 * std::hypot(csum, ssum) / static_cast<double>(ncyc);
            if (h == 1) res.b_h1 = amp;
            else if (h == 2) res.b_h2 = amp;
            else res.b_h3 = amp;
        }
    }

    for (int c = 0; c < 4; ++c) {
        res.r_arith[c] = r_sum[c] * inv_obs;
        res.r_geom[c] = std::exp(r_logsum[c] * inv_obs);
        res.g_mean[c] = g_sum[c] * inv_obs;
        res.r_lag_cycles[c] = (intensity > 1e-6f) ? std::remainder(std::atan2(r_sn[c], r_cs[c]) - d_ang, 2.0 * kPiD) / (2.0 * kPiD) : 0.0;

        auto& vec = r_samples[c];
        std::sort(vec.begin(), vec.end());
        auto pct = [&](double q) -> double {
            if (vec.empty()) return 0.0;
            const double pos = q * static_cast<double>(vec.size() - 1);
            const size_t lo = static_cast<size_t>(pos);
            const size_t hi = std::min(vec.size() - 1, lo + 1);
            return vec[lo] + (pos - lo) * (vec[hi] - vec[lo]);
        };
        res.r_p10[c] = pct(0.10);
        res.r_p25[c] = pct(0.25);
        res.r_p50[c] = pct(0.50);
        res.r_p75[c] = pct(0.75);
        res.r_p90[c] = pct(0.90);
    }

    return res;
}

struct AggregateStats {
    std::array<double, 4> min{1e30, 1e30, 1e30, 1e30};
    std::array<double, 4> max{};
    std::array<double, 4> arith_mean{};
    std::array<double, 4> geom_mean{};
    std::array<double, 4> harm_mean{};  // 1 / mean(G)
    std::array<double, 4> g_mean{};     // mean(G) in S
    std::array<double, 4> p10{}, p25{}, p50{}, p75{}, p90{};
    std::array<double, 4> log_err{};    // log(arith_mean / paper_mean)
    std::array<double, 4> geom_log_err{};
};

template <typename SpeedIt, typename DepthIt>
AggregateStats eval_grid(const OpticalCalibration& cal, SpeedIt sp_begin, SpeedIt sp_end,
                         DepthIt dp_begin, DepthIt dp_end, float sweep_min, float sweep_max,
                         float fs_hz, bool nominal, uint32_t seed, bool cds_power_law,
                         bool time_weighted, std::vector<TrajectoryResult>* out_rows = nullptr,
                         float lag = 1.0f) {
    AggregateStats agg{};
    std::array<double, 4> sum_arith{}, sum_log_arith{}, sum_g{}, weight_sum{};
    std::array<double, 4> sum_p10{}, sum_p25{}, sum_p50{}, sum_p75{}, sum_p90{};

    for (auto sit = sp_begin; sit != sp_end; ++sit) {
        for (auto dit = dp_begin; dit != dp_end; ++dit) {
            TrajectoryResult tr = run_trajectory(cal, *sit, *dit, sweep_min, sweep_max, fs_hz, nominal, seed, cds_power_law, nullptr, "", lag);
            if (out_rows) out_rows->push_back(tr);
            const double w = time_weighted ? tr.total_samples : 1.0;
            for (int c = 0; c < 4; ++c) {
                agg.min[c] = std::min(agg.min[c], tr.r_min[c]);
                agg.max[c] = std::max(agg.max[c], tr.r_max[c]);
                sum_arith[c] += w * tr.r_arith[c];
                sum_log_arith[c] += w * std::log(tr.r_geom[c]);
                sum_g[c] += w * tr.g_mean[c];
                sum_p10[c] += w * tr.r_p10[c];
                sum_p25[c] += w * tr.r_p25[c];
                sum_p50[c] += w * tr.r_p50[c];
                sum_p75[c] += w * tr.r_p75[c];
                sum_p90[c] += w * tr.r_p90[c];
                weight_sum[c] += w;
            }
        }
    }
    for (int c = 0; c < 4; ++c) {
        agg.arith_mean[c] = sum_arith[c] / weight_sum[c];
        agg.geom_mean[c] = std::exp(sum_log_arith[c] / weight_sum[c]);
        agg.g_mean[c] = sum_g[c] / weight_sum[c];
        agg.harm_mean[c] = 1.0 / agg.g_mean[c];
        agg.p10[c] = sum_p10[c] / weight_sum[c];
        agg.p25[c] = sum_p25[c] / weight_sum[c];
        agg.p50[c] = sum_p50[c] / weight_sum[c];
        agg.p75[c] = sum_p75[c] / weight_sum[c];
        agg.p90[c] = sum_p90[c] / weight_sum[c];
        const double pmean = static_cast<double>(kDafxCells[c].measuredMeanResistance);
        agg.log_err[c] = std::log(agg.arith_mean[c] / pmean);
        agg.geom_log_err[c] = std::log(agg.geom_mean[c] / pmean);
    }
    return agg;
}

double greybox_chorus_main_notch_hz(const std::array<double, 4>& res_ohms) {
    constexpr double caps[4] = {15.0e-9, 220.0e-9, 470.0e-12, 4.7e-9};
    constexpr double ge[4] = {1.01, 0.98, 0.97, 0.95};
    constexpr double gc[4] = {1.11, 1.09, 1.10, 1.09};
    constexpr double cdc = 1.0e-6;
    constexpr double sr = 44100.0;
    double best_f = 0.0, best_db = 1e9;
    for (int k = 0; k < 1024; ++k) {
        const double f = 30.0 * std::pow(18000.0 / 30.0, static_cast<double>(k) / 1023.0);
        const std::complex<double> z1 = std::polar(1.0, -2.0 * kPiD * f / sr);
        std::complex<double> h(1.0, 0.0);
        for (int s = 0; s < 4; ++s) {
            const auto coef = greybox_stage_coefficients(
                static_cast<float>(4700.0 + res_ohms[s]),
                static_cast<float>(caps[s]),
                static_cast<float>(cdc),
                static_cast<float>(ge[s]),
                static_cast<float>(gc[s]),
                static_cast<float>(sr));
            h *= (static_cast<double>(coef.b0) + static_cast<double>(coef.b1) * z1) /
                 (1.0 + static_cast<double>(coef.a1) * z1);
        }
        const double db = 20.0 * std::log10(std::max(1e-12, std::abs(0.5 + 0.5 * h)));
        if (db < best_db) { best_db = db; best_f = f; }
    }
    return best_f;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        OptConfig cfg;
        cfg.cal = pico2vibe_cal::get_optical_calibration("cand_a_m41");
        bool cal_overridden = false;
        for (int i = 1; i < argc; ++i) {
            std::string arg = argv[i];
            auto next = [&]() -> std::string {
                if (i + 1 >= argc) throw std::runtime_error("Missing value for " + arg);
                return argv[++i];
            };
            auto parse_float = [&](const std::string& val, const char* name) -> float {
                size_t idx = 0;
                const float v = std::stof(val, &idx);
                if (idx != val.size() || !std::isfinite(v)) {
                    throw std::runtime_error(std::string("Invalid numeric value for ") + name + ": " + val);
                }
                return v;
            };
            if (arg == "--mode") cfg.mode = next();
            else if (arg == "--out-dir") cfg.out_dir = next();
            else if (arg == "--export-manifest") cfg.export_manifest_json = next();
            else if (arg == "--export-manifest-csv") cfg.export_manifest_csv = next();
            else if (arg == "--export-fingerprints-csv") cfg.export_fingerprints_csv = next();
            else if (arg == "--ablation-csv") cfg.ablation_csv = next();
            else if (arg == "--trajectory-csv") cfg.trajectory_csv = next();
            else if (arg == "--candidate") {
                cfg.candidate_id = next();
                cfg.cal = pico2vibe_cal::get_optical_calibration(cfg.candidate_id);
                cal_overridden = false;
            }
            else if (arg == "--sample-rate") {
                cfg.sample_rate = parse_float(next(), "--sample-rate");
                if (cfg.sample_rate < kMinVibeSampleRateHz || cfg.sample_rate > kMaxVibeSampleRateHz) {
                    throw std::runtime_error("--sample-rate out of [8000..384000]");
                }
            }
            else if (arg == "--sweep-min") cfg.sweep_min = parse_float(next(), "--sweep-min");
            else if (arg == "--sweep-max") cfg.sweep_max = parse_float(next(), "--sweep-max");
            else if (arg == "--lag") cfg.lag = parse_float(next(), "--lag");
            else if (arg == "--nominal") cfg.nominal = true;
            else if (arg == "--varied") cfg.nominal = false;
            else if (arg == "--cds-power-law") cfg.cds_power_law = true;
            else if (arg == "--lamp-attack") { cfg.cal.lampAttack = parse_float(next(), "--lamp-attack"); cal_overridden = true; }
            else if (arg == "--lamp-release") { cfg.cal.lampRelease = parse_float(next(), "--lamp-release"); cal_overridden = true; }
            else if (arg == "--lamp-gamma") { cfg.cal.lampGamma = parse_float(next(), "--lamp-gamma"); cal_overridden = true; }
            else if (arg == "--lamp-bias") { cfg.cal.lampBias = parse_float(next(), "--lamp-bias"); cal_overridden = true; }
            else if (arg == "--intensity-bias") { cfg.cal.intensityBias = parse_float(next(), "--intensity-bias"); cal_overridden = true; }
            else if (arg == "--lamp-drive") { cfg.cal.lampDrive = parse_float(next(), "--lamp-drive"); cal_overridden = true; }
            else if (arg == "--ldr-attack") { cfg.cal.ldrAttack = parse_float(next(), "--ldr-attack"); cal_overridden = true; }
            else if (arg == "--ldr-release") { cfg.cal.ldrRelease = parse_float(next(), "--ldr-release"); cal_overridden = true; }
            else if (arg == "--ldr-curve") { cfg.cal.ldrCurve = parse_float(next(), "--ldr-curve"); cal_overridden = true; }
            else if (arg == "--region-power") { cfg.cal.regionPower = parse_float(next(), "--region-power"); cal_overridden = true; }
            else if (arg == "--tolerance") { cfg.cal.tolerance = parse_float(next(), "--tolerance"); cal_overridden = true; }
            else if (arg == "--export-trajectories") cfg.export_trajectories = true;
            else throw std::runtime_error("Unknown arg: " + arg);
        }

        if (cal_overridden) {
            cfg.candidate_id = "custom_override";
        }
        std::string reason;
        if (!pico2vibe_cal::validate_optical_calibration(cfg.cal, reason)) {
            throw std::runtime_error("Invalid calibration: " + reason);
        }

        if (!cfg.export_manifest_json.empty()) {
            pico2vibe_cal::write_calibration_manifest_json(cfg.export_manifest_json);
        }
        if (!cfg.export_manifest_csv.empty()) {
            pico2vibe_cal::write_calibration_manifest_csv(cfg.export_manifest_csv);
        }
        if (!cfg.export_fingerprints_csv.empty()) {
            pico2vibe_cal::write_calibration_fingerprints_csv(cfg.export_fingerprints_csv);
        }
        if (cfg.mode == "manifest-only") {
            return 0;
        }

        if (cfg.mode == "ablation") {
            const fs::path ab_path = cfg.ablation_csv.empty() ? (cfg.out_dir / "calibration-ablation.csv") : cfg.ablation_csv;
            const fs::path tr_path = cfg.trajectory_csv.empty() ? (cfg.out_dir / "optical-trajectory-comparison.csv") : cfg.trajectory_csv;
            pico2vibe_cal::detail::ensure_parent_dir(ab_path);
            pico2vibe_cal::detail::ensure_parent_dir(tr_path);

            std::ofstream ab(ab_path);
            std::ofstream tr_out(tr_path);
            if (!ab || !tr_out) throw std::runtime_error("Failed to open ablation CSV outputs");
            ab << std::setprecision(8);
            tr_out << std::setprecision(8);
            ab << "row_type,domain,candidate_id,fingerprint,nominal,sweep_min,sweep_max,lag,"
               << "r1_arith_ohms,r2_arith_ohms,r3_arith_ohms,r4_arith_ohms,"
               << "r1_err_pct,r2_err_pct,r3_err_pct,r4_err_pct,hw_rms_log_err,hw_rms_rel_err_pct,"
               << "r1_geom_ohms,r2_geom_ohms,r3_geom_ohms,r4_geom_ohms,"
               << "g1_mean_s,g2_mean_s,g3_mean_s,g4_mean_s,"
               << "r1_min_ohms,r2_min_ohms,r3_min_ohms,r4_min_ohms,"
               << "r1_max_ohms,r2_max_ohms,r3_max_ohms,r4_max_ohms,"
               << "r1_p10,r1_p25,r1_p50,r1_p75,r1_p90,"
               << "probe_0p2hz_b_exc,probe_1hz_b_exc,probe_7hz_b_exc,fast_slow_b_ratio,"
               << "probe_1hz_t_exc,probe_1hz_lamp_lag_cyc,"
               << "probe_1hz_r1_lag_cyc,probe_1hz_r2_lag_cyc,probe_1hz_r3_lag_cyc,probe_1hz_r4_lag_cyc,"
               << "probe_1hz_rise_fall_asym,fast_slow_r1_ratio,probe_1hz_r1_ratio,"
               << "principal_notch_est_hz,cascade_chorus_notch_hz,b_h1_amp,b_h2_amp,b_h3_amp\n";
            tr_out << "candidate_id,label,speed_hz,intensity,time_s,phase,drive,temp,brightness,r1,r2,r3,r4\n";

            struct DomainSpec {
                std::string id;
                std::vector<float> speeds;
                std::vector<float> depths;
                float smin, smax, lag;
                bool nominal, time_weighted;
                float probe_depth;
            };
            std::vector<float> ext_sp(std::begin(kExtendedSpeeds), std::end(kExtendedSpeeds));
            std::vector<float> m21_sp(std::begin(kM21Speeds), std::end(kM21Speeds));
            std::vector<float> m21_dp(std::begin(kM21Depths), std::end(kM21Depths));
            std::vector<float> nz_dp(10);
            for (int i = 1; i <= 10; ++i) nz_dp[i - 1] = 0.1f * static_cast<float>(i);
            std::vector<float> all_dp(11);
            for (int i = 0; i <= 10; ++i) all_dp[i] = 0.1f * static_cast<float>(i);

            const std::vector<DomainSpec> domains = {
                {"m21_6x5_varied", m21_sp, m21_dp, 0.58f, 0.98f, 1.0f, false, false, 0.85f},
                {"m21_6x5_nominal", m21_sp, m21_dp, 0.58f, 0.98f, 1.0f, true, false, 0.85f},
                {"ext_14x10_equal", ext_sp, nz_dp, 0.58f, 0.98f, 1.0f, true, false, 0.85f},
                {"ext_14x11_all", ext_sp, all_dp, 0.58f, 0.98f, 1.0f, true, false, 0.85f},
                {"ext_14x10_time_weighted", ext_sp, nz_dp, 0.58f, 0.98f, 1.0f, true, true, 0.85f},
                {"factory_classic", {0.78f}, {0.76f}, 0.56f, 0.96f, 1.10f, true, false, 0.76f},
                {"factory_hendrix", {0.72f}, {0.88f}, 0.48f, 1.00f, 1.32f, true, false, 0.88f},
                {"factory_rotary", {4.60f}, {0.42f}, 0.60f, 0.88f, 0.55f, true, false, 0.42f},
                {"factory_gentle", {0.55f}, {0.40f}, 0.62f, 0.86f, 0.85f, true, false, 0.40f},
                {"full_span_14x10", ext_sp, nz_dp, 0.00f, 1.00f, 1.0f, true, false, 0.85f},
            };

            struct AblationRow {
                double rms_rel = 0.0, rms_log = 0.0, slow_exc = 0.0, fast_slow = 0.0;
                double lag_cyc = 0.0, asym = 0.0, r1_arith = 0.0, r1_geom = 0.0, notch_hz = 0.0;
            };
            std::vector<std::pair<std::string, AblationRow>> ext_rows;

            const auto& reg = pico2vibe_cal::calibration_registry();
            for (const auto& d : domains) {
                for (const auto& rec : reg) {
                    const OpticalCalibration eff_cal = d.nominal ? OpticalModel::make_nominal(rec.cal) : rec.cal;
                    const std::string fp = pico2vibe_cal::optical_calibration_fingerprint(eff_cal, rec.model_version);
                    const auto agg = eval_grid(eff_cal, d.speeds.begin(), d.speeds.end(),
                                               d.depths.begin(), d.depths.end(),
                                               d.smin, d.smax, cfg.sample_rate, d.nominal, cfg.seed,
                                               cfg.cds_power_law, d.time_weighted, nullptr, d.lag);
                    const float mid_sp = (d.speeds.size() == 1) ? d.speeds[0] : 1.0f;
                    const auto p_slow = run_trajectory(eff_cal, 0.2f, d.probe_depth, d.smin, d.smax, cfg.sample_rate, d.nominal, cfg.seed, cfg.cds_power_law, nullptr, "", d.lag);
                    const auto p_mid = run_trajectory(eff_cal, mid_sp, d.probe_depth, d.smin, d.smax, cfg.sample_rate, d.nominal, cfg.seed, cfg.cds_power_law, nullptr, "", d.lag);
                    const auto p_fast = run_trajectory(eff_cal, 7.0f, d.probe_depth, d.smin, d.smax, cfg.sample_rate, d.nominal, cfg.seed, cfg.cds_power_law, nullptr, "", d.lag);

                    double sq_rel = 0.0, sq_log = 0.0;
                    std::array<double, 4> rel_err{};
                    for (int c = 0; c < 4; ++c) {
                        const double pm = kDafxCells[c].measuredMeanResistance;
                        rel_err[c] = (agg.arith_mean[c] / pm - 1.0) * 100.0;
                        sq_rel += rel_err[c] * rel_err[c];
                        sq_log += agg.log_err[c] * agg.log_err[c];
                    }
                    const double rms_rel = std::sqrt(sq_rel / 4.0);
                    const double rms_log = std::sqrt(sq_log / 4.0);
                    const double b_exc_slow = p_slow.b_max - p_slow.b_min;
                    const double b_exc_mid = p_mid.b_max - p_mid.b_min;
                    const double b_exc_fast = p_fast.b_max - p_fast.b_min;
                    const double fast_slow_b = (b_exc_slow > 1e-9) ? (b_exc_fast / b_exc_slow) : 0.0;
                    const double r_span_slow = p_slow.r_max[0] / std::max(1.0, p_slow.r_min[0]);
                    const double r_span_fast = p_fast.r_max[0] / std::max(1.0, p_fast.r_min[0]);
                    const double fast_slow_r = (r_span_slow > 1.0 + 1e-9) ? ((r_span_fast - 1.0) / (r_span_slow - 1.0)) : 0.0;
                    const double mid_r1_ratio = p_mid.r_max[0] / std::max(1.0, p_mid.r_min[0]);
                    const double notch_est = 1.0 / (2.0 * kPiD * (4700.0 + agg.geom_mean[0]) * 15e-9);
                    const double cascade_notch = greybox_chorus_main_notch_hz(agg.geom_mean);

                    ab << "candidate," << d.id << ',' << rec.candidate_id << ',' << fp << ','
                       << (d.nominal ? 1 : 0) << ',' << d.smin << ',' << d.smax << ',' << d.lag;
                    for (int c = 0; c < 4; ++c) ab << ',' << agg.arith_mean[c];
                    for (int c = 0; c < 4; ++c) ab << ',' << rel_err[c];
                    ab << ',' << rms_log << ',' << rms_rel;
                    for (int c = 0; c < 4; ++c) ab << ',' << agg.geom_mean[c];
                    for (int c = 0; c < 4; ++c) ab << ',' << agg.g_mean[c];
                    for (int c = 0; c < 4; ++c) ab << ',' << agg.min[c];
                    for (int c = 0; c < 4; ++c) ab << ',' << agg.max[c];
                    ab << ',' << agg.p10[0] << ',' << agg.p25[0] << ',' << agg.p50[0] << ',' << agg.p75[0] << ',' << agg.p90[0]
                       << ',' << b_exc_slow << ',' << b_exc_mid << ',' << b_exc_fast << ',' << fast_slow_b
                       << ',' << (p_mid.t_max - p_mid.t_min) << ',' << p_mid.lamp_lag_cycles
                       << ',' << p_mid.r_lag_cycles[0] << ',' << p_mid.r_lag_cycles[1] << ',' << p_mid.r_lag_cycles[2] << ',' << p_mid.r_lag_cycles[3]
                       << ',' << p_mid.lamp_asym << ',' << fast_slow_r << ',' << mid_r1_ratio
                       << ',' << notch_est << ',' << cascade_notch
                       << ',' << p_mid.b_h1 << ',' << p_mid.b_h2 << ',' << p_mid.b_h3 << '\n';

                    if (d.id == "ext_14x10_equal") {
                        ext_rows.push_back({rec.candidate_id, {rms_rel, rms_log, b_exc_slow, fast_slow_b, p_mid.lamp_lag_cycles, p_mid.lamp_asym, agg.arith_mean[0], agg.geom_mean[0], cascade_notch}});
                    }
                }
            }

            // 2x2 factorial decomposition on ext_14x10_equal: (A, B_REGION, B_THERMAL, B_M5)
            auto find_ext = [&](const std::string& cid) -> AblationRow {
                for (const auto& kv : ext_rows) if (kv.first == cid) return kv.second;
                return {};
            };
            const auto rA = find_ext("cand_a_m41");
            const auto rR = find_ext("cand_b_region");
            const auto rT = find_ext("cand_b_thermal");
            const auto rB = find_ext("cand_b_m5");
            auto emit_fact = [&](const std::string& name, auto fn) {
                ab << "factorial_effect,ext_14x10_equal," << name << ",-,1,0.58,0.98,1,"
                   << fn(&AblationRow::r1_arith) << ",0,0,0,0,0,0,0,"
                   << fn(&AblationRow::rms_log) << ',' << fn(&AblationRow::rms_rel) << ','
                   << fn(&AblationRow::r1_geom) << ",0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,"
                   << fn(&AblationRow::slow_exc) << ",0,0," << fn(&AblationRow::fast_slow) << ",0,"
                   << fn(&AblationRow::lag_cyc) << ",0,0,0,0," << fn(&AblationRow::asym)
                   << ",0,0,0," << fn(&AblationRow::notch_hz) << ",0,0,0\n";
            };
            emit_fact("effect_region_main", [&](double AblationRow::* m) { return 0.5 * ((rR.*m - rA.*m) + (rB.*m - rT.*m)); });
            emit_fact("effect_thermal_main", [&](double AblationRow::* m) { return 0.5 * ((rT.*m - rA.*m) + (rB.*m - rR.*m)); });
            emit_fact("effect_interaction_2x2", [&](double AblationRow::* m) { return (rB.*m - rR.*m) - (rT.*m - rA.*m); });

            // Export full trajectory curves for all 6 candidates at 0.2, 1.0, 7.0 Hz (I=0.85)
            for (const auto& rec : reg) {
                const OpticalCalibration eff = OpticalModel::make_nominal(rec.cal);
                for (float sp : {0.2f, 1.0f, 7.0f}) {
                    run_trajectory(eff, sp, 0.85f, 0.58f, 0.98f, cfg.sample_rate, true, cfg.seed,
                                   cfg.cds_power_law, &tr_out, "studio_win", 1.0f, rec.candidate_id);
                }
            }

            ab.flush();
            tr_out.flush();
            if (!ab || !tr_out) throw std::runtime_error("Failed writing ablation CSV files");
            std::cout << "Completed ablation across " << domains.size() << " domains and " << reg.size() << " candidates\n";
            return 0;
        }

        if (cfg.mode == "m21-grid") {
            fs::create_directories(cfg.out_dir);
            std::vector<TrajectoryResult> rows;
            const auto agg = eval_grid(cfg.cal, std::begin(kM21Speeds), std::end(kM21Speeds),
                                       std::begin(kM21Depths), std::end(kM21Depths),
                                       cfg.sweep_min, cfg.sweep_max, cfg.sample_rate, false, cfg.seed,
                                       cfg.cds_power_law, false, &rows, cfg.lag);
            const auto out_path = cfg.out_dir / "m21_repro.csv";
            auto out = open_grid_csv(out_path);
            out << "cell,arith_mean,geom_mean,harm_mean,min,max,paper_mean,rel_err\n";
            for (int c = 0; c < 4; ++c) {
                const double pm = kDafxCells[c].measuredMeanResistance;
                out << (c + 1) << ',' << agg.arith_mean[c] << ',' << agg.geom_mean[c] << ','
                    << agg.harm_mean[c] << ',' << agg.min[c] << ',' << agg.max[c] << ','
                    << pm << ',' << (agg.arith_mean[c] / pm - 1.0) << '\n';
            }
            finish_grid_csv(out, out_path);
            return 0;
        }

        if (cfg.mode == "extended-grid") {
            fs::create_directories(cfg.out_dir);
            std::vector<float> all_depths(11);
            for (int i = 0; i <= 10; ++i) all_depths[i] = 0.1f * static_cast<float>(i);
            std::vector<TrajectoryResult> rows;
            const auto agg_all = eval_grid(cfg.cal, std::begin(kExtendedSpeeds), std::end(kExtendedSpeeds),
                                           all_depths.begin(), all_depths.end(),
                                           cfg.sweep_min, cfg.sweep_max, cfg.sample_rate, cfg.nominal, cfg.seed,
                                           cfg.cds_power_law, false, &rows, cfg.lag);
            auto aggregate_rows = [&](bool exclude_zero, bool time_weighted) -> AggregateStats {
                AggregateStats a{};
                std::array<double, 4> sum_arith{}, sum_log_arith{}, sum_g{}, wsum{};
                for (const auto& tr : rows) {
                    if (exclude_zero && tr.intensity <= 1e-6f) continue;
                    const double w = time_weighted ? tr.total_samples : 1.0;
                    for (int c = 0; c < 4; ++c) {
                        a.min[c] = std::min(a.min[c], tr.r_min[c]);
                        a.max[c] = std::max(a.max[c], tr.r_max[c]);
                        sum_arith[c] += w * tr.r_arith[c];
                        sum_log_arith[c] += w * std::log(tr.r_geom[c]);
                        sum_g[c] += w * tr.g_mean[c];
                        wsum[c] += w;
                    }
                }
                for (int c = 0; c < 4; ++c) {
                    a.arith_mean[c] = sum_arith[c] / wsum[c];
                    a.geom_mean[c] = std::exp(sum_log_arith[c] / wsum[c]);
                    a.harm_mean[c] = 1.0 / (sum_g[c] / wsum[c]);
                    const double pm = static_cast<double>(kDafxCells[c].measuredMeanResistance);
                    a.log_err[c] = std::log(a.arith_mean[c] / pm);
                    a.geom_log_err[c] = std::log(a.geom_mean[c] / pm);
                }
                return a;
            };
            const auto agg_nz = aggregate_rows(true, false);
            const auto agg_tw = aggregate_rows(true, true);

            const auto grid_csv_path = cfg.out_dir / "extended_grid.csv";
            auto grid_csv = open_grid_csv(grid_csv_path);
            grid_csv << std::setprecision(8);
            grid_csv << "speed_hz,intensity,cell,r_min,r_max,r_arith_mean,r_geom_mean,r_harm_mean,r_p10,r_p25,r_p50,r_p75,r_p90,excursion_ratio,r_lag_cycles,b_min,b_max,b_mean,b_mod_depth,t_min,t_max,t_mean,lamp_lag_cycles,lamp_rise_10_90_s,lamp_fall_90_10_s,lamp_rise_fall_asym\n";
            for (const auto& r : rows) {
                for (int c = 0; c < 4; ++c) {
                    grid_csv << r.speed_hz << ',' << r.intensity << ',' << (c + 1) << ','
                             << r.r_min[c] << ',' << r.r_max[c] << ',' << r.r_arith[c] << ','
                             << r.r_geom[c] << ',' << (1.0 / std::max(1e-12, r.g_mean[c])) << ','
                             << r.r_p10[c] << ',' << r.r_p25[c] << ',' << r.r_p50[c] << ','
                             << r.r_p75[c] << ',' << r.r_p90[c] << ','
                             << (r.r_max[c] / std::max(1.0, r.r_min[c])) << ','
                             << r.r_lag_cycles[c] << ',' << r.b_min << ',' << r.b_max << ','
                             << r.b_mean << ',' << (r.b_max - r.b_min) << ',' << r.t_min << ',' << r.t_max << ','
                             << r.t_mean << ',' << r.lamp_lag_cycles << ','
                             << r.lamp_rise_s << ',' << r.lamp_fall_s << ',' << r.lamp_asym << '\n';
                }
            }
            finish_grid_csv(grid_csv, grid_csv_path);

            const auto w_csv_path = cfg.out_dir / "weighting_summary.csv";
            auto w_csv = open_grid_csv(w_csv_path);
            w_csv << std::setprecision(8);
            w_csv << "weighting,cell,min_ohms,max_ohms,arith_mean_ohms,geom_mean_ohms,harm_mean_ohms,paper_mean_ohms,arith_rel_err,geom_rel_err\n";
            auto dump_w = [&](const char* name, const AggregateStats& a) {
                for (int c = 0; c < 4; ++c) {
                    const double pm = kDafxCells[c].measuredMeanResistance;
                    w_csv << name << ',' << (c + 1) << ',' << a.min[c] << ',' << a.max[c] << ','
                          << a.arith_mean[c] << ',' << a.geom_mean[c] << ',' << a.harm_mean[c] << ','
                          << pm << ',' << (a.arith_mean[c] / pm - 1.0) << ',' << (a.geom_mean[c] / pm - 1.0) << '\n';
                }
            };
            dump_w("equal_14x11_all", agg_all);
            dump_w("equal_14x10_nonzero_depth", agg_nz);
            dump_w("time_weighted_14x10", agg_tw);
            finish_grid_csv(w_csv, w_csv_path);

            if (cfg.export_trajectories) {
                const auto t_csv_path = cfg.out_dir / "selected_trajectories.csv";
                auto t_csv = open_grid_csv(t_csv_path);
                t_csv << std::setprecision(8);
                t_csv << "label,speed_hz,intensity,time_s,phase,drive,temp,brightness,r1,r2,r3,r4\n";
                for (float sp : {0.2f, 1.0f, 7.0f}) {
                    for (float dp : {0.15f, 0.50f, 0.85f, 1.0f}) {
                        run_trajectory(cfg.cal, sp, dp, cfg.sweep_min, cfg.sweep_max, cfg.sample_rate,
                                       cfg.nominal, cfg.seed, cfg.cds_power_law, &t_csv, "traj", cfg.lag);
                    }
                }
                finish_grid_csv(t_csv, t_csv_path);
            }
            return 0;
        }

        if (cfg.mode == "batch-eval") {
            // Read lines: lampAttack lampRelease lampGamma lampBias intensityBias lampDrive ldrAttack ldrRelease ldrCurve regionPower sweepMin sweepMax cdsFlag cell0Sens cell0Resp tol
            std::vector<float> nz_depths(10);
            for (int i = 1; i <= 10; ++i) nz_depths[i - 1] = 0.1f * static_cast<float>(i);
            std::string line;
            while (std::getline(std::cin, line)) {
                if (line.empty()) continue;
                std::istringstream iss(line);
                OpticalCalibration c = cfg.cal;
                float smin = 0.0f, smax = 1.0f;
                int cds = 0;
                if (!(iss >> c.lampAttack >> c.lampRelease >> c.lampGamma >> c.lampBias >> c.intensityBias
                          >> c.lampDrive >> c.ldrAttack >> c.ldrRelease >> c.ldrCurve >> c.regionPower
                          >> smin >> smax >> cds)) {
                    continue;
                }
                float csens = 1.0f, cresp = 1.0f, tol = 0.0f;
                if (iss >> csens >> cresp >> tol) {
                    c.cells[0].sensitivity = csens;
                    c.cells[0].responseScale = cresp;
                    c.tolerance = tol;
                }
                const bool use_nom = (c.tolerance <= 0.0f);
                const auto agg = eval_grid(c, std::begin(kExtendedSpeeds), std::end(kExtendedSpeeds),
                                           nz_depths.begin(), nz_depths.end(),
                                           smin, smax, cfg.sample_rate, use_nom, 1u, cds != 0, false, nullptr, cfg.lag);
                // Probe dynamical diagnostics: 0.2 Hz @ 0.85, 1.0 Hz @ 0.85, 7.0 Hz @ 0.85
                const auto t_slow = run_trajectory(c, 0.2f, 0.85f, smin, smax, cfg.sample_rate, use_nom, 1u, cds != 0, nullptr, "", cfg.lag);
                const auto t_mid = run_trajectory(c, 1.0f, 0.85f, smin, smax, cfg.sample_rate, use_nom, 1u, cds != 0, nullptr, "", cfg.lag);
                const auto t_fast = run_trajectory(c, 7.0f, 0.85f, smin, smax, cfg.sample_rate, use_nom, 1u, cds != 0, nullptr, "", cfg.lag);
                std::cout << std::setprecision(8);
                for (int j = 0; j < 4; ++j) {
                    if (j) std::cout << ',';
                    std::cout << agg.arith_mean[j] << ',' << agg.geom_mean[j] << ',' << agg.min[j] << ',' << agg.max[j];
                }
                const double slow_exc = t_slow.b_max - t_slow.b_min;
                const double fast_exc = t_fast.b_max - t_fast.b_min;
                const double ratio_fast_slow = (slow_exc > 1e-9) ? (fast_exc / slow_exc) : 0.0;
                const double mid_r_ratio = t_mid.r_max[0] / std::max(1.0, t_mid.r_min[0]);
                const double notch_hz_est = 1.0 / (2.0 * kPiD * (4700.0 + agg.geom_mean[0]) * 15e-9);
                std::cout << ',' << t_mid.b_mean << ',' << slow_exc << ',' << ratio_fast_slow
                          << ',' << t_mid.lamp_lag_cycles << ',' << t_mid.lamp_asym << ',' << mid_r_ratio
                          << ',' << notch_hz_est << '\n' << std::flush;
            }
            return 0;
        }

        throw std::runtime_error("Unsupported mode: " + cfg.mode);
    } catch (const std::exception& e) {
        std::cerr << "optical_id_tool error: " << e.what() << '\n';
        return 1;
    }
}
