#include "dsp/vibe_core.hpp"

#include <algorithm>
#include <array>
#include <cmath>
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

constexpr double kPiD = 3.14159265358979323846;

constexpr float kExtendedSpeeds[14] = {
    0.1f, 0.2f, 0.3f, 0.5f, 0.75f, 1.0f, 1.5f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f
};

constexpr float kM21Speeds[6] = {0.2f, 0.5f, 1.0f, 2.0f, 4.0f, 7.0f};
constexpr float kM21Depths[5] = {0.15f, 0.35f, 0.60f, 0.85f, 1.0f};

struct OptConfig {
    std::string mode = "extended-grid";
    fs::path out_dir = "build/m5/optics";
    float sample_rate = 44100.0f;
    float sweep_min = 0.58f;
    float sweep_max = 0.98f;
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
                                std::ofstream* traj_csv = nullptr, const std::string& label = "") {
    OpticalCalibration eff = cal;
    if (nominal) eff.tolerance = 0.0f;

    OpticalModel model;
    model.prepare(fs_hz);
    model.configure(eff, seed);
    model.set_lag(1.0f);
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
    const int obs_stride = std::max(1, std::min(32, capture_samples / 256));
    const int store_stride = std::max(obs_stride, capture_samples / 512);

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
    b_cycle.reserve(4096);
    const int one_cycle_samples = static_cast<int>(std::ceil((1.0f / std::max(0.05f, rate_hz)) * fs_hz));
    const int total = settle_samples + capture_samples;
    for (int i = 0; i < total; ++i) {
        float excitation = 0.0f, unused = 0.0f;
        osc.processSample(&excitation, &unused, user, tuning, LfoShape::Sine,
                          VibeProfile::Classic, 0.0f, 0.0f, inv_fs, true);
        const OpticalFrame& f = model.process_sample(osc.phase_left(), excitation, intensity, sweep_min, sweep_max);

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
            if (local >= capture_samples - one_cycle_samples && store) {
                b_cycle.push_back(b);
            }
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
        const double dt = static_cast<double>(store_stride) / fs_hz;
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
    std::array<double, 4> log_err{};    // log(arith_mean / paper_mean)
    std::array<double, 4> geom_log_err{};
};

template <typename SpeedIt, typename DepthIt>
AggregateStats eval_grid(const OpticalCalibration& cal, SpeedIt sp_begin, SpeedIt sp_end,
                         DepthIt dp_begin, DepthIt dp_end, float sweep_min, float sweep_max,
                         float fs_hz, bool nominal, uint32_t seed, bool cds_power_law,
                         bool time_weighted, std::vector<TrajectoryResult>* out_rows = nullptr) {
    AggregateStats agg{};
    std::array<double, 4> sum_arith{}, sum_log_arith{}, sum_g{}, weight_sum{};

    for (auto sit = sp_begin; sit != sp_end; ++sit) {
        for (auto dit = dp_begin; dit != dp_end; ++dit) {
            TrajectoryResult tr = run_trajectory(cal, *sit, *dit, sweep_min, sweep_max, fs_hz, nominal, seed, cds_power_law);
            if (out_rows) out_rows->push_back(tr);
            const double w = time_weighted ? tr.total_samples : 1.0;
            for (int c = 0; c < 4; ++c) {
                agg.min[c] = std::min(agg.min[c], tr.r_min[c]);
                agg.max[c] = std::max(agg.max[c], tr.r_max[c]);
                sum_arith[c] += w * tr.r_arith[c];
                sum_log_arith[c] += w * std::log(tr.r_geom[c]);
                sum_g[c] += w * tr.g_mean[c];
                weight_sum[c] += w;
            }
        }
    }
    for (int c = 0; c < 4; ++c) {
        agg.arith_mean[c] = sum_arith[c] / weight_sum[c];
        agg.geom_mean[c] = std::exp(sum_log_arith[c] / weight_sum[c]);
        agg.harm_mean[c] = 1.0 / (sum_g[c] / weight_sum[c]);
        const double pmean = static_cast<double>(kDafxCells[c].measuredMeanResistance);
        agg.log_err[c] = std::log(agg.arith_mean[c] / pmean);
        agg.geom_log_err[c] = std::log(agg.geom_mean[c] / pmean);
    }
    return agg;
}

OpticalCalibration classic_chorus_calibration() {
    const auto base = make_vibe_preset(VibeVoicing::ClassicChorus);
    OpticalCalibration c;
    c.lampAttack = base.tuning.lamp_attack_sec * 2.4f;
    c.lampRelease = base.tuning.lamp_release_sec * 1.75f;
    c.ldrCurve = 1.2f * std::max(0.5f, std::min(2.0f, base.tuning.ldr_curve / 7.6009f));
    c.tolerance = 0.012f;
    return c;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        OptConfig cfg;
        cfg.cal = classic_chorus_calibration();
        for (int i = 1; i < argc; ++i) {
            std::string arg = argv[i];
            auto next = [&]() -> std::string {
                if (i + 1 >= argc) throw std::runtime_error("Missing value for " + arg);
                return argv[++i];
            };
            if (arg == "--mode") cfg.mode = next();
            else if (arg == "--out-dir") cfg.out_dir = next();
            else if (arg == "--sample-rate") cfg.sample_rate = std::stof(next());
            else if (arg == "--sweep-min") cfg.sweep_min = std::stof(next());
            else if (arg == "--sweep-max") cfg.sweep_max = std::stof(next());
            else if (arg == "--nominal") cfg.nominal = true;
            else if (arg == "--varied") cfg.nominal = false;
            else if (arg == "--cds-power-law") cfg.cds_power_law = true;
            else if (arg == "--lamp-attack") cfg.cal.lampAttack = std::stof(next());
            else if (arg == "--lamp-release") cfg.cal.lampRelease = std::stof(next());
            else if (arg == "--lamp-gamma") cfg.cal.lampGamma = std::stof(next());
            else if (arg == "--lamp-bias") cfg.cal.lampBias = std::stof(next());
            else if (arg == "--intensity-bias") cfg.cal.intensityBias = std::stof(next());
            else if (arg == "--lamp-drive") cfg.cal.lampDrive = std::stof(next());
            else if (arg == "--ldr-attack") cfg.cal.ldrAttack = std::stof(next());
            else if (arg == "--ldr-release") cfg.cal.ldrRelease = std::stof(next());
            else if (arg == "--ldr-curve") cfg.cal.ldrCurve = std::stof(next());
            else if (arg == "--region-power") cfg.cal.regionPower = std::stof(next());
            else if (arg == "--tolerance") cfg.cal.tolerance = std::stof(next());
            else if (arg == "--export-trajectories") cfg.export_trajectories = true;
            else throw std::runtime_error("Unknown arg: " + arg);
        }

        if (cfg.mode == "m21-grid") {
            fs::create_directories(cfg.out_dir);
            std::vector<TrajectoryResult> rows;
            const auto agg = eval_grid(cfg.cal, std::begin(kM21Speeds), std::end(kM21Speeds),
                                       std::begin(kM21Depths), std::end(kM21Depths),
                                       cfg.sweep_min, cfg.sweep_max, cfg.sample_rate, false, cfg.seed,
                                       cfg.cds_power_law, false, &rows);
            std::ofstream out(cfg.out_dir / "m21_repro.csv");
            out << "cell,arith_mean,geom_mean,harm_mean,min,max,paper_mean,rel_err\n";
            for (int c = 0; c < 4; ++c) {
                const double pm = kDafxCells[c].measuredMeanResistance;
                out << (c + 1) << ',' << agg.arith_mean[c] << ',' << agg.geom_mean[c] << ','
                    << agg.harm_mean[c] << ',' << agg.min[c] << ',' << agg.max[c] << ','
                    << pm << ',' << (agg.arith_mean[c] / pm - 1.0) << '\n';
            }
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
                                           cfg.cds_power_law, false, &rows);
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

            std::ofstream grid_csv(cfg.out_dir / "extended_grid.csv");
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

            std::ofstream w_csv(cfg.out_dir / "weighting_summary.csv");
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

            if (cfg.export_trajectories) {
                std::ofstream t_csv(cfg.out_dir / "selected_trajectories.csv");
                t_csv << std::setprecision(8);
                t_csv << "label,speed_hz,intensity,time_s,phase,drive,temp,brightness,r1,r2,r3,r4\n";
                for (float sp : {0.2f, 1.0f, 7.0f}) {
                    for (float dp : {0.15f, 0.50f, 0.85f, 1.0f}) {
                        run_trajectory(cfg.cal, sp, dp, cfg.sweep_min, cfg.sweep_max, cfg.sample_rate,
                                       cfg.nominal, cfg.seed, cfg.cds_power_law, &t_csv, "traj");
                    }
                }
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
                                           smin, smax, cfg.sample_rate, use_nom, 1u, cds != 0, false, nullptr);
                // Probe dynamical diagnostics: 0.2 Hz @ 0.85, 1.0 Hz @ 0.85, 7.0 Hz @ 0.85
                const auto t_slow = run_trajectory(c, 0.2f, 0.85f, smin, smax, cfg.sample_rate, use_nom, 1u, cds != 0);
                const auto t_mid = run_trajectory(c, 1.0f, 0.85f, smin, smax, cfg.sample_rate, use_nom, 1u, cds != 0);
                const auto t_fast = run_trajectory(c, 7.0f, 0.85f, smin, smax, cfg.sample_rate, use_nom, 1u, cds != 0);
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
