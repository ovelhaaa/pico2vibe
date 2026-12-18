#include "processor.hpp"
#include "wav_io.hpp"
#include "analysis_profiles.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

uint32_t g_sample_rate = 44100;
constexpr double kPi = 3.14159265358979323846;

struct RunConfig {
    fs::path out_dir = "analysis_out";
    std::vector<std::string> presets{"classic"};
    std::vector<float> sine_levels_db{-24.0f, -18.0f, -12.0f, -6.0f, 0.0f};
    float sweep_seconds = 8.0f;
    float guitar_seconds = 4.0f;
    float sine_seconds = 2.0f;
    float impulse_seconds = 1.0f;
    uint32_t sample_rate_hz = 44100;
    fs::path compare_to;
    UnivibeParams::QualityMode quality_mode = UnivibeParams::QualityMode::standard;
    bool reference_variant = false;
    bool nominal_components = false;
    bool single_lamp_reference = false;
    bool legacy_optical = false;
    bool original_factory_levels = false;
    bool tempo_sync = false;
    float tempo_bpm = 120.0f;
    float tempo_division_beats = 1.0f;
    float noise_amount = 0.0f;
    bool calibration_suite = false;
    bool write_mix_sweep = false;
    bool disable_output_limiter = false, disable_output_headroom = false;
    bool disable_final_conditioning = false, disable_wet_compensation = false, disable_auto_level = false;
};

struct FreqPoint {
    float time_s = 0.0f;
    float freq_hz = 0.0f;
    float gain_db = 0.0f;
};

void usage() {
    std::cout
        << "Uso:\n"
        << "  dsp_validate [opcoes]\n\n"
        << "Opcoes:\n"
        << "  --out-dir <pasta>              Pasta de saida (padrao: analysis_out)\n"
        << "  --preset <nome>                Pode repetir. Presets: classic, subtle, deep, vibrato, vintage, hendrix, trower, gentle, stereo, vintage_vibrato, always_on, slow_sweep, rotary, bass_synth, lo_fi, hifi\n"
        << "                                  Aliases de calibracao: classic_univibe, shin_ei_dark, voodoo_wide, deja_vibe\n"
        << "                                  Plugin bank: factory_0 through factory_11 (seed 1, conditioned output)\n"
        << "  --levels-db <lista>            Ex: -24,-18,-12,-6,0\n"
        << "  --sweep-seconds <seg>          Duracao do sweep (padrao: 8)\n"
        << "  --compare-to <pasta>           Pasta de baseline para gerar diff de summary\n"
        << "  --optical <legacy|reference>    Optical path only; same grey-box/audio DSP\n"
        << "  --topology <reference|studio>    Single physical lamp or production stereo (default studio)\n"
        << "  --variant <studio|reference>     Full Studio production path or physical Reference variant\n"
        << "  --nominal-components             Disable seeded capacitor/LDR tolerances\n"
        << "  --sample-rate <Hz>               Sample rate (default 44100)\n"
        << "  --factory-levels <baseline|current> Frozen M0/M1 or current factory gains\n"
        << "  --quality <eco|standard|high>  Qualidade do DSP (padrao: standard)\n"
        << "  --tempo-sync                   Sincroniza LFO ao BPM/divisao\n"
        << "  --tempo-bpm <30..300>          BPM usado com --tempo-sync\n"
        << "  --tempo-division-beats <0.25..16> Beats por ciclo do LFO\n"
        << "  --noise <0..1>                 Ruido analogico opcional\n"
        << "  --calibration-suite            Roda voicings de referencia e gera calibration_summary.csv\n"
        << "  --mix-sweep                    Mede notch/mono/imagem em varios pontos de mix\n"
        << "  --help\n\n"
        << "  --no-output-limiter --no-output-headroom --no-final-conditioning\n"
        << "  --no-wet-compensation --no-auto-level  Desktop characterization only\n"
        << "Exemplo:\n"
        << "  dsp_validate --out-dir out/new --preset classic --preset deep\n"
        << "               --compare-to out/old\n";
}

UnivibeParams::QualityMode parse_quality(const std::string& name) {
    if (name == "eco") return UnivibeParams::QualityMode::eco;
    if (name == "standard") return UnivibeParams::QualityMode::standard;
    if (name == "high") return UnivibeParams::QualityMode::high;
    throw std::runtime_error("Qualidade invalida: " + name);
}

std::vector<std::string> calibration_presets() {
    return {"classic_univibe", "shin_ei_dark", "deja_vibe", "voodoo_wide", "hifi", "vibrato"};
}

std::vector<float> parse_list(const std::string& csv) {
    std::vector<float> out;
    std::stringstream ss(csv);
    std::string item;
    while (std::getline(ss, item, ',')) {
        if (!item.empty()) out.push_back(std::stof(item));
    }
    if (out.empty()) throw std::runtime_error("Lista vazia em --levels-db");
    return out;
}

