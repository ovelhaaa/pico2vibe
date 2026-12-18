#include "dsp/vibe_core.hpp"
#include "dsp/factory_presets.hpp"
#include "dsp/production_optical_calibration.hpp"
#include "audio_analysis.hpp"
#include "loudness.hpp"
#include "notch_branch_tracker.hpp"
#include "notch_cycle_scheduler.hpp"
#include "optical_calibrations.hpp"
#include "processor.hpp"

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

constexpr double kPi = 3.14159265358979323846;

OpticalCalibration make_true_m41_calibration_for_voicing(VibeVoicing voicing) {
    const VibePreset preset = make_vibe_preset(voicing);
    OpticalCalibration c{};
    c.lampAttack = preset.tuning.lamp_attack_sec * 2.4f;
    c.lampRelease = preset.tuning.lamp_release_sec * 1.75f;
    c.ldrCurve = 1.2f * clampf(preset.tuning.ldr_curve / 7.6009f, 0.5f, 2.0f);
    c.tolerance = 0.012f;
    return c;
}

struct GroupSpec {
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
    int factory_preset_for_studio;
};

const std::vector<GroupSpec>& control_groups() {
    static const std::vector<GroupSpec> kGroups = {
        {"classic_pulse", true, 0.78f, 0.76f, 0.25f, 0.50f, 1.55f, 0.56f, 0.96f, 1.10f, 0},
        {"slow_deep", true, 0.35f, 0.90f, 0.45f, 0.55f, 1.80f, 0.48f, 1.00f, 1.30f, -1},
        {"medium_pulse", true, 1.10f, 0.80f, 0.30f, 0.50f, 1.55f, 0.56f, 0.96f, 1.00f, -1},
        {"fast_rotary", true, 4.60f, 0.42f, 0.10f, 0.38f, 1.35f, 0.60f, 0.88f, 0.55f, 8},
        {"vibrato", false, 1.05f, 0.64f, 0.14f, 1.00f, 1.35f, 0.58f, 0.92f, 1.12f, 5},
        {"clean_shallow", true, 0.55f, 0.40f, 0.07f, 0.28f, 1.00f, 0.62f, 0.86f, 0.85f, 7},
    };
    return kGroups;
}

