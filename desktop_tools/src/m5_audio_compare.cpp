#include "dsp/vibe_core.hpp"
#include "processor.hpp"
#include "wav_io.hpp"
#include "reference_configs.hpp"
#include "optical_calibrations.hpp"
#include "audio_analysis.hpp"
#include "spectral_metrics.hpp"
#include "loudness.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <filesystem>
#include <set>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

using pico2vibe_audio::kPi;

StereoBuffer make_buf(double sec, uint32_t sr) {
    if (!pico2vibe_audio::is_supported_sample_rate(sr)) {
        throw std::runtime_error("Unsupported synthetic sample rate");
    }
    StereoBuffer b;
    b.sample_rate = sr;
    b.source_channels = 2;
    const size_t n = std::max<size_t>(1, static_cast<size_t>(std::llround(std::max(0.05, sec) * sr)));
    b.left.assign(n, 0.0f);
    b.right.assign(n, 0.0f);
    return b;
}

StereoBuffer gen_sine(double f_hz, double amp, double sec, uint32_t sr) {
    StereoBuffer b = make_buf(sec, sr);
    for (size_t i = 0; i < b.left.size(); ++i) {
        const float s = static_cast<float>(amp * std::sin(2.0 * kPi * f_hz * static_cast<double>(i) / sr));
        b.left[i] = b.right[i] = s;
    }
    return b;
}

StereoBuffer gen_multitone(double sec, uint32_t sr) {
    StereoBuffer b = make_buf(sec, sr);
    const double freqs[4] = {110.0, 330.0, 1320.0, 4180.0};
    for (size_t i = 0; i < b.left.size(); ++i) {
        const double t = static_cast<double>(i) / sr;
        double s = 0.0;
        for (int k = 0; k < 4; ++k) s += 0.16 * std::sin(2.0 * kPi * freqs[k] * t + 0.37 * k);
        b.left[i] = b.right[i] = static_cast<float>(s);
    }
    return b;
}

StereoBuffer gen_imd_twotone(double sec, uint32_t sr) {
    StereoBuffer b = make_buf(sec, sr);
    for (size_t i = 0; i < b.left.size(); ++i) {
        const double t = static_cast<double>(i) / sr;
        const float s = static_cast<float>(0.32 * (std::sin(2.0 * kPi * 600.0 * t) + std::sin(2.0 * kPi * 700.0 * t)));
        b.left[i] = b.right[i] = s;
    }
    return b;
}

StereoBuffer gen_log_sweep(double sec, uint32_t sr) {
    StereoBuffer b = make_buf(sec, sr);
    const double f0 = 20.0;
    const double f1 = std::min(12000.0, 0.45 * static_cast<double>(sr));
    const double ratio = std::log(f1 / f0);
    const double K = 2.0 * kPi * f0 * sec / ratio;
    for (size_t i = 0; i < b.left.size(); ++i) {
        const double t = static_cast<double>(i) / sr;
        const float s = static_cast<float>(0.6 * std::sin(K * (std::exp((t / sec) * ratio) - 1.0)));
        b.left[i] = b.right[i] = s;
    }
    return b;
}

StereoBuffer gen_impulse(double sec, uint32_t sr) {
    StereoBuffer b = make_buf(sec, sr);
    b.left[0] = b.right[0] = 0.8f;
    return b;
}

StereoBuffer gen_pink_noise(double sec, uint32_t sr) {
    StereoBuffer b = make_buf(sec, sr);
    uint32_t rng = 0x87654321u;
    double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
    for (size_t i = 0; i < b.left.size(); ++i) {
        rng = rng * 1664525u + 1013904223u;
        const double w = (static_cast<double>((rng >> 8) & 0x00FFFFFFu) / 16777215.0 * 2.0 - 1.0) * 0.14;
        b0 = 0.99886 * b0 + w * 0.0555179;
        b1 = 0.99332 * b1 + w * 0.0750759;
        b2 = 0.96900 * b2 + w * 0.1538520;
        b3 = 0.86650 * b3 + w * 0.3104856;
        b4 = 0.55000 * b4 + w * 0.5329522;
        b5 = -0.7616 * b5 - w * 0.0168980;
        const float pink = static_cast<float>(b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362);
        b6 = w * 0.115926;
        b.left[i] = b.right[i] = std::max(-0.95f, std::min(0.95f, pink * 0.35f));
    }
    return b;
}

// Synthetic plucked-string harmonic envelope (clearly identified as synthetic)
StereoBuffer gen_guitar_pluck(double sec, uint32_t sr) {
    StereoBuffer b = make_buf(sec, sr);
    const double notes[2] = {110.0, 146.83};
    for (size_t i = 0; i < b.left.size(); ++i) {
        const double t = static_cast<double>(i) / sr;
        const int seg = static_cast<int>(t / 1.5);
        const double lt = t - seg * 1.5;
        const double f0 = notes[seg & 1];
        const double attack = 1.0 - std::exp(-120.0 * lt);
        double s = 0.0;
        for (int h = 1; h <= 10; ++h) {
            const double decay = std::exp(-(1.6 + 0.55 * h) * lt);
            s += (0.55 / std::pow(h, 0.9)) * decay * std::sin(2.0 * kPi * f0 * h * lt + 0.2 * h);
        }
        b.left[i] = b.right[i] = static_cast<float>(std::max(-0.95, std::min(0.95, s * attack * 0.55)));
    }
    return b;
}

// Synthetic decaying 6-string strummed chord (clearly identified as synthetic)
StereoBuffer gen_chord_decay(double sec, uint32_t sr) {
    StereoBuffer b = make_buf(sec, sr);
    const double notes[6] = {82.41, 123.47, 164.81, 207.65, 246.94, 329.63};
    for (size_t i = 0; i < b.left.size(); ++i) {
        const double t = static_cast<double>(i) / sr;
        double s = 0.0;
        for (int k = 0; k < 6; ++k) {
            const double t0 = t - k * 0.018;
            if (t0 < 0.0) continue;
            const double env = (1.0 - std::exp(-75.0 * t0)) * std::exp(-0.85 * t0);
            for (int h = 1; h <= 5; ++h) {
                const double hd = std::exp(-0.25 * (h - 1) * t0);
                s += (0.14 / std::pow(h, 1.5)) * env * hd * std::sin(2.0 * kPi * notes[k] * h * t0);
            }
        }
        b.left[i] = b.right[i] = static_cast<float>(std::max(-0.95, std::min(0.95, s)));
    }
    return b;
}

