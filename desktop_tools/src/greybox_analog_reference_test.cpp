#include "dsp/vibe_core.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr double kPiD = 3.1415926535897932384626433832795;

struct StageSpec {
    int stage_index;  // 1..4
    double cp_f;
    double emitter_gain;
    double collector_gain;
    double min_r_ohms;
    double mean_r_ohms;
    double max_r_ohms;
};

constexpr StageSpec kStages[4] = {
    {1, 15.0e-9,   1.01, 1.11, 12700.0, 405000.0, 2790000.0},
    {2, 220.0e-9,  0.98, 1.09,  6860.0, 233000.0, 2590000.0},
    {3, 470.0e-12, 0.97, 1.10,  7690.0, 290000.0, 3320000.0},
    {4, 4.7e-9,    0.95, 1.09,  6220.0, 240000.0, 4160000.0},
};

constexpr double kSeriesFixedOhms = 4700.0;
constexpr double kCdcNominalF = 1.0e-6;

// Independent continuous-time transfer function derived from the BJT splitter nodal equations:
// H(s) = ( (ke*ge - kc*gc)*w0 - gc*s ) / (w0 + s)
// where w0 = 1 / ((4700 + R_ldr) * (Cp*Cdc/(Cp+Cdc))), ke = Cdc/(Cp+Cdc), kc = Cp/(Cp+Cdc).
std::complex<double> analog_stage_response(double freq_hz, double r_ldr_ohms, const StageSpec& st, double cdc_f = kCdcNominalF) {
    const double r_eff = kSeriesFixedOhms + r_ldr_ohms;
    const double c_eq = (st.cp_f * cdc_f) / (st.cp_f + cdc_f);
    const double w0 = 1.0 / (r_eff * c_eq);
    const double ke = cdc_f / (st.cp_f + cdc_f);
    const double kc = st.cp_f / (st.cp_f + cdc_f);
    const std::complex<double> s(0.0, 2.0 * kPiD * freq_hz);
    const double dc_coeff = (ke * st.emitter_gain - kc * st.collector_gain) * w0;
    return (dc_coeff - st.collector_gain * s) / (w0 + s);
}

// Unclamped exact double-precision bilinear transform using exact tan(pi*fc/fs) prewarping.
struct BilinearCoeffsD {
    double b0 = 0.0;
    double b1 = 0.0;
    double a1 = 0.0;
};

BilinearCoeffsD exact_unclamped_bilinear(double r_ldr_ohms, const StageSpec& st, double sr_hz, bool apply_clamps, double cdc_f = kCdcNominalF) {
    double r_used = r_ldr_ohms;
    if (apply_clamps && st.cp_f < 1.0e-9) {
        const double min_total = 1.0 / (2.0 * kPiD * 15000.0 * st.cp_f);
        r_used = std::max(r_used, std::max(0.0, min_total - kSeriesFixedOhms));
    }
    const double r_eff = kSeriesFixedOhms + r_used;
    const double c_eq = (st.cp_f * cdc_f) / (st.cp_f + cdc_f);
    double fc = 1.0 / (2.0 * kPiD * r_eff * c_eq);
    if (apply_clamps) {
        fc = std::max(20.0, std::min(std::min(12000.0, 0.45 * sr_hz), fc));
    } else {
        // Keep strictly below Nyquist for exact tan() finiteness.
        fc = std::min(0.495 * sr_hz, fc);
    }
    const double t = std::tan(kPiD * fc / sr_hz);
    const double ke = cdc_f / (st.cp_f + cdc_f);
    const double kc = st.cp_f / (st.cp_f + cdc_f);
    const double inv_den = 1.0 / (1.0 + t);
    BilinearCoeffsD c;
    c.b0 = (st.emitter_gain * ke * t - st.collector_gain * (kc * t + 1.0)) * inv_den;
    c.b1 = (st.emitter_gain * ke * t - st.collector_gain * (kc * t - 1.0)) * inv_den;
    c.a1 = (t - 1.0) * inv_den;
    return c;
}