UnivibeParams build_group_params(const GroupSpec& grp,
                                 float sr_hz,
                                 UnivibeParams::QualityMode qm,
                                 const OpticalCalibration* cal_override) {
    UnivibeParams p;
    if (grp.factory_preset_for_studio >= 0) {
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
    p.sample_rate_hz = sr_hz;
    p.quality_mode = qm;
    p.output_conditioning = true;
    p.seed = 1u;
    if (cal_override != nullptr) {
        p.has_optical_calibration = true;
        p.optical_calibration = *cal_override;
    }
    return p;
}

void generate_signal(const std::string& sig_name, uint32_t sr, double sec,
                     std::vector<float>& left, std::vector<float>& right) {
    const size_t n = static_cast<size_t>(std::llround(sec * static_cast<double>(sr)));
    left.assign(n, 0.0f);
    right.assign(n, 0.0f);
    if (sig_name == "pink_noise") {
        uint32_t rng = 0x87654321u;
        double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
        for (size_t i = 0; i < n; ++i) {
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
            left[i] = right[i] = std::max(-0.95f, std::min(0.95f, pink * 0.35f));
        }
    } else if (sig_name == "broadband_noise") {
        uint32_t rng = 0x51A7F00Du;
        for (size_t i = 0; i < n; ++i) {
            rng = rng * 1664525u + 1013904223u;
            const float w = static_cast<float>(
                (static_cast<double>((rng >> 8) & 0x00FFFFFFu) / 16777215.0 * 2.0 - 1.0) * 0.28);
            left[i] = right[i] = w;
        }
    } else if (sig_name == "sine_440hz") {
        for (size_t i = 0; i < n; ++i) {
            const float s = static_cast<float>(0.45 * std::sin(2.0 * kPi * 440.0 * i / sr));
            left[i] = right[i] = s;
        }
    } else if (sig_name == "multitone") {
        const double freqs[4] = {110.0, 330.0, 1320.0, 4180.0};
        for (size_t i = 0; i < n; ++i) {
            const double t = static_cast<double>(i) / sr;
            double s = 0.0;
            for (int k = 0; k < 4; ++k) s += 0.14 * std::sin(2.0 * kPi * freqs[k] * t + 0.37 * k);
            left[i] = right[i] = static_cast<float>(s);
        }
    } else if (sig_name == "guitar_pluck") {
        const double notes[2] = {110.0, 146.83};
        for (size_t i = 0; i < n; ++i) {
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
            left[i] = right[i] = static_cast<float>(std::max(-0.95, std::min(0.95, s * attack * 0.55)));
        }
    } else if (sig_name == "transient_decay") {
        const double notes[3] = {146.83, 220.0, 329.63};
        for (size_t i = 0; i < n; ++i) {
            const double t = static_cast<double>(i) / sr;
            const double lt = std::fmod(t, 0.5);
            const double env = (1.0 - std::exp(-140.0 * lt)) * std::exp(-4.5 * lt);
            double s = 0.0;
            for (int k = 0; k < 3; ++k) {
                s += 0.22 * env * (std::sin(2.0 * kPi * notes[k] * lt) + 0.35 * std::sin(2.0 * kPi * 2.0 * notes[k] * lt));
            }
            left[i] = right[i] = static_cast<float>(s);
        }
    } else {
        throw std::runtime_error("Unknown signal: " + sig_name);
    }
}

struct EightBandMetrics {
    std::array<double, 8> band_db{};
    std::array<bool, 8> band_valid{};
};

EightBandMetrics compute_8_band_energies(const StereoBuffer& buf, size_t skip_samples) {
    static constexpr std::array<std::pair<double, double>, 8> kBands = {{
        {40.0, 120.0}, {120.0, 250.0}, {250.0, 500.0}, {500.0, 1000.0},
        {1000.0, 2000.0}, {2000.0, 4000.0}, {4000.0, 8000.0}, {8000.0, 16000.0},
    }};
    EightBandMetrics out;
    const size_t avail = (buf.left.size() > skip_samples) ? (buf.left.size() - skip_samples) : buf.left.size();
    const size_t start = (buf.left.size() > skip_samples) ? skip_samples : 0;
    const size_t n_win = std::min<size_t>(avail, 65536u);
    const size_t n_fft = std::max<size_t>(2048u, pico2vibe_audio::next_pow2(n_win));

    std::vector<std::complex<double>> al(n_fft, {0.0, 0.0}), ar(n_fft, {0.0, 0.0});
    double win_sq = 0.0;
    for (size_t i = 0; i < n_win; ++i) {
        const double w = 0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(i) / static_cast<double>(std::max<size_t>(1, n_win - 1)));
        win_sq += w * w;
        al[i] = {static_cast<double>(buf.left[start + i]) * w, 0.0};
        ar[i] = {static_cast<double>(buf.right[start + i]) * w, 0.0};
    }
    pico2vibe_audio::fft_radix2(al);
    pico2vibe_audio::fft_radix2(ar);

    const double sr = static_cast<double>(buf.sample_rate);
    const double norm = 0.5 * static_cast<double>(n_fft) * std::max(1.0e-12, win_sq);
    std::array<double, 8> psum{};
    for (size_t k = 1; k < n_fft / 2; ++k) {
        const double f = static_cast<double>(k) * sr / static_cast<double>(n_fft);
        const double p = (std::norm(al[k]) + std::norm(ar[k])) * 0.5 / norm;
        for (size_t b = 0; b < 8; ++b) {
            if (f >= kBands[b].first && f < kBands[b].second) {
                psum[b] += p;
            }
        }
    }
    for (size_t b = 0; b < 8; ++b) {
        out.band_valid[b] = (kBands[b].second < 0.49 * sr);
        out.band_db[b] = out.band_valid[b] ? (10.0 * std::log10(std::max(1.0e-15, psum[b]))) : -999.0;
    }
    return out;
}

struct OpticalAndNotchSummary {
    double notch_min_hz = 0.0;
    double notch_max_hz = 0.0;
    double notch_geom_hz = 0.0;
    double notch_excursion_oct = 0.0;
    double r1_min_ohms = 0.0;
    double r1_max_ohms = 0.0;
    double b_min = 0.0;
    double b_max = 0.0;
    double b_excursion = 0.0;
    double rise_fall_asym = 0.0;
};