// Synthetic dynamic picking variations (soft -> hard -> soft, tests BJT dynamic drive)
StereoBuffer gen_guitar_dynamics(double sec, uint32_t sr) {
    StereoBuffer b = make_buf(sec, sr);
    const double gains[4] = {0.18, 0.72, 0.25, 0.90};
    for (size_t i = 0; i < b.left.size(); ++i) {
        const double t = static_cast<double>(i) / sr;
        const int idx = std::min(3, static_cast<int>(t));
        const double lt = t - idx;
        const double g = gains[idx];
        const double env = (1.0 - std::exp(-110.0 * lt)) * std::exp(-2.1 * lt);
        double s = 0.0;
        for (int h = 1; h <= 8; ++h) {
            s += (0.50 / h) * std::sin(2.0 * kPi * 196.0 * h * lt);
        }
        b.left[i] = b.right[i] = static_cast<float>(std::max(-0.95, std::min(0.95, s * env * g)));
    }
    return b;
}

// Synthetic sustained harmonic-rich tone (tremolo-free steady harmonic bed)
StereoBuffer gen_sustained_harmonics(double sec, uint32_t sr) {
    StereoBuffer b = make_buf(sec, sr);
    for (size_t i = 0; i < b.left.size(); ++i) {
        const double t = static_cast<double>(i) / sr;
        const double fade = std::min(1.0, t * 20.0) * std::min(1.0, std::max(0.0, (sec - t) * 20.0));
        double s = 0.0;
        for (int h = 1; h <= 7; ++h) {
            s += (0.38 / h) * std::sin(2.0 * kPi * 164.81 * h * t);
        }
        b.left[i] = b.right[i] = static_cast<float>(s * fade * 0.55);
    }
    return b;
}

// Synthetic tremolo-free stationary pad
StereoBuffer gen_stationary_pad(double sec, uint32_t sr) {
    StereoBuffer b = make_buf(sec, sr);
    const double freqs[4] = {110.0, 164.81, 220.0, 277.18};
    for (size_t i = 0; i < b.left.size(); ++i) {
        const double t = static_cast<double>(i) / sr;
        const double env = (1.0 - std::exp(-3.0 * t)) * std::min(1.0, std::max(0.0, (sec - t) * 4.0));
        double s = 0.0;
        for (int k = 0; k < 4; ++k) {
            s += 0.14 * (std::sin(2.0 * kPi * freqs[k] * t) + 0.35 * std::sin(2.0 * kPi * 2.0 * freqs[k] * t));
        }
        b.left[i] = b.right[i] = static_cast<float>(s * env);
    }
    return b;
}

StereoBuffer gen_bass(double sec, uint32_t sr) {
    StereoBuffer b = make_buf(sec, sr);
    for (size_t i = 0; i < b.left.size(); ++i) {
        const double t = static_cast<double>(i) / sr;
        const double lt = std::fmod(t, 1.0);
        const double env = (1.0 - std::exp(-120.0 * lt)) * std::exp(-2.2 * lt);
        const double s = env * (0.45 * std::sin(2.0 * kPi * 55.0 * lt)
                                + 0.22 * std::sin(2.0 * kPi * 110.0 * lt)
                                + 0.10 * std::sin(2.0 * kPi * 165.0 * lt));
        b.left[i] = b.right[i] = static_cast<float>(s);
    }
    return b;
}

StereoBuffer gen_rhodes(double sec, uint32_t sr) {
    StereoBuffer b = make_buf(sec, sr);
    const double freqs[3] = {220.0, 277.18, 329.63};
    for (size_t i = 0; i < b.left.size(); ++i) {
        const double t = static_cast<double>(i) / sr;
        const double fund_env = (1.0 - std::exp(-150.0 * t)) * std::exp(-0.8 * t);
        const double tine_env = std::exp(-18.0 * t);
        double s = 0.0;
        for (double f : freqs) {
            s += 0.20 * fund_env * std::sin(2.0 * kPi * f * t)
               + 0.07 * tine_env * std::sin(2.0 * kPi * 7.0 * f * t);
        }
        b.left[i] = b.right[i] = static_cast<float>(s);
    }
    return b;
}

bool is_valid_wav_header(const fs::path& p, std::string& reason) {
    std::error_code ec;
    const auto sz = fs::file_size(p, ec);
    if (ec || sz <= 44) {
        reason = "file size <= 44 bytes (" + std::to_string(ec ? 0 : sz) + " bytes)";
        return false;
    }
    std::ifstream f(p, std::ios::binary);
    char hdr[12]{};
    f.read(hdr, 12);
    if (!f || std::string(hdr, 4) != "RIFF" || std::string(hdr + 8, 4) != "WAVE") {
        reason = "missing RIFF/WAVE header";
        return false;
    }
    return true;
}

struct ControlGroupSpec {
    std::string name;
    bool chorus;
    float rate_hz;
    float depth;
    float feedback;
    float mix;
    float input_drive;
    float sweep_min;
    float sweep_max;
    float lamp_lag;
    int factory_preset_for_studio; // >= 0 uses exact factory preset for Studio
};

ControlGroupSpec resolve_group(const std::string& name) {
    if (name == "classic_pulse" || name == "classic") {
        return {"classic_pulse", true, 0.78f, 0.76f, 0.25f, 0.50f, 1.55f, 0.56f, 0.96f, 1.10f, 0};
    }
    if (name == "slow_deep") {
        return {"slow_deep", true, 0.35f, 0.90f, 0.45f, 0.55f, 1.80f, 0.48f, 1.00f, 1.30f, -1};
    }
    if (name == "medium_pulse") {
        return {"medium_pulse", true, 1.10f, 0.80f, 0.30f, 0.50f, 1.55f, 0.56f, 0.96f, 1.00f, -1};
    }
    if (name == "fast_rotary") {
        return {"fast_rotary", true, 4.60f, 0.42f, 0.10f, 0.38f, 1.35f, 0.60f, 0.88f, 0.55f, 8};
    }
    if (name == "vibrato") {
        return {"vibrato", false, 1.05f, 0.64f, 0.14f, 1.00f, 1.35f, 0.58f, 0.92f, 1.12f, 5};
    }
    if (name == "clean_shallow") {
        return {"clean_shallow", true, 0.55f, 0.40f, 0.07f, 0.28f, 1.00f, 0.62f, 0.86f, 0.85f, 7};
    }
    throw std::runtime_error("Unknown listening group: " + name);
}

struct ConditionSpec {
    std::string id;
    std::string set_name;
    bool is_dry;
    std::string calibration_id;
    std::string calibration_fingerprint;
    UnivibeParams params;
    OpticalCalibration effective{};
};

UnivibeParams build_studio_params(const ControlGroupSpec& grp, const OpticalCalibration* cal_override) {
    UnivibeParams p;
    if (grp.factory_preset_for_studio >= 0) {
        p.rate_hz = grp.rate_hz;
        p.factory_preset = grp.factory_preset_for_studio;
    } else {
        p.preset = UnivibeParams::Preset::classic_chorus;
        p.mode_chorus = grp.chorus;
        p.rate_hz = grp.rate_hz;
        p.depth = grp.depth;
        p.feedback = grp.feedback;
        p.mix = grp.mix;
        p.input_drive = grp.input_drive;
        p.override_sweep = true;
        p.sweep_min = grp.sweep_min;
        p.sweep_max = grp.sweep_max;
        p.lamp_lag = grp.lamp_lag;
    }
    p.quality_mode = UnivibeParams::QualityMode::high;
    p.output_conditioning = true;
    p.seed = 1u;
    if (cal_override) {
        p.has_optical_calibration = true;
        p.optical_calibration = *cal_override;
    }
    return p;
}