UnivibeParams preset_params(const std::string& name) {
    UnivibeParams p;
    if (name.rfind("factory_", 0) == 0) {
        p.factory_preset = std::stoi(name.substr(8));
        p.output_conditioning = true;
    } else if (name == "classic" || name == "classic_univibe") {
        p.preset = UnivibeParams::Preset::classic_chorus;
        p.mode_chorus = true;
        p.rate_hz = 0.85f;
        p.depth = 0.78f;
        p.feedback = 0.34f;
        p.mix = 0.48f;
    } else if (name == "subtle") {
        p.preset = UnivibeParams::Preset::modern_wide;
        p.mode_chorus = true;
        p.rate_hz = 1.20f;
        p.depth = 0.82f;
        p.feedback = 0.30f;
        p.mix = 0.58f;
    } else if (name == "deep") {
        p.preset = UnivibeParams::Preset::deep_throb;
        p.mode_chorus = true;
        p.rate_hz = 0.65f;
        p.depth = 0.95f;
        p.feedback = 0.46f;
        p.mix = 0.55f;
    } else if (name == "vibrato") {
        p.preset = UnivibeParams::Preset::classic_vibrato;
        p.mode_chorus = false;
        p.rate_hz = 1.10f;
        p.depth = 0.72f;
        p.feedback = 0.25f;
        p.mix = 1.0f;
    } else if (name == "shin_ei_dark") {
        p.preset = UnivibeParams::Preset::vintage_univibe_chorus;
        p.mode_chorus = true;
        p.rate_hz = 0.92f;
        p.depth = 0.84f;
        p.feedback = 0.38f;
        p.mix = 0.56f;
        p.input_drive = 1.95f;
        p.output_gain = 0.96f;
        p.pre_hpf_hz = 18.0f;
        p.tone_tilt = -0.26f;
        p.sat_asymmetry = 0.055f;
        p.sat_out_trim = 0.92f;
    } else if (name == "voodoo_wide") {
        p.preset = UnivibeParams::Preset::wide_stereo_dream;
        p.mode_chorus = true;
        p.rate_hz = 0.78f;
        p.depth = 0.72f;
        p.feedback = 0.24f;
        p.mix = 0.62f;
        p.input_drive = 1.55f;
        p.output_gain = 0.95f;
        p.stereo_width = 1.12f;
        p.override_stereo_width = true;
        p.pre_hpf_hz = 20.0f;
        p.tone_tilt = 0.02f;
        p.sat_asymmetry = 0.055f;
        p.sat_out_trim = 0.86f;
    } else if (name == "deja_vibe") {
        p.preset = UnivibeParams::Preset::trower_lead;
        p.mode_chorus = true;
        p.rate_hz = 1.35f;
        p.depth = 0.76f;
        p.feedback = 0.34f;
        p.mix = 0.50f;
        p.input_drive = 1.85f;
        p.output_gain = 0.96f;
        p.pre_hpf_hz = 24.0f;
        p.tone_tilt = -0.10f;
        p.sat_asymmetry = 0.065f;
        p.sat_out_trim = 0.90f;
    } else if (name == "vintage") {
        p.preset = UnivibeParams::Preset::vintage_univibe_chorus;
        p.mode_chorus = true;
        p.rate_hz = 1.25f;
        p.depth = 0.74f;
        p.feedback = 0.30f;
        p.mix = 0.54f;
        p.input_drive = 1.70f;
        p.output_gain = 0.98f;
        p.pre_hpf_hz = 20.0f;
        p.tone_tilt = -0.16f;
        p.sat_asymmetry = 0.045f;
        p.sat_out_trim = 0.94f;
    } else if (name == "hendrix") {
        p.preset = UnivibeParams::Preset::deep_hendrix_swirl;
        p.mode_chorus = true;
        p.rate_hz = 0.95f;
        p.depth = 0.90f;
        p.feedback = 0.48f;
        p.mix = 0.64f;
        p.input_drive = 2.15f;
        p.output_gain = 0.92f;
        p.pre_hpf_hz = 24.0f;
        p.tone_tilt = -0.20f;
        p.sat_asymmetry = 0.075f;
        p.sat_out_trim = 0.88f;
    } else if (name == "trower") {
        p.preset = UnivibeParams::Preset::trower_lead;
        p.mode_chorus = true;
        p.rate_hz = 1.55f;
        p.depth = 0.80f;
        p.feedback = 0.40f;
        p.mix = 0.50f;
        p.input_drive = 2.45f;
        p.output_gain = 0.93f;
        p.pre_hpf_hz = 30.0f;
        p.tone_tilt = -0.08f;
        p.sat_asymmetry = 0.10f;
        p.sat_out_trim = 0.86f;
    } else if (name == "gentle") {
        p.preset = UnivibeParams::Preset::gentle_clean_vibe;
        p.mode_chorus = true;
        p.rate_hz = 0.62f;
        p.depth = 0.46f;
        p.feedback = 0.10f;
        p.mix = 0.32f;
        p.input_drive = 1.05f;
        p.output_gain = 1.0f;
        p.pre_hpf_hz = 18.0f;
        p.tone_tilt = -0.04f;
        p.sat_asymmetry = 0.015f;
        p.sat_out_trim = 1.0f;
    } else if (name == "stereo") {
        p.preset = UnivibeParams::Preset::wide_stereo_dream;
        p.mode_chorus = true;
        p.rate_hz = 0.42f;
        p.depth = 0.66f;
        p.feedback = 0.20f;
        p.mix = 0.60f;
        p.input_drive = 1.35f;
        p.output_gain = 0.96f;
        p.pre_hpf_hz = 18.0f;
        p.tone_tilt = 0.06f;
        p.sat_asymmetry = 0.04f;
        p.sat_out_trim = 0.82f;
    } else if (name == "vintage_vibrato") {
        p.preset = UnivibeParams::Preset::vintage_vibrato;
        p.mode_chorus = false;
        p.rate_hz = 2.20f;
        p.depth = 0.58f;
        p.feedback = 0.18f;
        p.mix = 1.0f;
        p.input_drive = 1.45f;
        p.output_gain = 0.96f;
        p.pre_hpf_hz = 20.0f;
        p.tone_tilt = -0.18f;
        p.sat_asymmetry = 0.04f;
        p.sat_out_trim = 0.82f;
    } else if (name == "always_on") {
        p.preset = UnivibeParams::Preset::shallow_always_on;
        p.mode_chorus = true;
        p.rate_hz = 0.85f;
        p.depth = 0.26f;
        p.feedback = 0.06f;
        p.mix = 0.22f;
        p.input_drive = 0.85f;
        p.output_gain = 1.0f;
        p.pre_hpf_hz = 16.0f;
        p.tone_tilt = 0.0f;
        p.sat_asymmetry = 0.0f;
        p.sat_out_trim = 1.0f;
    } else if (name == "slow_sweep") {
        p.preset = UnivibeParams::Preset::psychedelic_slow_sweep;
        p.mode_chorus = true;
        p.rate_hz = 0.18f;
        p.depth = 0.94f;
        p.feedback = 0.54f;
        p.mix = 0.68f;
        p.input_drive = 1.85f;
        p.output_gain = 0.88f;
        p.pre_hpf_hz = 24.0f;
        p.tone_tilt = -0.22f;
        p.sat_asymmetry = 0.06f;
        p.sat_out_trim = 0.86f;
    } else if (name == "rotary") {
        p.preset = UnivibeParams::Preset::fast_rotary_vibe;
        p.mode_chorus = true;
        p.rate_hz = 5.20f;
        p.depth = 0.48f;
        p.feedback = 0.16f;
        p.mix = 0.44f;
        p.input_drive = 1.55f;
        p.output_gain = 0.97f;
        p.pre_hpf_hz = 26.0f;
        p.tone_tilt = 0.04f;
        p.sat_asymmetry = 0.04f;
        p.sat_out_trim = 0.96f;
    } else if (name == "bass_synth") {
        p.preset = UnivibeParams::Preset::bass_synth_friendly;
        p.mode_chorus = true;
        p.rate_hz = 0.90f;
        p.depth = 0.52f;
        p.feedback = 0.08f;
        p.mix = 0.34f;
        p.input_drive = 1.05f;
        p.output_gain = 0.92f;
        p.pre_hpf_hz = 8.0f;
        p.tone_tilt = -0.06f;
        p.sat_asymmetry = 0.01f;
        p.sat_out_trim = 0.96f;
    } else if (name == "lo_fi") {
        p.preset = UnivibeParams::Preset::lo_fi_lamp_drift;
        p.mode_chorus = true;
        p.rate_hz = 0.70f;
        p.depth = 0.68f;
        p.feedback = 0.26f;
        p.mix = 0.56f;
        p.input_drive = 2.05f;
        p.output_gain = 0.94f;
        p.pre_hpf_hz = 22.0f;
        p.tone_tilt = -0.12f;
        p.sat_asymmetry = 0.13f;
        p.sat_out_trim = 0.90f;
    } else if (name == "hifi") {
        p.preset = UnivibeParams::Preset::modern_hifi_phase_vibe;
        p.mode_chorus = true;
        p.rate_hz = 1.25f;
        p.depth = 0.62f;
        p.feedback = 0.18f;
        p.mix = 0.48f;
        p.input_drive = 0.95f;
        p.output_gain = 1.0f;
        p.pre_hpf_hz = 24.0f;
        p.tone_tilt = 0.12f;
        p.sat_asymmetry = 0.0f;
        p.sat_out_trim = 1.0f;
    } else {
        throw std::runtime_error("Preset desconhecido: " + name);
    }
    return p;
}