OpticalAndNotchSummary measure_optical_and_notches(const GroupSpec& grp,
                                                   float sr_hz,
                                                   VibeQualityMode qm,
                                                   const OpticalCalibration* cal_override) {
    using namespace pico2vibe_analysis;
    std::array<float, PERIOD> ol{}, orr{};
    Vibe v(ol.data(), orr.data());
    v.prepare(sr_hz);
    if (grp.factory_preset_for_studio >= 0) {
        const auto& f = pico2vibe::kFactoryPresets[grp.factory_preset_for_studio];
        v.set_voicing(f.voicing);
        v.set_param(VibeParamId::Depth, f.depth);
        v.set_param(VibeParamId::Feedback, f.feedback);
        v.set_param(VibeParamId::Mix, f.mix);
        v.set_param(VibeParamId::LfoRateHz, f.rateHz);
        v.set_param(VibeParamId::InputDrive, f.drive);
        v.set_param(VibeParamId::StereoWidth, f.width);
        v.set_param(VibeParamId::ToneTilt, f.tone);
        v.set_param(VibeParamId::NoiseAmount, 0.0f);
        v.set_param(VibeParamId::OutputGain, f.outputGain);
        v.set_param(VibeParamId::SweepMin, f.sweepMin);
        v.set_param(VibeParamId::SweepMax, f.sweepMax);
        v.set_param(VibeParamId::DriftAmount, 0.0f);
        v.set_param(VibeParamId::DriftRateHz, f.driftRateHz);
        v.set_param(VibeParamId::PreHpfHz, f.preHpfHz);
        v.set_param(VibeParamId::SatAsymmetry, f.satAsymmetry);
        v.set_param(VibeParamId::SatOutTrim, f.satOutTrim);
        v.set_param(VibeParamId::LampLag, f.lampLag);
    } else {
        v.set_voicing(VibeVoicing::ClassicChorus);
        v.mode_chorus = grp.chorus;
        v.set_param(VibeParamId::LfoRateHz, grp.rate_hz);
        v.set_param(VibeParamId::Depth, grp.depth);
        v.set_param(VibeParamId::Feedback, grp.feedback);
        v.set_param(VibeParamId::Mix, grp.mix);
        v.set_param(VibeParamId::InputDrive, grp.input_drive);
        v.set_param(VibeParamId::SweepMin, grp.sweep_min);
        v.set_param(VibeParamId::SweepMax, grp.sweep_max);
        v.set_param(VibeParamId::LampLag, grp.lamp_lag);
        v.set_param(VibeParamId::DriftAmount, 0.0f);
    }
    v.set_quality_mode(qm);
    if (cal_override != nullptr) {
        v.set_optical_calibration(*cal_override);
    }
    v.reseed(1u);
    v.snap_smoothed_params();

    const float rate = v.get_param(VibeParamId::LfoRateHz);
    const auto sched = run_sample_aware_cycle_schedule(v, rate, sr_hz, 192);
    OpticalAndNotchSummary s;
    if (sched.samples.empty()) return s;

    s.r1_min_ohms = 1e12;
    s.r1_max_ohms = 0.0;
    s.b_min = 1.0;
    s.b_max = 0.0;
    size_t idx_b_min = 0, idx_b_max = 0;
    for (size_t i = 0; i < sched.samples.size(); ++i) {
        const auto& pt = sched.samples[i];
        s.r1_min_ohms = std::min(s.r1_min_ohms, pt.r1_ohms);
        s.r1_max_ohms = std::max(s.r1_max_ohms, pt.r1_ohms);
        if (pt.brightness < s.b_min) { s.b_min = pt.brightness; idx_b_min = i; }
        if (pt.brightness > s.b_max) { s.b_max = pt.brightness; idx_b_max = i; }
    }
    s.b_excursion = s.b_max - s.b_min;

    const size_t n_pts = sched.samples.size();
    const size_t rise_steps = (idx_b_max + n_pts - idx_b_min) % n_pts;
    const size_t fall_steps = n_pts - rise_steps;
    s.rise_fall_asym = (rise_steps > 0) ? (static_cast<double>(fall_steps) / static_cast<double>(rise_steps)) : 1.0;

    // Track primary upper notch in EffectiveNetwork domain
    const int n_bins = 480;
    std::vector<double> freqs(n_bins);
    for (int b = 0; b < n_bins; ++b) {
        freqs[b] = 20.0 * std::pow(18000.0 / 20.0, static_cast<double>(b) / (n_bins - 1));
    }
    NotchBranchTracker tracker(0.50, 8);
    const auto& vp = v.analysis_vibe_params();
    const double hpf_hz = std::max<double>(vp.tuning.pre_hpf_hz_min, std::min<double>(vp.tuning.pre_hpf_hz_max, vp.user.pre_hpf_hz));
    const double hp_a = std::exp(-2.0 * kPi * hpf_hz / sr_hz);
    const double mix = vp.user.mix;
    const double mix_w = v.mode_chorus ? (std::sqrt(mix)) : 1.0;
    const double dry_w = v.mode_chorus ? (std::sqrt(1.0 - mix)) : 0.0;
    const double norm_m = std::sqrt(std::max(0.20, dry_w * dry_w + mix_w * mix_w));

    for (size_t i = 0; i < n_pts; ++i) {
        const auto& pt = sched.samples[i];
        std::vector<double> mag_db(n_bins);
        for (int b = 0; b < n_bins; ++b) {
            const std::complex<double> z1 = std::polar(1.0, -2.0 * kPi * freqs[b] / sr_hz);
            std::complex<double> h_gb(1.0, 0.0);
            for (int c = 0; c < 4; ++c) {
                h_gb *= (static_cast<double>(pt.effective[c].b0) + static_cast<double>(pt.effective[c].b1) * z1) /
                        (1.0 + static_cast<double>(pt.effective[c].a1) * z1);
            }
            const std::complex<double> h_hp = hp_a * (1.0 - z1) / (1.0 - hp_a * z1);
            const std::complex<double> h_tot = (dry_w + mix_w * h_hp * h_gb) / norm_m;
            mag_db[b] = 20.0 * std::log10(std::max(1.0e-12, std::abs(h_tot)));
        }
        tracker.push_frame(static_cast<int>(i), pt.phase / rate, pt.phase,
                           detect_spectrum_minima(freqs, mag_db), sr_hz, rate);
    }
    const auto branches = tracker.summarize(12, 1.0 / rate);
    for (const auto& br : branches) {
        if (br.geom_mean_hz > 100.0 && br.obs_count >= 24) {
            if (s.notch_geom_hz == 0.0 || br.excursion_oct > s.notch_excursion_oct) {
                s.notch_min_hz = br.min_hz;
                s.notch_max_hz = br.max_hz;
                s.notch_geom_hz = br.geom_mean_hz;
                s.notch_excursion_oct = br.excursion_oct;
            }
        }
    }
    return s;
}