std::vector<ConditionSpec> build_musical_conditions(const ControlGroupSpec& grp,
                                                    const pico2vibe_cal::OpticalCalibrationRecord& cand_b_rec) {
    const auto rec_a = pico2vibe_cal::get_calibration_record("cand_a_m41");
    const auto rec_reg = pico2vibe_cal::get_calibration_record("cand_b_region");
    const auto rec_refit = pico2vibe_cal::get_calibration_record("cand_b_refit");

    auto make_ref = [&](const OpticalCalibration& cal) {
        UnivibeParams p = pico2vibe_ref::make_reference_base(
            grp.chorus, grp.rate_hz, grp.depth, grp.sweep_min, grp.sweep_max, grp.lamp_lag, true);
        p.mix = grp.chorus ? grp.mix : 1.0f;
        p.has_optical_calibration = true;
        p.optical_calibration = OpticalModel::make_nominal(cal);
        return p;
    };

    const auto fp_a_var = pico2vibe_cal::optical_calibration_fingerprint(rec_a.cal, rec_a.model_version);
    const auto fp_a_nom = pico2vibe_cal::optical_calibration_fingerprint(OpticalModel::make_nominal(rec_a.cal), rec_a.model_version);
    const auto fp_b_var = pico2vibe_cal::optical_calibration_fingerprint(cand_b_rec.cal, cand_b_rec.model_version);
    const auto fp_b_nom = pico2vibe_cal::optical_calibration_fingerprint(OpticalModel::make_nominal(cand_b_rec.cal), cand_b_rec.model_version);
    const auto fp_reg_var = pico2vibe_cal::optical_calibration_fingerprint(rec_reg.cal, rec_reg.model_version);
    const auto fp_refit_var = pico2vibe_cal::optical_calibration_fingerprint(rec_refit.cal, rec_refit.model_version);

    return {
        {"A_dry", "musical", true, "dry", "dry", {}},
        {"B_studio_m41", "musical", false, rec_a.candidate_id, fp_a_var, build_studio_params(grp, &rec_a.cal)},
        {"C_ref_m41", "musical", false, rec_a.candidate_id, fp_a_nom, make_ref(rec_a.cal)},
        {"D_ref_cand_b", "musical", false, cand_b_rec.candidate_id, fp_b_nom, make_ref(cand_b_rec.cal)},
        {"E_studio_cand_b", "musical", false, cand_b_rec.candidate_id, fp_b_var, build_studio_params(grp, &cand_b_rec.cal)},
        {"F_studio_b_region", "musical", false, rec_reg.candidate_id, fp_reg_var, build_studio_params(grp, &rec_reg.cal)},
        {"G_studio_b_refit", "musical", false, rec_refit.candidate_id, fp_refit_var, build_studio_params(grp, &rec_refit.cal)},
    };
}

std::vector<ConditionSpec> build_scientific_conditions(const pico2vibe_cal::OpticalCalibrationRecord& cand_b_rec) {
    std::vector<ConditionSpec> out;
    out.push_back({"A_dry", "scientific", true, "dry", "dry", {}});
    const std::vector<std::pair<std::string, std::string>> order = {
        {"S1_cand_a_m41", "cand_a_m41"},
        {"S2_cand_b_m5", cand_b_rec.candidate_id},
        {"S3_cand_b_region", "cand_b_region"},
        {"S4_cand_b_thermal", "cand_b_thermal"},
        {"S5_cand_b_power", "cand_b_power"},
        {"S6_cand_b_refit", "cand_b_refit"},
    };
    for (const auto& [cond_id, cid] : order) {
        const auto rec = (cond_id == "S2_cand_b_m5") ? cand_b_rec : pico2vibe_cal::get_calibration_record(cid);
        const auto nom = OpticalModel::make_nominal(rec.cal);
        UnivibeParams p = pico2vibe_ref::make_reference_base(true, 1.0f, 0.85f, 0.58f, 0.98f, 1.0f, true);
        p.mix = 0.50f;
        p.has_optical_calibration = true;
        p.optical_calibration = nom;
        out.push_back({cond_id, "scientific", false, rec.candidate_id,
                       pico2vibe_cal::optical_calibration_fingerprint(nom, rec.model_version), p});
    }
    return out;
}

double exact_ref_cycle_samples(float rate_hz, float sr_hz) {
    const uint32_t step = static_cast<uint32_t>(rate_hz * (4294967296.0f / sr_hz) + 0.5f);
    return step ? (4294967296.0 / static_cast<double>(step)) : (static_cast<double>(sr_hz) / rate_hz);
}

void prepare_vibe_for_frozen(Vibe& v,
                             bool is_reference,
                             const OpticalCalibration& cal,
                             float sr_hz,
                             float rate_hz,
                             double target_phase) {
    v.prepare(sr_hz);
    v.set_voicing(VibeVoicing::ClassicChorus);
    v.set_quality_mode(VibeQualityMode::High);
    v.set_nominal_components(true);
    v.set_processing_variant(is_reference ? ProcessingVariant::Reference : ProcessingVariant::Studio);
    v.set_optical_calibration(cal);
    v.set_param(VibeParamId::LfoRateHz, rate_hz);
    v.set_param(VibeParamId::Depth, 0.85f);
    v.set_param(VibeParamId::SweepMin, 0.58f);
    v.set_param(VibeParamId::SweepMax, 0.98f);
    v.set_param(VibeParamId::Mix, 0.50f);
    v.set_param(VibeParamId::Feedback, is_reference ? 0.0f : 0.25f);
    v.set_param(VibeParamId::DriftAmount, 0.0f);
    v.set_param(VibeParamId::StereoWidth, 0.0f);
    v.set_param(VibeParamId::OutputGain, 1.0f);
    v.reseed(1u);
    v.snap_smoothed_params();

    std::array<float, PERIOD> z{};
    const long long warmup = static_cast<long long>(std::ceil(std::max(5.0 / rate_hz, 3.0) * sr_hz));
    for (long long rem = warmup; rem > 0;) {
        const int take = static_cast<int>(std::min<long long>(PERIOD, rem));
        v.out(z.data(), z.data(), take);
        rem -= take;
    }

    // Reach explicit wrap origin
    double prev = static_cast<double>(v.optical_frame(0).phase);
    const long long max_seek = static_cast<long long>(std::ceil(2.5 * sr_hz / rate_hz)) + 16;
    for (long long k = 0; k < max_seek; ++k) {
        v.out(z.data(), z.data(), 1);
        const double cur = static_cast<double>(v.optical_frame(0).phase);
        if (cur < prev) break;
        prev = cur;
    }

    // Advance to target_phase
    const double cyc = exact_ref_cycle_samples(rate_hz, sr_hz);
    const long long target_smp = static_cast<long long>(std::llround(target_phase * cyc));
    for (long long rem = target_smp; rem > 0;) {
        const int take = static_cast<int>(std::min<long long>(PERIOD, rem));
        v.out(z.data(), z.data(), take);
        rem -= take;
    }

    v.analysis_set_freeze_modulation(true);
    v.analysis_settle_greybox_coefficients();
    v.clear_audio_history_keep_modulation();
}