float db_to_gain(float db) {
    return std::pow(10.0f, db / 20.0f);
}

StereoBuffer make_buffer(size_t n) {
    StereoBuffer b;
    b.sample_rate = g_sample_rate;
    b.left.assign(n, 0.0f);
    b.right.assign(n, 0.0f);
    return b;
}

StereoBuffer generate_impulse(float seconds) {
    size_t n = static_cast<size_t>(std::max(0.1f, seconds) * static_cast<float>(g_sample_rate));
    StereoBuffer b = make_buffer(n);
    b.left[0] = 1.0f;
    b.right[0] = 1.0f;
    return b;
}

StereoBuffer generate_sine(float freq_hz, float level_db, float seconds) {
    size_t n = static_cast<size_t>(std::max(0.1f, seconds) * static_cast<float>(g_sample_rate));
    StereoBuffer b = make_buffer(n);
    const float amp = db_to_gain(level_db);
    const double w = 2.0 * kPi * static_cast<double>(freq_hz) / static_cast<double>(g_sample_rate);
    for (size_t i = 0; i < n; ++i) {
        float s = amp * static_cast<float>(std::sin(w * static_cast<double>(i)));
        b.left[i] = s;
        b.right[i] = s;
    }
    return b;
}

StereoBuffer generate_log_sweep(float f0, float f1, float seconds) {
    size_t n = static_cast<size_t>(std::max(0.1f, seconds) * static_cast<float>(g_sample_rate));
    StereoBuffer b = make_buffer(n);
    const double T = static_cast<double>(seconds);
    const double ratio = std::log(static_cast<double>(f1) / static_cast<double>(f0));
    const double K = (2.0 * kPi * static_cast<double>(f0) * T) / ratio;

    for (size_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(g_sample_rate);
        const double phase = K * (std::exp((t / T) * ratio) - 1.0);
        float s = 0.8f * static_cast<float>(std::sin(phase));
        b.left[i] = s;
        b.right[i] = s;
    }
    return b;
}

StereoBuffer generate_guitar_like(float seconds) {
    size_t n = static_cast<size_t>(std::max(0.1f, seconds) * static_cast<float>(g_sample_rate));
    StereoBuffer b = make_buffer(n);

    const float f0 = 110.0f;
    for (size_t i = 0; i < n; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(g_sample_rate);
        const float atk = 1.0f - std::exp(-80.0f * t);
        const float dec = std::exp(-3.5f * t);
        const float env = atk * dec;
        const float vibrato = 1.0f + 0.0025f * std::sin(2.0 * kPi * 5.2 * static_cast<double>(t));

        float s = 0.0f;
        for (int h = 1; h <= 8; ++h) {
            const float amp = 0.7f / static_cast<float>(h);
            const float freq = f0 * static_cast<float>(h) * vibrato * (1.0f + 0.0008f * static_cast<float>(h));
            s += amp * std::sin(static_cast<float>(2.0 * kPi) * freq * t);
        }
        s += 0.05f * std::sin(static_cast<float>(2.0 * kPi) * 3421.0f * t) * std::exp(-20.0f * t);
        s *= env;
        s = std::max(-0.95f, std::min(0.95f, s));
        b.left[i] = s;
        b.right[i] = s;
    }
    return b;
}