std::ofstream open_checked_ofstream(const fs::path& path) {
    std::ofstream out(path);
    if (!out.is_open()) {
        throw std::runtime_error("Cannot open output file: " + path.string());
    }
    return out;
}

void close_checked_ofstream(std::ofstream& out, const fs::path& path) {
    out.flush();
    out.close();
    if (!out) {
        throw std::runtime_error("Failed writing/closing output file: " + path.string());
    }
}

void write_production_calibration_files(const fs::path& dir) {
    fs::create_directories(dir);
    const auto c = pico2vibe::make_production_optical_calibration();
    const auto c_nom = OpticalModel::make_nominal(c);
    const std::string fp_var = pico2vibe_cal::optical_calibration_fingerprint(c);
    const std::string fp_nom = pico2vibe_cal::optical_calibration_fingerprint(c_nom);

    {
        const fs::path json_path = dir / "production-calibration.json";
        std::ofstream out = open_checked_ofstream(json_path);
        out << std::setprecision(9);
        out << "{\n"
            << "  \"product\": \"LumniVibe\",\n"
            << "  \"target_release\": \"Beta 1\",\n"
            << "  \"dsp_revision\": \"" << pico2vibe::kProductionDspRevision << "\",\n"
            << "  \"freeze_identifier\": \"" << pico2vibe::kProductionDspFreezeId << "\",\n"
            << "  \"dsp_status\": \"FROZEN\",\n"
            << "  \"processing_variant\": \"Studio\",\n"
            << "  \"optical_topology\": \"StudioStereo\",\n"
            << "  \"optical_mode\": \"ReferenceOptical\",\n"
            << "  \"calibration_id\": \"" << pico2vibe::kProductionOpticalCalibrationId << "\",\n"
            << "  \"calibration_name\": \"" << pico2vibe::kProductionOpticalCalibrationName << "\",\n"
            << "  \"model_version\": \"" << pico2vibe::kProductionOpticalModelVersion << "\",\n"
            << "  \"fingerprint_varied\": \"" << fp_var << "\",\n"
            << "  \"fingerprint_nominal\": \"" << fp_nom << "\",\n"
            << "  \"default_seed\": " << pico2vibe::kProductionOpticalDefaultSeed << ",\n"
            << "  \"source_milestone\": \"M5.1\",\n"
            << "  \"source_commit\": \"78d7594\",\n"
            << "  \"parameters\": {\n"
            << "    \"lampAttack\": " << c.lampAttack << ",\n"
            << "    \"lampRelease\": " << c.lampRelease << ",\n"
            << "    \"lampGamma\": " << c.lampGamma << ",\n"
            << "    \"lampBias\": " << c.lampBias << ",\n"
            << "    \"intensityBias\": " << c.intensityBias << ",\n"
            << "    \"lampDrive\": " << c.lampDrive << ",\n"
            << "    \"ldrAttack\": " << c.ldrAttack << ",\n"
            << "    \"ldrRelease\": " << c.ldrRelease << ",\n"
            << "    \"ldrCurve\": " << c.ldrCurve << ",\n"
            << "    \"regionPower\": " << c.regionPower << ",\n"
            << "    \"tolerance\": " << c.tolerance << "\n"
            << "  },\n"
            << "  \"cells\": [\n";
        for (int k = 0; k < 4; ++k) {
            out << "    {\"cell\": " << (k + 1)
                << ", \"mean_ohms\": " << c.cells[k].measuredMeanResistance
                << ", \"min_ohms\": " << c.cells[k].measuredMinResistance
                << ", \"max_ohms\": " << c.cells[k].measuredMaxResistance
                << ", \"sensitivity\": " << c.cells[k].sensitivity
                << ", \"responseScale\": " << c.cells[k].responseScale << "}"
                << (k < 3 ? "," : "") << "\n";
        }
        out << "  ]\n}\n";
        close_checked_ofstream(out, json_path);
    }

    {
        const fs::path fp_path = dir / "production-fingerprint.txt";
        std::ofstream out = open_checked_ofstream(fp_path);
        out << std::setprecision(9);
        out << "Product: LumniVibe Beta 1\n"
            << "DSP Revision: " << pico2vibe::kProductionDspRevision << "\n"
            << "Production Optical Calibration: " << pico2vibe::kProductionOpticalCalibrationName
            << " (" << pico2vibe::kProductionOpticalCalibrationId << ")\n"
            << "Freeze Identifier: " << pico2vibe::kProductionDspFreezeId << "\n"
            << "Model Version: " << pico2vibe::kProductionOpticalModelVersion << "\n"
            << "Processing Variant: Studio (StudioStereo, ReferenceOptical)\n"
            << "Default Seed: " << pico2vibe::kProductionOpticalDefaultSeed << "\n"
            << "Fingerprint (varied, tol=0.012): " << fp_var << "\n"
            << "Fingerprint (nominal, tol=0.0):  " << fp_nom << "\n"
            << "lampAttack=" << c.lampAttack << "\n"
            << "lampRelease=" << c.lampRelease << "\n"
            << "lampGamma=" << c.lampGamma << "\n"
            << "lampBias=" << c.lampBias << "\n"
            << "intensityBias=" << c.intensityBias << "\n"
            << "lampDrive=" << c.lampDrive << "\n"
            << "ldrAttack=" << c.ldrAttack << "\n"
            << "ldrRelease=" << c.ldrRelease << "\n"
            << "ldrCurve=" << c.ldrCurve << "\n"
            << "regionPower=" << c.regionPower << "\n"
            << "tolerance=" << c.tolerance << "\n";
        close_checked_ofstream(out, fp_path);
    }
}

}  // namespace