void run_frozen_analysis(const fs::path& frozen_csv) {
    pico2vibe_cal::detail::ensure_parent_dir(frozen_csv);
    std::ofstream out(frozen_csv);
    if (!out) throw std::runtime_error("Failed to open frozen CSV: " + frozen_csv.string());
    out << std::setprecision(8);
    out << "measurement_mode,variant,calibration_id,target_phase,measured_phase,input_type,input_level,"
        << "r1_ohms,brightness,analytical_notch_hz,analytical_notch_db,measured_notch_hz,measured_notch_db,"
        << "max_ir_fft_err_db,fund_amp,thd_db,frozen_state_delta,centroid_hz,rms\n";

    constexpr float kSr = 44100.0f;
    constexpr float kRate = 1.0f;
    constexpr size_t kIrLen = 8192;
    const std::array<double, 8> phases = {0.0, 0.125, 0.250, 0.375, 0.500, 0.625, 0.750, 0.875};
    const std::vector<std::string> cids = {"cand_a_m41", "cand_b_m5", "cand_b_region", "cand_b_refit"};

    for (const auto& cid : cids) {
        const auto cal = pico2vibe_cal::get_optical_calibration(cid, true);
        for (bool is_ref : {true, false}) {
            const std::string var_name = is_ref ? "reference" : "studio";
            for (double ph : phases) {
                if (!is_ref && (std::abs(ph - 0.0) > 1e-6 && std::abs(ph - 0.25) > 1e-6 &&
                                std::abs(ph - 0.5) > 1e-6 && std::abs(ph - 0.75) > 1e-6)) {
                    continue;
                }
                std::array<float, PERIOD> ol{}, orr{};
                Vibe v(ol.data(), orr.data());
                prepare_vibe_for_frozen(v, is_ref, cal, kSr, kRate, ph);

                const auto pre_opt = v.optical_frame(0);
                const auto pre_coef = v.analysis_greybox_target(0);

                // Analytical target transfer function at frozen phase
                double ana_notch_hz = 0.0, ana_notch_db = 0.0;
                std::vector<double> ana_mag_db(kIrLen / 2, 0.0);
                for (size_t k = 1; k < kIrLen / 2; ++k) {
                    const double f = static_cast<double>(k) * kSr / static_cast<double>(kIrLen);
                    const std::complex<double> z1 = std::polar(1.0, -2.0 * kPi * f / kSr);
                    std::complex<double> h(1.0, 0.0);
                    for (int c = 0; c < 4; ++c) {
                        const auto& cf = v.analysis_greybox_target(c);
                        h *= (static_cast<double>(cf.b0) + static_cast<double>(cf.b1) * z1) /
                             (1.0 + static_cast<double>(cf.a1) * z1);
                    }
                    const auto& vp = v.analysis_vibe_params();
                    const double hpf_hz = std::max<double>(
                        vp.tuning.pre_hpf_hz_min,
                        std::min<double>(vp.tuning.pre_hpf_hz_max, vp.user.pre_hpf_hz));
                    const double hp_a = std::exp(-2.0 * kPi * hpf_hz / kSr);
                    const std::complex<double> h_hp = hp_a * (1.0 - z1) / (1.0 - hp_a * z1);
                    const double db = 20.0 * std::log10(std::max(1e-12, std::abs(0.5 + 0.5 * h_hp * h)));
                    ana_mag_db[k] = db;
                    if (f >= 40.0 && f <= 12000.0 && db < ana_notch_db) {
                        ana_notch_db = db;
                        ana_notch_hz = f;
                    }
                }

                // Impulse response measurement (frozen linear network / small-signal Studio)
                std::vector<double> ir(kIrLen, 0.0);
                std::array<float, PERIOD> in_b{};
                for (size_t pos = 0; pos < kIrLen; pos += PERIOD) {
                    std::fill(in_b.begin(), in_b.end(), 0.0f);
                    if (pos == 0) in_b[0] = is_ref ? 1.0f : 0.05f;
                    v.out(in_b.data(), in_b.data(), PERIOD);
                    for (size_t j = 0; j < PERIOD; ++j) {
                        ir[pos + j] = static_cast<double>(ol[j]) / (is_ref ? 1.0 : 0.05);
                    }
                }
                const auto post_opt = v.optical_frame(0);
                const auto post_coef = v.analysis_greybox_target(0);
                const double state_delta = std::abs(post_opt.brightness - pre_opt.brightness) +
                                           std::abs(post_opt.resistance[0] - pre_opt.resistance[0]) +
                                           std::abs(post_coef.b0 - pre_coef.b0);

                std::vector<std::complex<double>> fft_ir(kIrLen);
                for (size_t i = 0; i < kIrLen; ++i) fft_ir[i] = {ir[i], 0.0};
                pico2vibe_audio::fft_radix2(fft_ir);
                double meas_notch_hz = 0.0, meas_notch_db = 0.0, max_err_db = 0.0;
                for (size_t k = 1; k < kIrLen / 2; ++k) {
                    const double f = static_cast<double>(k) * kSr / static_cast<double>(kIrLen);
                    const double db = 20.0 * std::log10(std::max(1e-12, std::abs(fft_ir[k])));
                    if (f >= 40.0 && f <= 12000.0) {
                        if (is_ref) max_err_db = std::max(max_err_db, std::abs(db - ana_mag_db[k]));
                        if (db < meas_notch_db) {
                            meas_notch_db = db;
                            meas_notch_hz = f;
                        }
                    }
                }
                out << (is_ref ? "frozen_linear_impulse" : "frozen_small_signal_impulse") << ','
                    << var_name << ',' << cid << ',' << ph << ',' << pre_opt.phase << ','
                    << "impulse," << (is_ref ? 1.0 : 0.05) << ','
                    << pre_opt.resistance[0] << ',' << pre_opt.brightness << ','
                    << ana_notch_hz << ',' << ana_notch_db << ',' << meas_notch_hz << ',' << meas_notch_db << ','
                    << max_err_db << ",0,-120," << state_delta << ",,\n";

                // Multi-level small-signal vs large-signal 440 Hz sine distortion at phase 0.250
                if (std::abs(ph - 0.250) < 1e-6) {
                    for (double amp : {0.01, 0.10, 0.50}) {
                        prepare_vibe_for_frozen(v, is_ref, cal, kSr, kRate, ph);
                        const StereoBuffer sine = gen_sine(440.0, amp, 1.5, static_cast<uint32_t>(kSr));
                        std::vector<float> yl(sine.left.size()), yr(sine.left.size());
                        for (size_t pos = 0; pos < sine.left.size(); pos += PERIOD) {
                            const int take = static_cast<int>(std::min<size_t>(PERIOD, sine.left.size() - pos));
                            v.out(const_cast<float*>(sine.left.data() + pos),
                                  const_cast<float*>(sine.right.data() + pos), take);
                            for (int j = 0; j < take; ++j) {
                                yl[pos + j] = ol[j];
                                yr[pos + j] = orr[j];
                            }
                        }
                        const auto sm = pico2vibe_audio::analyze_tone_distortion(
                            yl, static_cast<uint32_t>(kSr), 440.0, 0.0,
                            pico2vibe_audio::SpectralWindow::BlackmanHarris4, 0, 32768u, 8192u);
                        out << (is_ref ? "frozen_reference_sine" : "frozen_studio_sine") << ','
                            << var_name << ',' << cid << ',' << ph << ',' << v.optical_frame(0).phase << ','
                            << "sine_440hz," << amp << ','
                            << pre_opt.resistance[0] << ',' << pre_opt.brightness << ','
                            << ana_notch_hz << ',' << ana_notch_db << ",0,0,0,"
                            << sm.fundamental_amp << ',' << sm.thd_db << ",0,,\n";
                    }
                }
            }
        }
    }

    // Also record an explicit moving impulse row (Domain C) so frozen vs moving difference is documented
    for (bool is_ref : {true, false}) {
        const auto cal_a = pico2vibe_cal::get_optical_calibration("cand_a_m41", is_ref);
        UnivibeParams p = is_ref
            ? pico2vibe_ref::make_reference_base(true, 1.0f, 0.85f, 0.58f, 0.98f, 1.0f, true)
            : build_studio_params(resolve_group("classic_pulse"), &cal_a);
        p.has_optical_calibration = true;
        p.optical_calibration = cal_a;
        p.sample_rate_hz = kSr;
        StereoBuffer imp = gen_impulse(1.0, static_cast<uint32_t>(kSr));
        DesktopUnivibeProcessor proc(p);
        proc.process_in_place(imp.left, imp.right);
        const auto m = pico2vibe_audio::analyze_basic_audio(imp, nullptr, true);
        out << "moving_effect_impulse," << (is_ref ? "reference" : "studio") << ",cand_a_m41,,,impulse,0.8,,,,,,,,,,,"
            << m.centroid_hz << ',' << m.rms << '\n';
    }
    out.flush();
    if (!out) throw std::runtime_error("Failed writing frozen CSV");
}