void process(UnivibeParams p, StereoBuffer& b) {
    DesktopUnivibeProcessor proc(p);
    proc.process_in_place(b.left, b.right);
}

struct StereoImageMetrics {
    float side_to_mid_db = -120.0f;
    float mono_fold_db = -120.0f;
    float lr_correlation = 0.0f;
};

StereoImageMetrics stereo_image_metrics(const StereoBuffer& b) {
    const size_t n = std::min(b.left.size(), b.right.size());
    if (n == 0) return {};

    double l2 = 0.0;
    double r2 = 0.0;
    double lr = 0.0;
    double mid2 = 0.0;
    double side2 = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double l = static_cast<double>(b.left[i]);
        const double r = static_cast<double>(b.right[i]);
        const double mid = 0.5 * (l + r);
        const double side = 0.5 * (l - r);
        l2 += l * l;
        r2 += r * r;
        lr += l * r;
        mid2 += mid * mid;
        side2 += side * side;
    }

    const double inv_n = 1.0 / static_cast<double>(n);
    const double mid_rms = std::sqrt(mid2 * inv_n);
    const double side_rms = std::sqrt(side2 * inv_n);
    const double stereo_rms = std::sqrt(0.5 * (l2 + r2) * inv_n);

    StereoImageMetrics m;
    m.side_to_mid_db = static_cast<float>(20.0 * std::log10((side_rms + 1.0e-12) / (mid_rms + 1.0e-12)));
    m.mono_fold_db = static_cast<float>(20.0 * std::log10((mid_rms + 1.0e-12) / (stereo_rms + 1.0e-12)));
    m.lr_correlation = static_cast<float>(lr / std::sqrt(std::max(1.0e-24, l2 * r2)));
    return m;
}

float rms_window(const std::vector<float>& x, int center, int radius) {
    if (x.empty()) return 0.0f;
    int start = std::max(0, center - radius);
    int end = std::min(static_cast<int>(x.size()), center + radius + 1);
    if (start >= end) return 0.0f;
    double acc = 0.0;
    for (int i = start; i < end; ++i) {
        double v = static_cast<double>(x[static_cast<size_t>(i)]);
        acc += v * v;
    }
    return static_cast<float>(std::sqrt(acc / static_cast<double>(end - start)));
}

float goertzel_mag(const std::vector<float>& x, float freq_hz) {
    const int N = static_cast<int>(x.size());
    if (N <= 0) return 0.0f;
    const float kf = 0.5f + (static_cast<float>(N) * freq_hz / static_cast<float>(g_sample_rate));
    const int k = static_cast<int>(kf);
    const float omega = 2.0f * static_cast<float>(kPi) * static_cast<float>(k) / static_cast<float>(N);
    const float coeff = 2.0f * std::cos(omega);

    float q0 = 0.0f, q1 = 0.0f, q2 = 0.0f;
    for (float s : x) {
        q0 = coeff * q1 - q2 + s;
        q2 = q1;
        q1 = q0;
    }
    const float power = q1 * q1 + q2 * q2 - coeff * q1 * q2;
    return std::sqrt(std::max(0.0f, power));
}

float thd_ratio(const std::vector<float>& x, float f0, int harmonics) {
    const float fundamental = goertzel_mag(x, f0);
    if (fundamental <= 1e-9f) return 0.0f;

    double harm_sq = 0.0;
    for (int h = 2; h <= harmonics; ++h) {
        const float f = f0 * static_cast<float>(h);
        if (f >= (g_sample_rate * 0.5f)) break;
        const float m = goertzel_mag(x, f);
        harm_sq += static_cast<double>(m) * static_cast<double>(m);
    }
    return static_cast<float>(std::sqrt(harm_sq) / fundamental);
}

size_t next_pow2(size_t n) {
    size_t p = 1;
    while (p < n) p <<= 1;
    return p;
}

void fft_inplace(std::vector<std::complex<float>>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        while (j & bit) {
            j ^= bit;
            bit >>= 1;
        }
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }

    for (size_t len = 2; len <= n; len <<= 1) {
        const float ang = -2.0f * static_cast<float>(kPi) / static_cast<float>(len);
        std::complex<float> wlen(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<float> w(1.0f, 0.0f);
            for (size_t j = 0; j < len / 2; ++j) {
                std::complex<float> u = a[i + j];
                std::complex<float> v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= wlen;
            }
        }
    }
}

float high_freq_ratio_db(const std::vector<float>& x, float split_hz) {
    const size_t n_win = std::min<size_t>(x.size(), 65536);
    if (n_win < 2) return -120.0f;
    const size_t N = std::max<size_t>(1024, next_pow2(n_win));

    std::vector<std::complex<float>> a(N, {0.0f, 0.0f});
    for (size_t i = 0; i < n_win; ++i) {
        const float w = 0.5f - 0.5f * std::cos(static_cast<float>(2.0 * kPi * static_cast<double>(i) / static_cast<double>(n_win - 1)));
        a[i] = std::complex<float>(x[i] * w, 0.0f);
    }
    fft_inplace(a);

    const size_t split_bin = std::min(N / 2, static_cast<size_t>(std::floor(split_hz * static_cast<float>(N) / static_cast<float>(g_sample_rate))));
    double low = 0.0;
    double high = 0.0;
    for (size_t k = 1; k < N / 2; ++k) {
        const double p = std::norm(a[k]);
        if (k >= split_bin) high += p;
        else low += p;
    }
    const double total = low + high;
    if (total <= 1e-20) return -120.0f;
    return static_cast<float>(10.0 * std::log10(std::max(1e-20, high / total)));
}