int main() {
    try {
        const fs::path out_dir = "docs/regression/m5-2";
        write_production_calibration_files(out_dir);

        const auto cal_b_refit_exp = pico2vibe_cal::make_cand_b_refit_calibration();

        // 1. Three-way spectral & musical comparison (studio_m41 vs studio_b_refit_exp vs studio_m52_prod)
        {
            const fs::path scsv_path = out_dir / "spectral-comparison.csv";
            std::ofstream scsv = open_checked_ofstream(scsv_path);
            scsv << std::setprecision(7);
            scsv << "group,signal,sample_rate_hz,condition,calibration_id,fingerprint,"
                 << "rms,peak,peak_dbfs,crest_db,dc_offset,lufs,stereo_corr,mono_fold_db,clipping_count,am_depth,centroid_hz,"
                 << "band_40_120_db,band_120_250_db,band_250_500_db,band_500_1000_db,"
                 << "band_1000_2000_db,band_2000_4000_db,band_4000_8000_db,band_8000_16000_db,"
                 << "notch_min_hz,notch_max_hz,notch_geom_hz,notch_excursion_oct,"
                 << "optical_r1_min_ohms,optical_r1_max_ohms,optical_b_min,optical_b_max,optical_b_excursion,optical_rise_fall_asym\n";

            struct SpecCase { std::string grp; std::string sig; uint32_t sr; double sec; };
            std::vector<SpecCase> cases;
            for (const auto& grp : control_groups()) {
                for (const char* sig : {"pink_noise", "multitone", "guitar_pluck"}) {
                    cases.push_back({grp.name, sig, 44100u, 3.0});
                }
            }
            cases.push_back({"classic_pulse", "pink_noise", 48000u, 3.0});
            cases.push_back({"classic_pulse", "pink_noise", 96000u, 3.0});
            cases.push_back({"slow_deep", "pink_noise", 48000u, 3.0});
            cases.push_back({"fast_rotary", "pink_noise", 48000u, 3.0});

            for (const auto& sc : cases) {
                const auto& grp = *std::find_if(control_groups().begin(), control_groups().end(),
                    [&](const GroupSpec& g) { return g.name == sc.grp; });
                const VibeVoicing v_id = (grp.factory_preset_for_studio >= 0)
                    ? pico2vibe::kFactoryPresets[grp.factory_preset_for_studio].voicing
                    : VibeVoicing::ClassicChorus;
                const OpticalCalibration cal_m41 = make_true_m41_calibration_for_voicing(v_id);

                struct CondItem { std::string name; std::string cid; const OpticalCalibration* cal; };
                const std::array<CondItem, 3> conds = {{
                    {"studio_m41", "cand_a_m41_voicing", &cal_m41},
                    {"studio_b_refit_exp", "cand_b_refit", &cal_b_refit_exp},
                    {"studio_m52_prod", "cand_b_refit", nullptr},
                }};

                for (const auto& cond : conds) {
                    StereoBuffer buf;
                    buf.sample_rate = sc.sr;
                    buf.source_channels = 2;
                    generate_signal(sc.sig, sc.sr, sc.sec, buf.left, buf.right);
                    DesktopUnivibeProcessor proc(build_group_params(grp, static_cast<float>(sc.sr),
                                                                    UnivibeParams::QualityMode::high, cond.cal));
                    const std::string fp = pico2vibe_cal::optical_calibration_fingerprint(proc.effective_calibration());
                    proc.process_in_place(buf.left, buf.right);

                    const auto bm = pico2vibe_audio::analyze_basic_audio(buf, nullptr, false);
                    const auto ld = pico2vibe_audio::measure_bs1770_loudness(buf);
                    const auto bands = compute_8_band_energies(buf, sc.sr / 4u);
                    const auto opt = measure_optical_and_notches(grp, static_cast<float>(sc.sr),
                                                                 VibeQualityMode::High, cond.cal);
                    const double peak_dbfs = 20.0 * std::log10(std::max(1.0e-12, bm.peak));

                    scsv << sc.grp << ',' << sc.sig << ',' << sc.sr << ',' << cond.name << ','
                         << cond.cid << ',' << fp << ','
                         << bm.rms << ',' << bm.peak << ',' << peak_dbfs << ',' << bm.crest_db << ','
                         << bm.dc_offset << ',' << ld.lufs << ',' << bm.stereo_corr << ','
                         << bm.mono_fold_db << ',' << ld.clipping_count << ',' << bm.am_depth << ',' << bm.centroid_hz;
                    for (size_t b = 0; b < 8; ++b) {
                        scsv << ',' << (bands.band_valid[b] ? std::to_string(bands.band_db[b]) : "NA");
                    }
                    scsv << ',' << opt.notch_min_hz << ',' << opt.notch_max_hz << ',' << opt.notch_geom_hz
                         << ',' << opt.notch_excursion_oct << ',' << opt.r1_min_ohms << ',' << opt.r1_max_ohms
                         << ',' << opt.b_min << ',' << opt.b_max << ',' << opt.b_excursion << ',' << opt.rise_fall_asym << '\n';
                }
            }
            close_checked_ofstream(scsv, scsv_path);
        }

        // 2. Factory presets validation (all 12 presets x {44100, 48000} x {Standard, High})
        {
            const fs::path pcsv_path = out_dir / "preset-validation.csv";
            std::ofstream pcsv = open_checked_ofstream(pcsv_path);
            pcsv << std::setprecision(7);
            pcsv << "preset_index,preset_name,voicing,sample_rate_hz,quality,"
                 << "m41_rms,m52_rms,rms_diff_db,m41_lufs,m52_lufs,lufs_diff,"
                 << "m41_peak,m52_peak,m41_dc,m52_dc,m41_corr,m52_corr,m41_mono_fold_db,m52_mono_fold_db,"
                 << "m41_centroid_hz,m52_centroid_hz,m52_clipping_count,m52_vs_exp_max_abs_err\n";

            for (int pi = 0; pi < static_cast<int>(std::size(pico2vibe::kFactoryPresets)); ++pi) {
                const auto& f = pico2vibe::kFactoryPresets[pi];
                const OpticalCalibration cal_m41 = make_true_m41_calibration_for_voicing(f.voicing);
                for (uint32_t sr : {44100u, 48000u}) {
                    for (auto qm : {UnivibeParams::QualityMode::standard, UnivibeParams::QualityMode::high}) {
                        const std::string qstr = (qm == UnivibeParams::QualityMode::high) ? "high" : "standard";
                        StereoBuffer b_m41, b_exp, b_prod;
                        b_m41.sample_rate = b_exp.sample_rate = b_prod.sample_rate = sr;
                        b_m41.source_channels = b_exp.source_channels = b_prod.source_channels = 2;
                        generate_signal("guitar_pluck", sr, 3.0, b_m41.left, b_m41.right);
                        b_exp.left = b_prod.left = b_m41.left;
                        b_exp.right = b_prod.right = b_m41.right;

                        auto mk = [&](const OpticalCalibration* c) {
                            UnivibeParams p;
                            p.factory_preset = pi;
                            p.sample_rate_hz = static_cast<float>(sr);
                            p.quality_mode = qm;
                            p.output_conditioning = true;
                            p.seed = 1u;
                            if (c != nullptr) {
                                p.has_optical_calibration = true;
                                p.optical_calibration = *c;
                            }
                            return p;
                        };
                        DesktopUnivibeProcessor p_m41(mk(&cal_m41));
                        DesktopUnivibeProcessor p_exp(mk(&cal_b_refit_exp));
                        DesktopUnivibeProcessor p_prod(mk(nullptr));
                        p_m41.process_in_place(b_m41.left, b_m41.right);
                        p_exp.process_in_place(b_exp.left, b_exp.right);
                        p_prod.process_in_place(b_prod.left, b_prod.right);

                        double max_err = 0.0;
                        for (size_t i = 0; i < b_prod.left.size(); ++i) {
                            max_err = std::max(max_err, static_cast<double>(std::abs(b_prod.left[i] - b_exp.left[i])));
                            max_err = std::max(max_err, static_cast<double>(std::abs(b_prod.right[i] - b_exp.right[i])));
                        }
                        if (max_err != 0.0) {
                            throw std::runtime_error("Preset parity mismatch on " + std::string(f.name));
                        }

                        const auto bm41 = pico2vibe_audio::analyze_basic_audio(b_m41, nullptr, false);
                        const auto bm52 = pico2vibe_audio::analyze_basic_audio(b_prod, nullptr, false);
                        const auto l41 = pico2vibe_audio::measure_bs1770_loudness(b_m41);
                        const auto l52 = pico2vibe_audio::measure_bs1770_loudness(b_prod);
                        const double rms_diff_db = 20.0 * std::log10((bm52.rms + 1e-12) / (bm41.rms + 1e-12));

                        pcsv << pi << ",\"" << f.name << "\"," << static_cast<int>(f.voicing) << ','
                             << sr << ',' << qstr << ','
                             << bm41.rms << ',' << bm52.rms << ',' << rms_diff_db << ','
                             << l41.lufs << ',' << l52.lufs << ',' << (l52.lufs - l41.lufs) << ','
                             << bm41.peak << ',' << bm52.peak << ','
                             << bm41.dc_offset << ',' << bm52.dc_offset << ','
                             << bm41.stereo_corr << ',' << bm52.stereo_corr << ','
                             << bm41.mono_fold_db << ',' << bm52.mono_fold_db << ','
                             << bm41.centroid_hz << ',' << bm52.centroid_hz << ','
                             << l52.clipping_count << ',' << max_err << '\n';
                    }
                }
            }
            close_checked_ofstream(pcsv, pcsv_path);
        }

        // 3. Golden Reference Manifest (golden-reference-manifest.json)
        {
            const fs::path gout_path = out_dir / "golden-reference-manifest.json";
            std::ofstream gout = open_checked_ofstream(gout_path);
            gout << std::setprecision(9);
            const auto c = pico2vibe::make_production_optical_calibration();
            gout << "{\n"
                 << "  \"schema_version\": \"lumnivibe.beta1.golden_reference.v1\",\n"
                 << "  \"freeze_identifier\": \"" << pico2vibe::kProductionDspFreezeId << "\",\n"
                 << "  \"dsp_revision\": \"" << pico2vibe::kProductionDspRevision << "\",\n"
                 << "  \"calibration_id\": \"" << pico2vibe::kProductionOpticalCalibrationId << "\",\n"
                 << "  \"calibration_name\": \"" << pico2vibe::kProductionOpticalCalibrationName << "\",\n"
                 << "  \"model_version\": \"" << pico2vibe::kProductionOpticalModelVersion << "\",\n"
                 << "  \"fingerprint_varied\": \"" << pico2vibe::kProductionOpticalFingerprintVariedHex << "\",\n"
                 << "  \"fingerprint_nominal\": \"" << pico2vibe::kProductionOpticalFingerprintNominalHex << "\",\n"
                 << "  \"source_origin_revision\": \"78d7594\",\n"
                 << "  \"default_seed\": " << pico2vibe::kProductionOpticalDefaultSeed << ",\n"
                 << "  \"block_size_frames\": " << PERIOD << ",\n"
                 << "  \"tolerances\": {\"rms_abs\": 1e-4, \"peak_abs\": 1e-4, \"dc_abs\": 1e-4, \"stereo_corr_abs\": 5e-4, \"lufs_abs\": 0.05},\n"
                 << "  \"cases\": [\n";

            struct GoldenCase { std::string id; std::string grp; std::string sig; uint32_t sr; UnivibeParams::QualityMode qm; };
            const std::vector<GoldenCase> gcases = {
                {"classic_pulse_44k_sine", "classic_pulse", "sine_440hz", 44100u, UnivibeParams::QualityMode::high},
                {"classic_pulse_44k_multitone", "classic_pulse", "multitone", 44100u, UnivibeParams::QualityMode::high},
                {"classic_pulse_44k_noise", "classic_pulse", "broadband_noise", 44100u, UnivibeParams::QualityMode::high},
                {"slow_deep_44k_multitone", "slow_deep", "multitone", 44100u, UnivibeParams::QualityMode::high},
                {"medium_pulse_44k_multitone", "medium_pulse", "multitone", 44100u, UnivibeParams::QualityMode::high},
                {"fast_rotary_44k_multitone", "fast_rotary", "multitone", 44100u, UnivibeParams::QualityMode::high},
                {"vibrato_44k_sine", "vibrato", "sine_440hz", 44100u, UnivibeParams::QualityMode::high},
                {"clean_shallow_44k_multitone", "clean_shallow", "multitone", 44100u, UnivibeParams::QualityMode::high},
                {"classic_pulse_48k_std_decay", "classic_pulse", "transient_decay", 48000u, UnivibeParams::QualityMode::standard},
                {"classic_pulse_48k_eco_decay", "classic_pulse", "transient_decay", 48000u, UnivibeParams::QualityMode::eco},
                {"classic_pulse_88k_sine", "classic_pulse", "sine_440hz", 88200u, UnivibeParams::QualityMode::high},
                {"classic_pulse_96k_multitone", "classic_pulse", "multitone", 96000u, UnivibeParams::QualityMode::high},
                {"classic_pulse_176k_sine", "classic_pulse", "sine_440hz", 176400u, UnivibeParams::QualityMode::high},
                {"classic_pulse_192k_multitone", "classic_pulse", "multitone", 192000u, UnivibeParams::QualityMode::high},
            };

            for (size_t i = 0; i < gcases.size(); ++i) {
                const auto& gc = gcases[i];
                const auto& grp = *std::find_if(control_groups().begin(), control_groups().end(),
                    [&](const GroupSpec& g) { return g.name == gc.grp; });
                const std::string qstr = (gc.qm == UnivibeParams::QualityMode::eco) ? "eco"
                    : (gc.qm == UnivibeParams::QualityMode::standard ? "standard" : "high");
                StereoBuffer buf;
                buf.sample_rate = gc.sr;
                buf.source_channels = 2;
                generate_signal(gc.sig, gc.sr, 1.0, buf.left, buf.right);
                DesktopUnivibeProcessor proc(build_group_params(grp, static_cast<float>(gc.sr), gc.qm, nullptr));
                proc.process_in_place(buf.left, buf.right);
                const auto bm = pico2vibe_audio::analyze_basic_audio(buf, nullptr, true);
                const auto ld = pico2vibe_audio::measure_bs1770_loudness(buf);
                const size_t n = buf.left.size();

                gout << "    {\"case_id\": \"" << gc.id << "\", \"group\": \"" << gc.grp << "\", \"signal\": \"" << gc.sig
                     << "\", \"sample_rate_hz\": " << gc.sr << ", \"quality\": \"" << qstr
                     << "\", \"rms\": " << bm.rms << ", \"peak\": " << bm.peak
                     << ", \"dc_offset\": " << bm.dc_offset << ", \"stereo_corr\": " << bm.stereo_corr
                     << ", \"lufs\": " << ld.lufs
                     << ", \"probe_samples_l\": [" << buf.left[0] << ", " << buf.left[n / 4]
                     << ", " << buf.left[n / 2] << ", " << buf.left[(3 * n) / 4] << "]"
                     << ", \"probe_samples_r\": [" << buf.right[0] << ", " << buf.right[n / 4]
                     << ", " << buf.right[n / 2] << ", " << buf.right[(3 * n) / 4] << "]}"
                     << (i + 1 < gcases.size() ? "," : "") << "\n";
            }
            gout << "  ],\n"
                 << "  \"coefficients\": {\"lampAttack\": " << c.lampAttack
                 << ", \"lampRelease\": " << c.lampRelease
                 << ", \"lampGamma\": " << c.lampGamma
                 << ", \"lampBias\": " << c.lampBias
                 << ", \"intensityBias\": " << c.intensityBias
                 << ", \"lampDrive\": " << c.lampDrive
                 << ", \"ldrAttack\": " << c.ldrAttack
                 << ", \"ldrRelease\": " << c.ldrRelease
                 << ", \"ldrCurve\": " << c.ldrCurve
                 << ", \"regionPower\": " << c.regionPower
                 << ", \"tolerance\": " << c.tolerance << "}\n"
                 << "}\n";
            close_checked_ofstream(gout, gout_path);
        }

        std::cout << "[PASS] m5_2_freeze_analyze generated M5.2 regression artifacts in " << out_dir << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "[FAIL] m5_2_freeze_analyze: " << e.what() << '\n';
        return 1;
    }
}