void run_spectral_validation_suite(const fs::path& spec_csv) {
    pico2vibe_cal::detail::ensure_parent_dir(spec_csv);
    std::ofstream out(spec_csv);
    if (!out) throw std::runtime_error("Failed to open spectral validation CSV: " + spec_csv.string());
    out << std::setprecision(8);
    out << "regime,variant,calibration_id,signal_type,sample_rate_hz,lfo_hz,n_win,n_fft,df_hz,"
        << "fund_amp,fund_dbfs,h2_dbc,h3_dbc,h4_dbc,h5_dbc,thd_db,thd_n_db,imd_db,sideband_db,"
        << "residual_unclassified_db,noise_floor_db,sidebands_resolved,harmonic_sideband_collision\n";

    constexpr uint32_t kSr = 44100u;
    const auto cal_a = pico2vibe_cal::get_optical_calibration("cand_a_m41", true);
    const double sec = 12.0; // >524288 samples -> df=0.084 Hz resolves 1 Hz sidebands cleanly with BlackmanHarris4
    const StereoBuffer s_440 = gen_sine(440.0, 0.25, sec, kSr);
    const StereoBuffer s_imd = gen_imd_twotone(sec, kSr);

    auto emit = [&](const std::string& regime, const std::string& var, const std::string& cid,
                    const std::string& stype, const pico2vibe_audio::SpectralDistortionMetrics& m) {
        out << regime << ',' << var << ',' << cid << ',' << stype << ',' << kSr << ',' << m.lfo_hz << ','
            << m.n_win << ',' << m.n_fft << ',' << m.df_hz << ','
            << m.fundamental_amp << ',' << m.fundamental_dbfs << ','
            << m.harmonics_dbc[0] << ',' << m.harmonics_dbc[1] << ','
            << m.harmonics_dbc[2] << ',' << m.harmonics_dbc[3] << ','
            << m.thd_db << ',' << m.thd_n_db << ',' << m.imd_db << ',' << m.sideband_db << ','
            << m.residual_unclassified_db << ',' << m.noise_floor_db << ','
            << (m.sidebands_resolved ? 1 : 0) << ',' << (m.harmonic_sideband_collision ? 1 : 0) << '\n';
    };

    // A: Frozen linear network (Reference), B: Frozen small-signal Reference, C: Frozen Studio nonlinear
    for (int mode = 0; mode < 3; ++mode) {
        const bool is_ref = (mode != 2);
        const std::string regime = (mode == 0) ? "A_frozen_linear_network"
                                 : (mode == 1) ? "B_frozen_ref_small_signal"
                                               : "C_frozen_studio_nonlinear";
        const double amp_scale = (mode == 1) ? 0.2 : 1.0;
        for (const char* stype : {"sine_440hz", "imd_600_700hz"}) {
            std::array<float, PERIOD> ol{}, orr{};
            Vibe v(ol.data(), orr.data());
            prepare_vibe_for_frozen(v, is_ref, cal_a, static_cast<float>(kSr), 1.0f, 0.250);
            const StereoBuffer& src = (std::string(stype) == "sine_440hz") ? s_440 : s_imd;
            std::vector<float> yl(src.left.size());
            for (size_t pos = 0; pos < src.left.size(); pos += PERIOD) {
                std::array<float, PERIOD> inl{};
                const int take = static_cast<int>(std::min<size_t>(PERIOD, src.left.size() - pos));
                for (int j = 0; j < take; ++j) inl[j] = static_cast<float>(src.left[pos + j] * amp_scale);
                v.out(inl.data(), inl.data(), take);
                for (int j = 0; j < take; ++j) yl[pos + j] = ol[j];
            }
            const auto sm = (std::string(stype) == "sine_440hz")
                ? pico2vibe_audio::analyze_tone_distortion(yl, kSr, 440.0, 0.0, pico2vibe_audio::SpectralWindow::BlackmanHarris4, 0, 524288u, 4096u)
                : pico2vibe_audio::analyze_twotone_imd(yl, kSr, 600.0, 700.0, 0.0, pico2vibe_audio::SpectralWindow::BlackmanHarris4, 0, 524288u, 4096u);
            emit(regime, is_ref ? "reference" : "studio", "cand_a_m41", stype, sm);
        }
    }

    // D: Moving Reference effect, E: Moving Studio effect (1.0 Hz LFO, separating modulation sidebands from THD/IMD)
    for (bool is_ref : {true, false}) {
        const std::string regime = is_ref ? "D_moving_reference" : "E_moving_studio";
        for (const char* cid : {"cand_a_m41", "cand_b_m5", "cand_b_region", "cand_b_refit"}) {
            const auto cal = pico2vibe_cal::get_optical_calibration(cid, is_ref);
            UnivibeParams p = is_ref
                ? pico2vibe_ref::make_reference_base(true, 1.0f, 0.85f, 0.58f, 0.98f, 1.0f, true)
                : build_studio_params(resolve_group("classic_pulse"), &cal);
            p.rate_hz = 1.0f;
            p.sample_rate_hz = static_cast<float>(kSr);
            p.has_optical_calibration = true;
            p.optical_calibration = cal;
            for (const char* stype : {"sine_440hz", "imd_600_700hz"}) {
                StereoBuffer buf = (std::string(stype) == "sine_440hz") ? s_440 : s_imd;
                DesktopUnivibeProcessor proc(p);
                proc.process_in_place(buf.left, buf.right);
                const size_t skip = 44100u; // skip 1 s warmup
                const auto sm = (std::string(stype) == "sine_440hz")
                    ? pico2vibe_audio::analyze_tone_distortion(buf.left, kSr, 440.0, 1.0, pico2vibe_audio::SpectralWindow::BlackmanHarris4, 10, 524288u, skip)
                    : pico2vibe_audio::analyze_twotone_imd(buf.left, kSr, 600.0, 700.0, 1.0, pico2vibe_audio::SpectralWindow::BlackmanHarris4, 10, 524288u, skip);
                emit(regime, is_ref ? "reference" : "studio", cid, stype, sm);
            }
        }
    }

    out.flush();
    if (!out) throw std::runtime_error("Failed writing spectral validation CSV");
}

}  // namespace