std::vector<FreqPoint> frequency_response_from_sweep(const std::vector<float>& in,
                                                     const std::vector<float>& out,
                                                     float sweep_seconds,
                                                     float f0,
                                                     float f1,
                                                     int points = 96) {
    std::vector<FreqPoint> res;
    res.reserve(static_cast<size_t>(points));
    const double ratio = std::log(static_cast<double>(f1) / static_cast<double>(f0));
    const int radius = 1024;

    for (int i = 0; i < points; ++i) {
        const double alpha = (points <= 1) ? 0.0 : static_cast<double>(i) / static_cast<double>(points - 1);
        const float f = f0 * std::pow(f1 / f0, static_cast<float>(alpha));
        const double t = static_cast<double>(sweep_seconds) * (std::log(static_cast<double>(f) / static_cast<double>(f0)) / ratio);
        const int center = static_cast<int>(std::round(t * static_cast<double>(g_sample_rate)));

        const float rin = rms_window(in, center, radius);
        const float rout = rms_window(out, center, radius);
        const float g = 20.0f * std::log10((rout + 1e-8f) / (rin + 1e-8f));
        res.push_back(FreqPoint{static_cast<float>(t), f, g});
    }
    return res;
}

std::vector<FreqPoint> notch_tracking_from_sweep(const std::vector<FreqPoint>& fr) {
    std::vector<FreqPoint> out;
    if (fr.size() < 3) return out;
    for (size_t i = 1; i + 1 < fr.size(); ++i) {
        if (fr[i].gain_db < fr[i - 1].gain_db && fr[i].gain_db < fr[i + 1].gain_db) {
            out.push_back(fr[i]);
        }
    }
    return out;
}

void write_csv_freq(const fs::path& path, const std::vector<FreqPoint>& rows, const std::string& header3) {
    std::ofstream out(path);
    if (!out) throw std::runtime_error("Falha escrevendo CSV: " + path.string());
    out << "time_s,freq_hz," << header3 << "\n";
    out << std::fixed << std::setprecision(6);
    for (const auto& r : rows) {
        out << r.time_s << ',' << r.freq_hz << ',' << r.gain_db << "\n";
    }
}

void write_summary(const fs::path& path, const std::map<std::string, float>& kv) {
    std::ofstream out(path);
    if (!out) throw std::runtime_error("Falha escrevendo CSV: " + path.string());
    out << "metric,value\n";
    out << std::fixed << std::setprecision(6);
    for (const auto& it : kv) out << it.first << ',' << it.second << "\n";
}

std::map<std::string, float> read_summary(const fs::path& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("Falha lendo summary: " + path.string());
    std::map<std::string, float> kv;
    std::string line;
    std::getline(in, line);
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        auto p = line.find(',');
        if (p == std::string::npos) continue;
        kv[line.substr(0, p)] = std::stof(line.substr(p + 1));
    }
    return kv;
}

void write_summary_diff(const fs::path& baseline,
                        const fs::path& candidate,
                        const fs::path& out_path) {
    if (!fs::exists(baseline) || !fs::exists(candidate)) return;
    auto a = read_summary(baseline);
    auto b = read_summary(candidate);

    std::ofstream out(out_path);
    if (!out) throw std::runtime_error("Falha escrevendo diff CSV: " + out_path.string());
    out << "metric,baseline,candidate,delta,delta_pct\n";
    out << std::fixed << std::setprecision(6);

    for (const auto& kv : b) {
        const auto it = a.find(kv.first);
        if (it == a.end()) continue;
        const float base = it->second;
        const float cand = kv.second;
        const float delta = cand - base;
        const float pct = (std::fabs(base) > 1e-9f) ? (100.0f * delta / base) : 0.0f;
        out << kv.first << ',' << base << ',' << cand << ',' << delta << ',' << pct << "\n";
    }
}

struct CalibrationMetrics {
    std::string preset;
    float score = 0.0f;
    float deepest_notch_db = 0.0f;
    float notch_span_oct = 0.0f;
    float notch_count = 0.0f;
    float side_to_mid_db = -120.0f;
    float mono_fold_db = -120.0f;
    float lr_correlation = 0.0f;
    float worst_thd_db = -120.0f;
    float broadband_hf_db = -120.0f;
};

struct CalibrationTarget {
    float deepest_notch_db = -6.0f;
    float side_min_db = -30.0f;
    float side_max_db = -8.0f;
    float mono_fold_min_db = -3.0f;
    float correlation_min = 0.25f;
    float broadband_hf_max_db = -68.0f;
};

float summary_value(const std::map<std::string, float>& summary, const std::string& key, float fallback = 0.0f) {
    const auto it = summary.find(key);
    return (it == summary.end()) ? fallback : it->second;
}

float range_penalty(float v, float lo, float hi) {
    if (v < lo) return lo - v;
    if (v > hi) return v - hi;
    return 0.0f;
}

CalibrationTarget calibration_target(const std::string& preset) {
    const auto spec = pico2vibe_analysis::resolve_analysis_profile(preset);
    return {
        spec.deepest_notch_db,
        spec.side_min_db,
        spec.side_max_db,
        spec.mono_fold_min_db,
        spec.correlation_min,
        spec.broadband_hf_max_db
    };
}