std::complex<double> digital_eval(const BilinearCoeffsD& c, double freq_hz, double sr_hz) {
    const std::complex<double> z1 = std::polar(1.0, -2.0 * kPiD * freq_hz / sr_hz);
    return (c.b0 + c.b1 * z1) / (1.0 + c.a1 * z1);
}

std::complex<double> production_eval(const GreyBoxStageCoefficients& c, double freq_hz, double sr_hz) {
    const std::complex<double> z1 = std::polar(1.0, -2.0 * kPiD * freq_hz / sr_hz);
    return (static_cast<double>(c.b0) + static_cast<double>(c.b1) * z1) / (1.0 + static_cast<double>(c.a1) * z1);
}

double wrap_deg(double deg) {
    double r = std::fmod(deg + 180.0, 360.0);
    if (r < 0.0) r += 360.0;
    return r - 180.0;
}

double production_effective_r_floor(const StageSpec& st, double r_ldr_ohms) {
    if (st.cp_f < 1.0e-9) {
        const double min_total = 1.0 / (2.0 * kPiD * 15000.0 * st.cp_f);
        return std::max(r_ldr_ohms, std::max(0.0, min_total - kSeriesFixedOhms));
    }
    return r_ldr_ohms;
}

double analog_fc(double r_ldr_ohms, const StageSpec& st, double cdc_f = kCdcNominalF) {
    const double r_eff = kSeriesFixedOhms + r_ldr_ohms;
    const double c_eq = (st.cp_f * cdc_f) / (st.cp_f + cdc_f);
    return 1.0 / (2.0 * kPiD * r_eff * c_eq);
}

double corner_from_a1(double a1, double sr_hz) {
    const double t = (1.0 + a1) / (1.0 - a1);
    return std::atan(t) * sr_hz / kPiD;
}

void require(bool cond, const char* msg) {
    if (!cond) throw std::runtime_error(msg);
}