int main(int argc, char** argv) {
    try {
        fs::path out_csv = "docs/regression/m5-1/audio-comparison.csv";
        fs::path levels_csv;
        fs::path frozen_csv;
        fs::path spectral_csv;
        fs::path wav_dir;
        fs::path user_di_dir;
        bool has_user_di_dir = false;
        bool write_wavs = false;
        bool synth_only = false;
        bool di_only = false;
        bool minimal_signals = false;
        bool skip_compare = false;
        uint32_t sample_rate_hz = 44100u;
        std::string set_mode = "musical"; // musical | scientific | both
        std::string group_name = "classic_pulse";
        pico2vibe_cal::OpticalCalibrationRecord cand_b_rec = pico2vibe_cal::get_calibration_record("cand_b_m5");

        for (int i = 1; i < argc; ++i) {
            std::string arg = argv[i];
            auto next = [&]() -> std::string {
                if (i + 1 >= argc) throw std::runtime_error("Missing value for " + arg);
                return argv[++i];
            };
            if (arg == "--out-csv") out_csv = next();
            else if (arg == "--levels-csv") levels_csv = next();
            else if (arg == "--frozen-csv") frozen_csv = next();
            else if (arg == "--spectral-csv") spectral_csv = next();
            else if (arg == "--wav-out-dir") { wav_dir = next(); write_wavs = true; }
            else if (arg == "--user-di-dir") { user_di_dir = next(); has_user_di_dir = true; }
            else if (arg == "--sample-rate") {
                const std::string val = next();
                size_t idx = 0;
                const double sr = std::stod(val, &idx);
                if (idx != val.size() || !std::isfinite(sr) ||
                    sr < pico2vibe_audio::kMinSampleRateHz || sr > pico2vibe_audio::kMaxSampleRateHz) {
                    throw std::runtime_error("Invalid --sample-rate: " + val);
                }
                sample_rate_hz = static_cast<uint32_t>(std::llround(sr));
            }
            else if (arg == "--set") set_mode = next();
            else if (arg == "--group") group_name = next();
            else if (arg == "--cand-id") cand_b_rec = pico2vibe_cal::get_calibration_record(next());
            else if (arg == "--cand-bias-region") {
                cand_b_rec = pico2vibe_cal::parse_bias_region_override(next(), cand_b_rec.candidate_id);
            }
            else if (arg == "--synth-only") synth_only = true;
            else if (arg == "--di-only") di_only = true;
            else if (arg == "--minimal-signals") minimal_signals = true;
            else if (arg == "--skip-compare") skip_compare = true;
            else throw std::runtime_error("Unknown arg: " + arg);
        }

        if (!frozen_csv.empty()) {
            run_frozen_analysis(frozen_csv);
        }
        if (!spectral_csv.empty()) {
            run_spectral_validation_suite(spectral_csv);
        }
        if (skip_compare) {
            return 0;
        }

        const fs::path chords_path = "desktop_tools/test_audio/chords.wav";
        if (fs::exists(chords_path)) {
            std::string reason;
            if (!is_valid_wav_header(chords_path, reason)) {
                std::cout << "[audio_check] Skipped invalid audio fixture " << chords_path << ": " << reason << '\n';
            }
        }

        struct SignalItem {
            std::string name;
            StereoBuffer buf;
            bool check_thd = false;
            bool check_imd = false;
            bool rectangular_win = false;
            bool is_synthetic = true;
            double f0_hz = 440.0;
        };
        std::vector<SignalItem> signals;

        if (!di_only) {
            if (minimal_signals) {
                signals.push_back({"synthetic_sine_440hz", gen_sine(440.0, 0.50, 1.5, sample_rate_hz), true, false, false, true, 440.0});
                signals.push_back({"synthetic_guitar_pluck", gen_guitar_pluck(2.0, sample_rate_hz), false, false, false, true, 110.0});
            } else {
                signals = {
                    {"synthetic_sine_440hz", gen_sine(440.0, 0.50, 2.0, sample_rate_hz), true, false, false, true, 440.0},
                    {"synthetic_multitone", gen_multitone(2.0, sample_rate_hz), false, false, false, true, 0.0},
                    {"synthetic_imd_twotone", gen_imd_twotone(2.0, sample_rate_hz), false, true, false, true, 600.0},
                    {"synthetic_log_sweep", gen_log_sweep(4.0, sample_rate_hz), false, false, false, true, 0.0},
                    {"synthetic_moving_impulse", gen_impulse(1.0, sample_rate_hz), false, false, true, true, 0.0},
                    {"synthetic_pink_noise", gen_pink_noise(2.0, sample_rate_hz), false, false, false, true, 0.0},
                    {"synthetic_guitar_pluck", gen_guitar_pluck(3.0, sample_rate_hz), false, false, false, true, 110.0},
                    {"synthetic_chord_decay", gen_chord_decay(3.0, sample_rate_hz), false, false, false, true, 0.0},
                    {"synthetic_guitar_dynamics", gen_guitar_dynamics(4.0, sample_rate_hz), false, false, false, true, 196.0},
                    {"synthetic_sustained_harmonics", gen_sustained_harmonics(3.0, sample_rate_hz), false, false, false, true, 164.81},
                    {"synthetic_stationary_pad", gen_stationary_pad(4.0, sample_rate_hz), false, false, false, true, 0.0},
                    {"synthetic_bass", gen_bass(3.0, sample_rate_hz), false, false, false, true, 55.0},
                    {"synthetic_rhodes", gen_rhodes(3.0, sample_rate_hz), false, false, false, true, 220.0},
                };
            }
        }

        if (has_user_di_dir) {
            if (!fs::exists(user_di_dir) || !fs::is_directory(user_di_dir)) {
                throw std::runtime_error("Requested --user-di-dir does not exist or is not a directory: " + user_di_dir.string());
            }
            if (!synth_only) {
                std::vector<fs::path> wav_paths;
                for (const auto& entry : fs::directory_iterator(user_di_dir)) {
                    if (entry.is_regular_file()) {
                        std::string ext = entry.path().extension().string();
                        std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
                        if (ext == ".wav") wav_paths.push_back(entry.path());
                    }
                }
                std::sort(wav_paths.begin(), wav_paths.end());
                std::set<std::string> used_ids;
                for (const auto& p : wav_paths) {
                    std::string reason;
                    if (!is_valid_wav_header(p, reason)) {
                        std::cout << "[audio_check] Skipped invalid user WAV " << p << ": " << reason << '\n';
                        continue;
                    }
                    try {
                        StereoBuffer di = read_wav_file(p.string());
                        if (!pico2vibe_audio::validate_stereo_buffer(di, reason)) {
                            std::cout << "[audio_check] Skipped invalid user WAV " << p << ": " << reason << '\n';
                            continue;
                        }
                        const auto base = "user_di_" + p.stem().string();
                        auto id = base;
                        for (size_t n = 2; !used_ids.insert(id).second; ++n)
                            id = base + "_" + std::to_string(n);
                        signals.push_back({id, std::move(di), false, false, false, false, 0.0});
                    } catch (const std::exception& e) {
                        std::cout << "[audio_check] Skipped invalid user WAV " << p << ": " << e.what() << '\n';
                    }
                }
            }
        }

        if (signals.empty()) {
            throw std::runtime_error("No valid input signals to process");
        }

        const ControlGroupSpec grp = resolve_group(group_name);
        std::vector<ConditionSpec> conds;
        if (set_mode == "musical" || set_mode == "both") {
            auto mc = build_musical_conditions(grp, cand_b_rec);
            conds.insert(conds.end(), mc.begin(), mc.end());
        }
        if (set_mode == "scientific" || set_mode == "both") {
            auto sc = build_scientific_conditions(cand_b_rec);
            for (auto& c : sc) {
                if (set_mode == "both" && c.id == "A_dry") continue;
                conds.push_back(std::move(c));
            }
        }
        if (conds.empty()) {
            throw std::runtime_error("Invalid --set mode (expected musical|scientific|both): " + set_mode);
        }

        pico2vibe_cal::detail::ensure_parent_dir(out_csv);
        std::ofstream csv(out_csv);
        if (!csv) throw std::runtime_error("Failed to open --out-csv: " + out_csv.string());
        csv << std::setprecision(7);
        csv << "signal,synthetic,set_name,group_name,condition,calibration_id,calibration_fingerprint,"
            << "input_sr_hz,output_sr_hz,channels,sample_count,"
            << "rms,peak,crest_db,dc_offset,centroid_hz,low_db,mid_db,high_db,"
            << "stereo_corr,mono_fold_db,am_depth,thd_db,sideband_db,sideband_status,thd_n_db,imd_db,"
            << "diff_rms_raw_db,diff_rms_matched_db,level_match_method,match_gain_used,applied_gain,orig_lufs,final_lufs,peak_dbfs,clipping_count\n";

        std::ofstream lcsv;
        if (!levels_csv.empty()) {
            pico2vibe_cal::detail::ensure_parent_dir(levels_csv);
            lcsv.open(levels_csv);
            if (!lcsv) throw std::runtime_error("Failed to open --levels-csv: " + levels_csv.string());
            lcsv << std::setprecision(7);
            lcsv << "signal,set_name,group_name,condition,calibration_id,calibration_fingerprint,"
                 << "sample_rate_hz,channels,sample_count,orig_rms,orig_lufs,orig_lufs_valid,"
                 << "level_match_method,match_gain,common_headroom_gain,applied_gain,final_rms,final_lufs,final_lufs_valid,peak_lin,peak_dbfs,clipping_count\n";
        }

        std::ofstream meta;
        if (write_wavs) {
            fs::create_directories(wav_dir);
            meta.open(wav_dir / "pack_meta.json");
            if (!meta) throw std::runtime_error("Failed to open pack_meta.json");
            meta << "{\n  \"group\": \"" << grp.name << "\",\n  \"set_mode\": \"" << set_mode << "\",\n  \"signals\": [\n";
        }

        for (size_t si = 0; si < signals.size(); ++si) {
            const auto& sig = signals[si];
            std::vector<StereoBuffer> raw_outputs;
            raw_outputs.reserve(conds.size());

            for (auto& cond : conds) {
                StereoBuffer out = sig.buf;
                if (!cond.is_dry) {
                    UnivibeParams p = cond.params;
                    p.sample_rate_hz = static_cast<float>(sig.buf.sample_rate);
                    DesktopUnivibeProcessor proc(p);
                    // Factory voicing may adjust lamp timing relative to the catalog entry.
                    cond.effective = proc.effective_calibration();
                    cond.calibration_fingerprint = pico2vibe_cal::optical_calibration_fingerprint(cond.effective);
                    proc.process_in_place(out.left, out.right);
                }
                raw_outputs.push_back(std::move(out));
            }

            // Group level matching: BS.1770-4 LUFS (or RMS fallback) + common group peak headroom ceiling
            const auto lvl_entries = pico2vibe_audio::compute_group_level_matching(raw_outputs, 0u, -1.0);

            if (write_wavs) {
                if (si > 0) meta << ",\n";
                meta << "    {\"signal\": \"" << pico2vibe_cal::detail::json_escape(sig.name)
                     << "\", \"synthetic\": " << (sig.is_synthetic ? "true" : "false")
                     << ", \"sample_rate_hz\": " << sig.buf.sample_rate
                     << ", \"channels\": " << sig.buf.source_channels
                     << ", \"sample_count\": " << sig.buf.left.size()
                     << ", \"conditions\": [";
            }

            for (size_t ci = 0; ci < conds.size(); ++ci) {
                const auto& cond = conds[ci];
                const auto& out = raw_outputs[ci];
                const auto& le = lvl_entries[ci];
                const auto bm = pico2vibe_audio::analyze_basic_audio(out, &sig.buf, sig.rectangular_win);

                std::string sb_status = "not_applicable";
                double thd_db = -120.0, sideband_db = -120.0, thd_n_db = -120.0, imd_db = -120.0;
                if (sig.check_thd) {
                    const double lfo_hz = cond.is_dry ? 0.0 : cond.params.rate_hz;
                    const auto sm = pico2vibe_audio::analyze_tone_distortion(
                        out.left, out.sample_rate, sig.f0_hz, lfo_hz,
                        pico2vibe_audio::SpectralWindow::BlackmanHarris4, 8, 65536u,
                        out.left.size() > out.sample_rate ? out.sample_rate / 2 : 0u);
                    if (sm.valid) {
                        thd_db = sm.thd_db;
                        if (lfo_hz > 0) sb_status = sm.sidebands_resolved ? "resolved" : "unresolved";
                        sideband_db = sm.sideband_db;
                        thd_n_db = sm.thd_n_db;
                    }
                }
                if (sig.check_imd) {
                    const double lfo_hz = cond.is_dry ? 0.0 : cond.params.rate_hz;
                    const auto sm = pico2vibe_audio::analyze_twotone_imd(
                        out.left, out.sample_rate, 600.0, 700.0, lfo_hz,
                        pico2vibe_audio::SpectralWindow::BlackmanHarris4, 8, 65536u,
                        out.left.size() > out.sample_rate ? out.sample_rate / 2 : 0u);
                    if (sm.valid) {
                        imd_db = sm.imd_db;
                        if (lfo_hz > 0) sb_status = sm.sidebands_resolved ? "resolved" : "unresolved";
                        sideband_db = sm.sideband_db;
                        thd_n_db = sm.thd_n_db;
                    }
                }

                csv << pico2vibe_cal::detail::csv_escape(sig.name) << ',' << (sig.is_synthetic ? 1 : 0) << ',' << cond.set_name << ',' << grp.name << ','
                    << cond.id << ',' << cond.calibration_id << ',' << cond.calibration_fingerprint << ','
                    << sig.buf.sample_rate << ',' << out.sample_rate << ',' << out.source_channels << ',' << out.left.size() << ','
                    << bm.rms << ',' << bm.peak << ',' << bm.crest_db << ',' << bm.dc_offset << ','
                    << bm.centroid_hz << ',' << bm.low_db << ',' << bm.mid_db << ',' << bm.high_db << ','
                    << bm.stereo_corr << ',' << bm.mono_fold_db << ',' << bm.am_depth << ','
                    << thd_db << ',';
                if (sb_status == "resolved") csv << sideband_db;
                csv << ',' << sb_status << ',' << thd_n_db << ',' << imd_db << ','
                    << bm.diff_raw_db << ',' << bm.diff_matched_db << ','
                    << pico2vibe_audio::level_match_method_name(le.method) << ','
                    << le.match_gain << ',' << le.applied_gain << ','
                    << le.orig_lufs << ',' << le.final_lufs << ',' << le.peak_dbfs << ',' << le.clipping_count << '\n';

                if (lcsv.is_open()) {
                    lcsv << pico2vibe_cal::detail::csv_escape(sig.name) << ',' << cond.set_name << ',' << grp.name << ',' << cond.id << ','
                         << cond.calibration_id << ',' << cond.calibration_fingerprint << ','
                         << le.sample_rate_hz << ',' << le.channels << ',' << le.sample_count << ','
                         << le.orig_rms << ',' << le.orig_lufs << ',' << (le.orig_lufs_valid ? 1 : 0) << ','
                         << pico2vibe_audio::level_match_method_name(le.method) << ','
                         << le.match_gain << ',' << le.common_headroom_gain << ',' << le.applied_gain << ','
                         << le.final_rms << ',' << le.final_lufs << ',' << (le.final_lufs_valid ? 1 : 0) << ','
                         << le.peak_lin << ',' << le.peak_dbfs << ',' << le.clipping_count << '\n';
                }

                if (write_wavs) {
                    const fs::path raw_dir = wav_dir / "raw" / sig.name;
                    const fs::path match_dir = wav_dir / "level_matched" / sig.name;
                    fs::create_directories(raw_dir);
                    fs::create_directories(match_dir);
                    write_wav_file_float32((raw_dir / (cond.id + ".wav")).string(), out);
                    StereoBuffer matched = out;
                    const float g = static_cast<float>(le.applied_gain);
                    for (size_t k = 0; k < matched.left.size(); ++k) {
                        matched.left[k] *= g;
                        matched.right[k] *= g;
                    }
                    write_wav_file_float32((match_dir / (cond.id + ".wav")).string(), matched);

                    if (ci > 0) meta << ", ";
                    meta << "{\"id\": \"" << cond.id
                         << "\", \"set_name\": \"" << cond.set_name
                         << "\", \"calibration_id\": \"" << cond.calibration_id
                         << "\", \"fingerprint\": \"" << cond.calibration_fingerprint
                         << "\"";
                    if (!cond.is_dry) {
                        meta << ", \"lampAttack\": " << cond.effective.lampAttack
                             << ", \"lampRelease\": " << cond.effective.lampRelease
                             << ", \"ldrCurve\": " << cond.effective.ldrCurve;
                    }
                    meta << ", \"is_dry\": " << (cond.is_dry ? "true" : "false")
                         << ", \"level_match_method\": \"" << pico2vibe_audio::level_match_method_name(le.method)
                         << "\", \"applied_gain\": " << le.applied_gain
                         << ", \"orig_rms\": " << le.orig_rms
                         << ", \"orig_lufs\": " << le.orig_lufs
                         << ", \"final_rms\": " << le.final_rms
                         << ", \"final_lufs\": " << le.final_lufs
                         << ", \"peak_dbfs\": " << le.peak_dbfs
                         << ", \"clipping_count\": " << le.clipping_count << "}";
                }
            }
            if (write_wavs) meta << "]}";
        }

        csv.flush();
        if (!csv) throw std::runtime_error("Failed writing --out-csv: " + out_csv.string());
        if (lcsv.is_open()) {
            lcsv.flush();
            if (!lcsv) throw std::runtime_error("Failed writing --levels-csv: " + levels_csv.string());
        }
        if (write_wavs) {
            meta << "\n  ]\n}\n";
            meta.flush();
            if (!meta) throw std::runtime_error("Failed writing pack_meta.json");
        }

        std::cout << "m5_audio_compare complete: " << out_csv << " (" << signals.size() << " signals x " << conds.size() << " conditions)\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "m5_audio_compare error: " << e.what() << '\n';
        return 1;
    }
}