float calibration_score(const CalibrationMetrics& m, const CalibrationTarget& t) {
    const float notch_penalty = std::max(0.0f, m.deepest_notch_db - t.deepest_notch_db);
    const float side_penalty = range_penalty(m.side_to_mid_db, t.side_min_db, t.side_max_db);
    const float mono_penalty = std::max(0.0f, t.mono_fold_min_db - m.mono_fold_db);
    const float corr_penalty = std::max(0.0f, t.correlation_min - m.lr_correlation);
    const float hf_penalty = std::max(0.0f, m.broadband_hf_db - t.broadband_hf_max_db);
    const float score = 100.0f
                        - 5.0f * notch_penalty
                        - 2.0f * side_penalty
                        - 8.0f * mono_penalty
                        - 20.0f * corr_penalty
                        - 0.7f * hf_penalty;
    return std::max(0.0f, std::min(100.0f, score));
}

CalibrationMetrics build_calibration_metrics(const std::string& preset,
                                             const std::map<std::string, float>& summary) {
    CalibrationMetrics m;
    m.preset = preset;
    m.deepest_notch_db = summary_value(summary, "deepest_tracked_notch_db");
    m.notch_span_oct = summary_value(summary, "tracked_notch_span_oct");
    m.notch_count = summary_value(summary, "tracked_notch_count");
    m.side_to_mid_db = summary_value(summary, "guitar_side_to_mid_db", -120.0f);
    m.mono_fold_db = summary_value(summary, "guitar_mono_fold_db", -120.0f);
    m.lr_correlation = summary_value(summary, "guitar_lr_correlation");
    m.worst_thd_db = summary_value(summary, "worst_thd_db", -120.0f);
    m.broadband_hf_db = summary_value(summary, "guitar_broadband_hf_db", -120.0f);
    m.score = calibration_score(m, calibration_target(preset));
    return m;
}

void write_calibration_score(const fs::path& path, const CalibrationMetrics& m) {
    std::ofstream out(path);
    if (!out) throw std::runtime_error("Falha escrevendo CSV: " + path.string());
    out << "metric,value\n";
    out << std::fixed << std::setprecision(6);
    out << "calibration_score," << m.score << "\n";
    out << "deepest_notch_db," << m.deepest_notch_db << "\n";
    out << "tracked_notch_span_oct," << m.notch_span_oct << "\n";
    out << "tracked_notch_count," << m.notch_count << "\n";
    out << "guitar_side_to_mid_db," << m.side_to_mid_db << "\n";
    out << "guitar_mono_fold_db," << m.mono_fold_db << "\n";
    out << "guitar_lr_correlation," << m.lr_correlation << "\n";
    out << "worst_thd_db," << m.worst_thd_db << "\n";
    out << "guitar_broadband_hf_db," << m.broadband_hf_db << "\n";
}

void write_calibration_summary(const fs::path& path, const std::vector<CalibrationMetrics>& rows) {
    std::ofstream out(path);
    if (!out) throw std::runtime_error("Falha escrevendo CSV: " + path.string());
    out << "preset,score,deepest_notch_db,tracked_notch_span_oct,tracked_notch_count,guitar_side_to_mid_db,guitar_mono_fold_db,guitar_lr_correlation,worst_thd_db,guitar_broadband_hf_db\n";
    out << std::fixed << std::setprecision(6);
    for (const auto& m : rows) {
        out << m.preset << ',' << m.score << ',' << m.deepest_notch_db << ',' << m.notch_span_oct << ','
            << m.notch_count << ',' << m.side_to_mid_db << ',' << m.mono_fold_db << ','
            << m.lr_correlation << ',' << m.worst_thd_db << ',' << m.broadband_hf_db << "\n";
    }
}

void write_mix_sweep_report(const fs::path& path,
                            const UnivibeParams& base_params,
                            const RunConfig& cfg) {
    std::ofstream out(path);
    if (!out) throw std::runtime_error("Falha escrevendo CSV: " + path.string());
    out << "mix,deepest_notch_db,tracked_notch_count,sweep_side_to_mid_db,sweep_mono_fold_db,sweep_lr_correlation\n";
    out << std::fixed << std::setprecision(6);

    if (!base_params.mode_chorus) {
        return;
    }

    const float mixes[] = {0.20f, 0.35f, 0.50f, 0.65f, 0.80f};
    const auto sweep_in = generate_log_sweep(20.0f, std::min(12000.0f, 0.49f * cfg.sample_rate_hz), cfg.sweep_seconds);
    for (float mix : mixes) {
        UnivibeParams params = base_params;
        params.mix = mix;
        auto sweep_out = sweep_in;
        process(params, sweep_out);
        const auto fr = frequency_response_from_sweep(sweep_in.left, sweep_out.left, cfg.sweep_seconds, 20.0f, std::min(12000.0f, 0.49f * cfg.sample_rate_hz), 120);
        const auto notch = notch_tracking_from_sweep(fr);
        const auto image = stereo_image_metrics(sweep_out);
        float deepest = 0.0f;
        if (!notch.empty()) {
            deepest = notch[0].gain_db;
            for (const auto& n : notch) deepest = std::min(deepest, n.gain_db);
        }
        out << mix << ',' << deepest << ',' << static_cast<float>(notch.size()) << ','
            << image.side_to_mid_db << ',' << image.mono_fold_db << ',' << image.lr_correlation << "\n";
    }
}

void write_signal_pair(const fs::path& dir,
                       const std::string& base_name,
                       const StereoBuffer& in,
                       const StereoBuffer& out) {
    fs::create_directories(dir);
    write_wav_file_float32((dir / (base_name + "_in.wav")).string(), in);
    write_wav_file_float32((dir / (base_name + "_out.wav")).string(), out);
}