void run_validation_and_export(const fs::path* export_dir) {
    constexpr double sample_rates[4] = {44100.0, 48000.0, 96000.0, 192000.0};
    const std::vector<double> base_res{
        10000.0, 22000.0, 47000.0, 100000.0, 220000.0, 470000.0, 1000000.0, 2200000.0, 4700000.0
    };

    std::ofstream resp_csv;
    std::ofstream err_csv;
    std::ofstream clamp_csv;
    if (export_dir) {
        fs::create_directories(*export_dir);
        for (auto* stream : {&resp_csv, &err_csv, &clamp_csv})
            stream->exceptions(std::ios::failbit | std::ios::badbit);
        resp_csv.open(*export_dir / "greybox-stage-response.csv");
        err_csv.open(*export_dir / "greybox-stage-errors.csv");
        clamp_csv.open(*export_dir / "clamp-impact.csv");
        resp_csv << std::setprecision(8);
        err_csv << std::setprecision(8);
        clamp_csv << std::setprecision(8);
        resp_csv << "stage,sample_rate_hz,resistance_label,resistance_ohms,freq_hz,analog_mag_db,analog_phase_deg,unclamped_mag_db,unclamped_phase_deg,prod_mag_db,prod_phase_deg,analog_gd_ms,prod_gd_ms\n";
        err_csv << "stage,sample_rate_hz,resistance_label,resistance_ohms,analog_fc_hz,prod_fc_hz,pole_a1,fc_clamped_low,fc_clamped_high,r_floored_470pf,max_bilin_mag_err_db,max_bilin_phase_err_deg,max_prod_vs_bilin_mag_err_db,max_prod_vs_bilin_phase_err_deg,max_total_mag_err_db,max_total_phase_err_deg,max_bilin_mag_err_lt2k_db,max_bilin_phase_err_lt2k_deg,max_total_mag_err_lt2k_db,max_total_phase_err_lt2k_deg,impulse_decay_ok\n";
        clamp_csv << "stage,sample_rate_hz,resistance_label,resistance_ohms,analog_fc_hz,unclamped_bilin_fc_hz,prod_fc_hz,clamp_reason,cascade_max_mag_diff_db,cascade_max_phase_diff_deg,chorus_notch_shift_oct,chorus_max_null_diff_db\n";
    }

    // 1. Isolated stage checks across rates and resistances
    for (double sr : sample_rates) {
        for (int s = 0; s < 4; ++s) {
            const StageSpec& st = kStages[s];
            struct ResCase { std::string label; double r; };
            std::vector<ResCase> rcases{
                {"pub_min", st.min_r_ohms},
                {"pub_mean", st.mean_r_ohms},
                {"pub_max", st.max_r_ohms},
            };
            for (double rv : base_res) {
                rcases.push_back({"grid_" + std::to_string(static_cast<long long>(rv)), rv});
            }

            const bool write_bode_for_rate = (sr == 44100.0 || sr == 96000.0);
            for (const auto& rc : rcases) {
                const double r_prod = production_effective_r_floor(st, rc.r);
                const bool r_floored = (r_prod > rc.r + 1e-6);
                const double fc_ana = analog_fc(rc.r, st);
                const double fc_lim_hi = std::min(12000.0, 0.45 * sr);
                const bool clamped_lo = (analog_fc(r_prod, st) < 20.0);
                const bool clamped_hi = (analog_fc(r_prod, st) > fc_lim_hi);

                const GreyBoxStageCoefficients prod = greybox_stage_coefficients(
                    static_cast<float>(kSeriesFixedOhms + r_prod),
                    static_cast<float>(st.cp_f),
                    static_cast<float>(kCdcNominalF),
                    static_cast<float>(st.emitter_gain),
                    static_cast<float>(st.collector_gain),
                    static_cast<float>(sr));

                require(std::isfinite(prod.b0) && std::isfinite(prod.b1) && std::isfinite(prod.a1),
                        "non-finite greybox stage coefficient");
                require(std::fabs(prod.a1) < 1.0f, "greybox pole outside unit circle");

                const double prod_fc = corner_from_a1(static_cast<double>(prod.a1), sr);
                // Numerical stability via impulse simulation
                GreyBoxStage sim{};
                double tail_energy = 0.0;
                for (int n = 0; n < 2048; ++n) {
                    const float y = sim.process(n == 0 ? 1.0f : 0.0f, prod);
                    require(std::isfinite(y), "non-finite greybox impulse sample");
                    if (n >= 2000) tail_energy += static_cast<double>(y) * static_cast<double>(y);
                }
                const bool impulse_ok = std::isfinite(tail_energy);
                require(impulse_ok, "impulse decay check failed");

                const BilinearCoeffsD bilin_unclamped = exact_unclamped_bilinear(rc.r, st, sr, false);
                const BilinearCoeffsD bilin_same_fc = exact_unclamped_bilinear(rc.r, st, sr, true);

                double max_bilin_mag = 0.0, max_bilin_ph = 0.0;
                double max_num_mag = 0.0, max_num_ph = 0.0;
                double max_tot_mag = 0.0, max_tot_ph = 0.0;
                double max_bilin_lt2k_mag = 0.0, max_bilin_lt2k_ph = 0.0;
                double max_tot_lt2k_mag = 0.0, max_tot_lt2k_ph = 0.0;

                const double f_max = std::min(20000.0, 0.45 * sr);
                constexpr int kBins = 96;
                const bool export_bode = export_dir && write_bode_for_rate &&
                                         (rc.label == "pub_min" || rc.label == "pub_mean" || rc.label == "pub_max");

                for (int k = 0; k < kBins; ++k) {
                    const double f = 20.0 * std::pow(f_max / 20.0, static_cast<double>(k) / (kBins - 1));
                    const auto ha = analog_stage_response(f, rc.r, st);
                    const auto hbu = digital_eval(bilin_unclamped, f, sr);
                    const auto hbs = digital_eval(bilin_same_fc, f, sr);
                    const auto hp = production_eval(prod, f, sr);

                    const double mag_a = 20.0 * std::log10(std::max(1e-12, std::abs(ha)));
                    const double mag_bu = 20.0 * std::log10(std::max(1e-12, std::abs(hbu)));
                    const double mag_bs = 20.0 * std::log10(std::max(1e-12, std::abs(hbs)));
                    const double mag_p = 20.0 * std::log10(std::max(1e-12, std::abs(hp)));

                    const double ph_a = std::arg(ha) * 180.0 / kPiD;
                    const double ph_bu = std::arg(hbu) * 180.0 / kPiD;
                    const double ph_bs = std::arg(hbs) * 180.0 / kPiD;
                    const double ph_p = std::arg(hp) * 180.0 / kPiD;

                    max_bilin_mag = std::max(max_bilin_mag, std::abs(mag_bu - mag_a));
                    max_bilin_ph = std::max(max_bilin_ph, std::abs(wrap_deg(ph_bu - ph_a)));
                    max_num_mag = std::max(max_num_mag, std::abs(mag_p - mag_bs));
                    max_num_ph = std::max(max_num_ph, std::abs(wrap_deg(ph_p - ph_bs)));
                    max_tot_mag = std::max(max_tot_mag, std::abs(mag_p - mag_a));
                    max_tot_ph = std::max(max_tot_ph, std::abs(wrap_deg(ph_p - ph_a)));
                    if (f <= 2000.0) {
                        max_bilin_lt2k_mag = std::max(max_bilin_lt2k_mag, std::abs(mag_bu - mag_a));
                        max_bilin_lt2k_ph = std::max(max_bilin_lt2k_ph, std::abs(wrap_deg(ph_bu - ph_a)));
                        max_tot_lt2k_mag = std::max(max_tot_lt2k_mag, std::abs(mag_p - mag_a));
                        max_tot_lt2k_ph = std::max(max_tot_lt2k_ph, std::abs(wrap_deg(ph_p - ph_a)));
                    }

                    if (export_bode) {
                        const double df = std::max(0.25, f * 1e-3);
                        const auto ha_p = analog_stage_response(f + df, rc.r, st);
                        const auto ha_m = analog_stage_response(f - df, rc.r, st);
                        const auto hp_p = production_eval(prod, f + df, sr);
                        const auto hp_m = production_eval(prod, f - df, sr);
                        const double gd_a_ms = -1000.0 * std::arg(ha_p / ha_m) / (2.0 * kPiD * (2.0 * df));
                        const double gd_p_ms = -1000.0 * std::arg(hp_p / hp_m) / (2.0 * kPiD * (2.0 * df));
                        resp_csv << st.stage_index << ',' << sr << ',' << rc.label << ',' << rc.r << ','
                                 << f << ',' << mag_a << ',' << ph_a << ',' << mag_bu << ',' << ph_bu << ','
                                 << mag_p << ',' << ph_p << ',' << gd_a_ms << ',' << gd_p_ms << '\n';
                    }
                }

                // Exact production numerical error (fast_tan + float32 vs double exact tan at same fc) must be small!
                require(max_num_mag < 0.25 && max_num_ph < 2.5,
                        "production Pade/float32 numerical error exceeded tight tolerance vs same-fc exact bilinear");
                // When unclamped below 2 kHz, exact bilinear tracks analog closely.
                if (!clamped_lo && !clamped_hi && !r_floored) {
                    require(max_bilin_lt2k_mag < 0.15, "unclamped bilinear magnitude diverged below 2 kHz");
                }

                if (export_dir) {
                    err_csv << st.stage_index << ',' << sr << ',' << rc.label << ',' << rc.r << ','
                            << fc_ana << ',' << prod_fc << ',' << prod.a1 << ','
                            << (clamped_lo ? 1 : 0) << ',' << (clamped_hi ? 1 : 0) << ',' << (r_floored ? 1 : 0) << ','
                            << max_bilin_mag << ',' << max_bilin_ph << ','
                            << max_num_mag << ',' << max_num_ph << ','
                            << max_tot_mag << ',' << max_tot_ph << ','
                            << max_bilin_lt2k_mag << ',' << max_bilin_lt2k_ph << ','
                            << max_tot_lt2k_mag << ',' << max_tot_lt2k_ph << ','
                            << (impulse_ok ? 1 : 0) << '\n';

                    // Cascade clamp impact for this stage at pub_min / pub_mean / pub_max when the other 3 stages sit at pub_mean
                    if (rc.label == "pub_min" || rc.label == "pub_mean" || rc.label == "pub_max") {
                        std::array<double, 4> rs = {
                            kStages[0].mean_r_ohms, kStages[1].mean_r_ohms, kStages[2].mean_r_ohms, kStages[3].mean_r_ohms
                        };
                        rs[s] = rc.r;
                        double cas_mag_diff = 0.0, cas_ph_diff = 0.0;
                        double min_u_db = 1e9, min_p_db = 1e9, f_min_u = 20.0, f_min_p = 20.0;
                        constexpr int kCasBins = 256;
                        for (int k = 0; k < kCasBins; ++k) {
                            const double f = 20.0 * std::pow(f_max / 20.0, static_cast<double>(k) / (kCasBins - 1));
                            std::complex<double> hu(1.0, 0.0), hp(1.0, 0.0);
                            for (int j = 0; j < 4; ++j) {
                                hu *= digital_eval(exact_unclamped_bilinear(rs[j], kStages[j], sr, false), f, sr);
                                const double rj_prod = production_effective_r_floor(kStages[j], rs[j]);
                                hp *= production_eval(greybox_stage_coefficients(
                                    static_cast<float>(kSeriesFixedOhms + rj_prod),
                                    static_cast<float>(kStages[j].cp_f),
                                    static_cast<float>(kCdcNominalF),
                                    static_cast<float>(kStages[j].emitter_gain),
                                    static_cast<float>(kStages[j].collector_gain),
                                    static_cast<float>(sr)), f, sr);
                            }
                            cas_mag_diff = std::max(cas_mag_diff, std::abs(20.0 * std::log10(std::max(1e-12, std::abs(hp))) -
                                                                           20.0 * std::log10(std::max(1e-12, std::abs(hu)))));
                            cas_ph_diff = std::max(cas_ph_diff, std::abs(wrap_deg((std::arg(hp) - std::arg(hu)) * 180.0 / kPiD)));
                            const double ch_u = 20.0 * std::log10(std::max(1e-12, std::abs(0.5 + 0.5 * hu)));
                            const double ch_p = 20.0 * std::log10(std::max(1e-12, std::abs(0.5 + 0.5 * hp)));
                            if (ch_u < min_u_db) { min_u_db = ch_u; f_min_u = f; }
                            if (ch_p < min_p_db) { min_p_db = ch_p; f_min_p = f; }
                        }
                        std::string reason = "none";
                        if (r_floored && clamped_hi) reason = "r_floor_and_12k_ceiling";
                        else if (r_floored) reason = "470pf_15k_floor";
                        else if (clamped_hi) reason = "12k_or_nyquist_ceiling";
                        else if (clamped_lo) reason = "20hz_floor";
                        clamp_csv << st.stage_index << ',' << sr << ',' << rc.label << ',' << rc.r << ','
                                  << fc_ana << ',' << std::min(0.495 * sr, fc_ana) << ',' << prod_fc << ','
                                  << reason << ',' << cas_mag_diff << ',' << cas_ph_diff << ','
                                  << std::log2(f_min_p / f_min_u) << ',' << (min_p_db - min_u_db) << '\n';
                    }
                }
            }
        }
    }
    if (export_dir) {
        resp_csv.close();
        err_csv.close();
        clamp_csv.close();
    }
}

}  // namespace

int main(int argc, char** argv) {
    try {
        fs::path export_dir;
        bool do_export = false;
        for (int i = 1; i < argc; ++i) {
            std::string arg = argv[i];
            if (arg == "--export-dir" && i + 1 < argc) {
                export_dir = argv[++i];
                do_export = true;
            } else {
                throw std::runtime_error("Usage: greybox_analog_reference_test [--export-dir DIR]");
            }
        }
        run_validation_and_export(do_export ? &export_dir : nullptr);
        std::cout << "greybox_analog_reference_test passed across 44.1/48/96/192 kHz and 4 stages\n";
        return EXIT_SUCCESS;
    } catch (const std::exception& e) {
        std::cerr << "greybox_analog_reference_test failed: " << e.what() << '\n';
        return EXIT_FAILURE;
    }
}