CalibrationMetrics run_preset(const std::string& preset_name, const RunConfig& cfg) {
    UnivibeParams params = preset_params(preset_name);
    params.quality_mode = cfg.quality_mode;
    params.sample_rate_hz = static_cast<float>(cfg.sample_rate_hz);
    params.reference_variant = cfg.reference_variant;
    params.nominal_components = cfg.nominal_components;
    params.single_lamp_reference = cfg.single_lamp_reference;
    params.legacy_optical = cfg.legacy_optical;
    params.original_factory_levels = cfg.original_factory_levels;
    params.disable_output_limiter = cfg.disable_output_limiter;
    params.disable_output_headroom = cfg.disable_output_headroom;
    params.disable_final_conditioning = cfg.disable_final_conditioning;
    params.disable_wet_compensation = cfg.disable_wet_compensation;
    params.disable_auto_level = cfg.disable_auto_level;
    params.tempo_sync = cfg.tempo_sync;
    params.tempo_bpm = cfg.tempo_bpm;
    params.tempo_division_beats = cfg.tempo_division_beats;
    params.noise_amount = cfg.noise_amount;
    const fs::path root = cfg.out_dir / preset_name;
    const fs::path signal_dir = root / "signals";
    const fs::path metric_dir = root / "metrics";
    fs::create_directories(signal_dir);
    fs::create_directories(metric_dir);

    std::map<std::string, float> summary;

    auto impulse_in = generate_impulse(cfg.impulse_seconds);
    auto impulse_out = impulse_in;
    process(params, impulse_out);
    write_signal_pair(signal_dir, "impulse", impulse_in, impulse_out);

    std::ofstream thd_csv(metric_dir / "thd_vs_drive.csv");
    if (!thd_csv) throw std::runtime_error("Falha abrindo thd_vs_drive.csv");
    thd_csv << "sine_level_db,thd_ratio,thd_db,broadband_hf_db\n";
    thd_csv << std::fixed << std::setprecision(6);

    float worst_thd_db = -120.0f;
    for (float level_db : cfg.sine_levels_db) {
        auto sine_in = generate_sine(440.0f, level_db, cfg.sine_seconds);
        auto sine_out = sine_in;
        process(params, sine_out);

        std::ostringstream name;
        name << "sine_" << std::showpos << static_cast<int>(std::round(level_db)) << "dB";
        write_signal_pair(signal_dir, name.str(), sine_in, sine_out);

        const float thd = thd_ratio(sine_out.left, 440.0f, 8);
        const float thd_db = 20.0f * std::log10(thd + 1e-12f);
        const float hf_db = high_freq_ratio_db(sine_out.left, 12000.0f);
        thd_csv << level_db << ',' << thd << ',' << thd_db << ',' << hf_db << "\n";
        worst_thd_db = std::max(worst_thd_db, thd_db);
    }

    auto sweep_in = generate_log_sweep(20.0f, std::min(12000.0f, 0.49f * cfg.sample_rate_hz), cfg.sweep_seconds);
    auto sweep_out = sweep_in;
    process(params, sweep_out);
    write_signal_pair(signal_dir, "log_sweep", sweep_in, sweep_out);

    const auto fr = frequency_response_from_sweep(sweep_in.left, sweep_out.left, cfg.sweep_seconds, 20.0f, std::min(12000.0f, 0.49f * cfg.sample_rate_hz), 120);
    write_csv_freq(metric_dir / "frequency_response.csv", fr, "gain_db");

    const auto notch = notch_tracking_from_sweep(fr);
    write_csv_freq(metric_dir / "notch_tracking.csv", notch, "notch_depth_db");

    auto guitar_in = generate_guitar_like(cfg.guitar_seconds);
    auto guitar_out = guitar_in;
    process(params, guitar_out);
    write_signal_pair(signal_dir, "guitar_like", guitar_in, guitar_out);

    const auto guitar_image = stereo_image_metrics(guitar_out);
    const auto sweep_image = stereo_image_metrics(sweep_out);

    summary["worst_thd_db"] = worst_thd_db;
    summary["guitar_broadband_hf_db"] = high_freq_ratio_db(guitar_out.left, 12000.0f);
    summary["sweep_broadband_hf_db"] = high_freq_ratio_db(sweep_out.left, 12000.0f);
    summary["guitar_side_to_mid_db"] = guitar_image.side_to_mid_db;
    summary["guitar_mono_fold_db"] = guitar_image.mono_fold_db;
    summary["guitar_lr_correlation"] = guitar_image.lr_correlation;
    summary["sweep_side_to_mid_db"] = sweep_image.side_to_mid_db;
    summary["sweep_mono_fold_db"] = sweep_image.mono_fold_db;
    summary["sweep_lr_correlation"] = sweep_image.lr_correlation;

    float notch_min_db = 0.0f;
    float notch_sum_db = 0.0f;
    float notch_low_hz = 0.0f;
    float notch_high_hz = 0.0f;
    if (!notch.empty()) {
        notch_min_db = notch[0].gain_db;
        notch_low_hz = notch[0].freq_hz;
        notch_high_hz = notch[0].freq_hz;
        for (const auto& n : notch) {
            notch_min_db = std::min(notch_min_db, n.gain_db);
            notch_sum_db += n.gain_db;
            notch_low_hz = std::min(notch_low_hz, n.freq_hz);
            notch_high_hz = std::max(notch_high_hz, n.freq_hz);
        }
    }
    const float notch_avg_db = notch.empty() ? 0.0f : notch_sum_db / static_cast<float>(notch.size());
    const float notch_span_oct = (notch_low_hz > 0.0f && notch_high_hz > notch_low_hz)
                                 ? std::log2(notch_high_hz / notch_low_hz)
                                 : 0.0f;
    summary["deepest_tracked_notch_db"] = notch_min_db;
    summary["average_tracked_notch_db"] = notch_avg_db;
    summary["tracked_notch_low_hz"] = notch_low_hz;
    summary["tracked_notch_high_hz"] = notch_high_hz;
    summary["tracked_notch_span_oct"] = notch_span_oct;
    summary["tracked_notch_count"] = static_cast<float>(notch.size());

    const CalibrationMetrics calibration = build_calibration_metrics(preset_name, summary);
    write_summary(metric_dir / "summary.csv", summary);
    write_calibration_score(metric_dir / "calibration_score.csv", calibration);
    {
        auto multi_summary = summary;
        multi_summary["guitar_rms"] = rms_window(guitar_out.left, static_cast<int>(guitar_out.left.size() / 2), static_cast<int>(guitar_out.left.size() / 2));
        bool all_ok = true;
        for (float v : guitar_out.left) if (!std::isfinite(v)) all_ok = false;
        multi_summary["all_finite"] = all_ok ? 1.0f : 0.0f;
        const auto profile_spec = pico2vibe_analysis::resolve_analysis_profile(preset_name);
        pico2vibe_analysis::write_multidimensional_report(
            (metric_dir / "multidimensional_report.csv").string(),
            preset_name,
            profile_spec.profile_name,
            multi_summary,
            cfg.reference_variant ? "reference" : "studio");
    }
    if (cfg.write_mix_sweep) {
        write_mix_sweep_report(metric_dir / "mix_sweep.csv", params, cfg);
    }

    if (!cfg.compare_to.empty()) {
        write_summary_diff(cfg.compare_to / preset_name / "metrics" / "summary.csv",
                           metric_dir / "summary.csv",
                           metric_dir / "summary_vs_baseline.csv");
    }
    return calibration;
}

RunConfig parse_args(int argc, char** argv) {
    RunConfig cfg;
    cfg.presets.clear();

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) throw std::runtime_error("Faltou valor para: " + arg);
            return std::string(argv[++i]);
        };

        if (arg == "--help") {
            usage();
            std::exit(0);
        } else if (arg == "--out-dir") {
            cfg.out_dir = next();
        } else if (arg == "--preset") {
            cfg.presets.push_back(next());
        } else if (arg == "--levels-db") {
            cfg.sine_levels_db = parse_list(next());
        } else if (arg == "--sweep-seconds") {
            cfg.sweep_seconds = std::stof(next());
        } else if (arg == "--compare-to") {
            cfg.compare_to = next();
        } else if (arg == "--topology") {
            auto topology = next();
            if (topology != "reference" && topology != "studio") throw std::runtime_error("Invalid topology");
            cfg.single_lamp_reference = topology == "reference";
        } else if (arg == "--variant") {
            auto var = next();
            if (var != "reference" && var != "studio") throw std::runtime_error("Invalid variant");
            cfg.reference_variant = (var == "reference");
            // Reference forces a single lamp in the core. Keep --topology independent.
        } else if (arg == "--nominal-components") {
            cfg.nominal_components = true;
        } else if (arg == "--sample-rate") {
            const std::string val = next();
            size_t idx = 0;
            const double sr = std::stod(val, &idx);
            if (idx != val.size() || !std::isfinite(sr) || sr < kMinVibeSampleRateHz || sr > kMaxVibeSampleRateHz) {
                throw std::runtime_error("Sample rate invalido: " + val);
            }
            cfg.sample_rate_hz = static_cast<uint32_t>(std::llround(sr));
            g_sample_rate = cfg.sample_rate_hz;
        } else if (arg == "--optical") {
            auto mode = next();
            if (mode != "legacy" && mode != "reference") throw std::runtime_error("Invalid optical mode");
            cfg.legacy_optical = mode == "legacy";
        } else if (arg == "--factory-levels") {
            auto mode = next();
            if (mode != "baseline" && mode != "current") throw std::runtime_error("Invalid factory levels");
            cfg.original_factory_levels = mode == "baseline";
        } else if (arg == "--quality") {
            cfg.quality_mode = parse_quality(next());
        } else if (arg == "--tempo-sync") {
            cfg.tempo_sync = true;
        } else if (arg == "--tempo-bpm") {
            cfg.tempo_bpm = std::stof(next());
        } else if (arg == "--tempo-division-beats") {
            cfg.tempo_division_beats = std::stof(next());
        } else if (arg == "--noise") {
            cfg.noise_amount = std::stof(next());
        } else if (arg == "--calibration-suite") {
            cfg.calibration_suite = true;
            cfg.presets = calibration_presets();
            cfg.write_mix_sweep = true;
        } else if (arg == "--no-output-limiter") {
            cfg.disable_output_limiter = true;
        } else if (arg == "--no-output-headroom") {
            cfg.disable_output_headroom = true;
        } else if (arg == "--no-final-conditioning") {
            cfg.disable_final_conditioning = true;
        } else if (arg == "--no-wet-compensation") {
            cfg.disable_wet_compensation = true;
        } else if (arg == "--no-auto-level") {
            cfg.disable_auto_level = true;
        } else if (arg == "--mix-sweep") {
            cfg.write_mix_sweep = true;
        } else {
            throw std::runtime_error("Argumento desconhecido: " + arg);
        }
    }

    if (cfg.presets.empty()) cfg.presets.push_back("classic");
    return cfg;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        RunConfig cfg = parse_args(argc, argv);
        fs::create_directories(cfg.out_dir);

        std::cout << "Rodando harness offline (sr=" << cfg.sample_rate_hz << ") em: " << cfg.out_dir.string() << "\n";
        if (cfg.calibration_suite) {
            std::cout << "  suite de calibracao: referencias pre-VST\n";
        }
        std::vector<CalibrationMetrics> calibration_rows;
        calibration_rows.reserve(cfg.presets.size());
        for (const auto& p : cfg.presets) {
            std::cout << "  preset: " << p << "\n";
            calibration_rows.push_back(run_preset(p, cfg));
        }
        write_calibration_summary(cfg.out_dir / "calibration_summary.csv", calibration_rows);
        std::cout << "Concluido. Veja WAVs e CSVs em: " << cfg.out_dir.string() << "\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Erro: " << e.what() << "\n";
        return 2;
    }
}
