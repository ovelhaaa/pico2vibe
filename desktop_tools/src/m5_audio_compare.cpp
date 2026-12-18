#include "dsp/vibe_core.hpp"
#include "processor.hpp"
#include "wav_io.hpp"
#include "reference_configs.hpp"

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

constexpr uint32_t kSr = 44100;
constexpr double kPi = 3.14159265358979323846;

StereoBuffer make_buf(double sec) {
    StereoBuffer b;
    b.sample_rate = kSr;
    const size_t n = static_cast<size_t>(std::max(0.1, sec) * kSr);
    b.left.assign(n, 0.0f);
    b.right.assign(n, 0.0f);
    return b;
}

StereoBuffer gen_sine(double f_hz, double amp, double sec) {
    StereoBuffer b = make_buf(sec);
    for (size_t i = 0; i < b.left.size(); ++i) {
        const float s = static_cast<float>(amp * std::sin(2.0 * kPi * f_hz * i / kSr));
        b.left[i] = b.right[i] = s;
    }
    return b;
}

StereoBuffer gen_multitone(double sec) {
    StereoBuffer b = make_buf(sec);
    const double freqs[4] = {110.0, 330.0, 1320.0, 4180.0};
    for (size_t i = 0; i < b.left.size(); ++i) {
        const double t = static_cast<double>(i) / kSr;
        double s = 0.0;
        for (int k = 0; k < 4; ++k) s += 0.16 * std::sin(2.0 * kPi * freqs[k] * t + 0.37 * k);
        b.left[i] = b.right[i] = static_cast<float>(s);
    }
    return b;
}

StereoBuffer gen_imd_twotone(double sec) {
    StereoBuffer b = make_buf(sec);
    for (size_t i = 0; i < b.left.size(); ++i) {
        const double t = static_cast<double>(i) / kSr;
        const float s = static_cast<float>(0.32 * (std::sin(2.0 * kPi * 600.0 * t) + std::sin(2.0 * kPi * 700.0 * t)));
        b.left[i] = b.right[i] = s;
    }
    return b;
}

StereoBuffer gen_log_sweep(double sec) {
    StereoBuffer b = make_buf(sec);
    const double f0 = 20.0, f1 = 12000.0;
    const double ratio = std::log(f1 / f0);
    const double K = 2.0 * kPi * f0 * sec / ratio;
    for (size_t i = 0; i < b.left.size(); ++i) {
        const double t = static_cast<double>(i) / kSr;
        const float s = static_cast<float>(0.6 * std::sin(K * (std::exp((t / sec) * ratio) - 1.0)));
        b.left[i] = b.right[i] = s;
    }
    return b;
}

StereoBuffer gen_impulse(double sec) {
    StereoBuffer b = make_buf(sec);
    b.left[0] = b.right[0] = 0.8f;
    return b;
}

StereoBuffer gen_white_noise(double sec) {
    StereoBuffer b = make_buf(sec);
    uint32_t rng = 0x12345678u;
    for (size_t i = 0; i < b.left.size(); ++i) {
        rng = rng * 1664525u + 1013904223u;
        const float u = static_cast<float>((rng >> 8) & 0x00FFFFFFu) / 16777215.0f * 2.0f - 1.0f;
        b.left[i] = b.right[i] = 0.28f * u;
    }
    return b;
}

StereoBuffer gen_pink_noise(double sec) {
    StereoBuffer b = make_buf(sec);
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

StereoBuffer gen_guitar(double sec) {
    StereoBuffer b = make_buf(sec);
    for (size_t i = 0; i < b.left.size(); ++i) {
        const double t = static_cast<double>(i) / kSr;
        const double local_t = std::fmod(t, 1.5);
        const double env = (1.0 - std::exp(-80.0 * local_t)) * std::exp(-2.8 * local_t);
        const double vib = 1.0 + 0.002 * std::sin(2.0 * kPi * 5.1 * t);
        double s = 0.0;
        for (int h = 1; h <= 8; ++h) {
            s += (0.65 / h) * std::sin(2.0 * kPi * 110.0 * h * vib * local_t);
        }
        b.left[i] = b.right[i] = static_cast<float>(std::max(-0.95, std::min(0.95, s * env * 0.6)));
    }
    return b;
}

StereoBuffer gen_chord(double sec) {
    StereoBuffer b = make_buf(sec);
    const double notes[6] = {82.41, 123.47, 164.81, 207.65, 246.94, 329.63};
    for (size_t i = 0; i < b.left.size(); ++i) {
        const double t = static_cast<double>(i) / kSr;
        double s = 0.0;
        for (int k = 0; k < 6; ++k) {
            const double t0 = std::max(0.0, t - k * 0.015);
            if (t < k * 0.015) continue;
            const double env = (1.0 - std::exp(-60.0 * t0)) * std::exp(-0.9 * t0);
            for (int h = 1; h <= 4; ++h) {
                s += (0.14 / (h * h)) * env * std::sin(2.0 * kPi * notes[k] * h * t0);
            }
        }
        b.left[i] = b.right[i] = static_cast<float>(std::max(-0.95, std::min(0.95, s)));
    }
    return b;
}

StereoBuffer gen_bass(double sec) {
    StereoBuffer b = make_buf(sec);
    for (size_t i = 0; i < b.left.size(); ++i) {
        const double t = static_cast<double>(i) / kSr;
        const double lt = std::fmod(t, 1.0);
        const double env = (1.0 - std::exp(-120.0 * lt)) * std::exp(-2.2 * lt);
        const double s = env * (0.45 * std::sin(2.0 * kPi * 55.0 * lt)
                                + 0.22 * std::sin(2.0 * kPi * 110.0 * lt)
                                + 0.10 * std::sin(2.0 * kPi * 165.0 * lt));
        b.left[i] = b.right[i] = static_cast<float>(s);
    }
    return b;
}

StereoBuffer gen_rhodes(double sec) {
    StereoBuffer b = make_buf(sec);
    const double freqs[3] = {220.0, 277.18, 329.63};
    for (size_t i = 0; i < b.left.size(); ++i) {
        const double t = static_cast<double>(i) / kSr;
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

StereoBuffer gen_pad(double sec) {
    StereoBuffer b = make_buf(sec);
    const double freqs[4] = {110.0, 138.59, 164.81, 246.94};
    for (size_t i = 0; i < b.left.size(); ++i) {
        const double t = static_cast<double>(i) / kSr;
        const double env = (1.0 - std::exp(-2.5 * t)) * std::min(1.0, std::max(0.0, (sec - t) * 4.0));
        double s = 0.0;
        for (int k = 0; k < 4; ++k) {
            s += 0.14 * (std::sin(2.0 * kPi * freqs[k] * t) + 0.5 * std::sin(2.0 * kPi * (freqs[k] * 1.003) * t));
        }
        b.left[i] = b.right[i] = static_cast<float>(s * env);
    }
    return b;
}

bool is_valid_wav_file(const fs::path& p, std::string& reason) {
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

void fft_radix2(std::vector<std::complex<double>>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        while (j & bit) { j ^= bit; bit >>= 1; }
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = -2.0 * kPi / static_cast<double>(len);
        std::complex<double> wlen(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0, 0.0);
            for (size_t j = 0; j < len / 2; ++j) {
                auto u = a[i + j];
                auto v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= wlen;
            }
        }
    }
}

double goertzel_amp(const std::vector<float>& x, double freq_hz) {
    const size_t N = x.size();
    const double omega = 2.0 * kPi * freq_hz / kSr;
    const double coeff = 2.0 * std::cos(omega);
    double q0 = 0, q1 = 0, q2 = 0;
    for (float s : x) {
        q0 = coeff * q1 - q2 + s;
        q2 = q1;
        q1 = q0;
    }
    return std::sqrt(std::max(0.0, q1 * q1 + q2 * q2 - coeff * q1 * q2)) * (2.0 / N);
}

struct AudioSummary {
    double rms = 0, peak = 0, crest_db = 0, dc = 0;
    double centroid_hz = 0, low_db = -120, mid_db = -120, high_db = -120;
    double stereo_corr = 1, mono_fold_db = 0, am_depth = 0;
    double thd_db = -120, imd_db = -120;
    double diff_raw_db = -120, diff_matched_db = -120;
    double match_gain = 1.0;
};

AudioSummary analyze(const StereoBuffer& out, const StereoBuffer& dry, bool compute_thd, bool compute_imd) {
    AudioSummary m;
    const size_t n = out.left.size();
    double l2 = 0, r2 = 0, lr = 0, mid2 = 0, sum = 0;
    double diff_raw2 = 0;
    for (size_t i = 0; i < n; ++i) {
        const double l = out.left[i], r = out.right[i];
        const double mono = 0.5 * (l + r);
        m.peak = std::max(m.peak, std::max(std::abs(l), std::abs(r)));
        l2 += l * l;
        r2 += r * r;
        lr += l * r;
        mid2 += mono * mono;
        sum += mono;
        const double dl = l - dry.left[i], dr = r - dry.right[i];
        diff_raw2 += 0.5 * (dl * dl + dr * dr);
    }
    double dry2 = 0;
    for (size_t i = 0; i < n; ++i) {
        const double dl = dry.left[i], dr = dry.right[i];
        dry2 += 0.5 * (dl * dl + dr * dr);
    }
    const double dry_rms = std::sqrt(dry2 / n);
    m.rms = std::sqrt(0.5 * (l2 + r2) / n);
    m.dc = sum / n;
    m.crest_db = 20.0 * std::log10((m.peak + 1e-12) / (m.rms + 1e-12));
    m.stereo_corr = lr / std::sqrt(std::max(1e-24, l2 * r2));
    m.mono_fold_db = 20.0 * std::log10((std::sqrt(mid2 / n) + 1e-12) / (m.rms + 1e-12));
    m.match_gain = (m.rms > 1e-9 && dry_rms > 1e-9) ? std::max(0.25, std::min(4.0, dry_rms / m.rms)) : 1.0;

    double diff_m2 = 0;
    for (size_t i = 0; i < n; ++i) {
        const double dl = out.left[i] * m.match_gain - dry.left[i];
        const double dr = out.right[i] * m.match_gain - dry.right[i];
        diff_m2 += 0.5 * (dl * dl + dr * dr);
    }
    m.diff_raw_db = 20.0 * std::log10((std::sqrt(diff_raw2 / n) + 1e-12) / (dry_rms + 1e-12));
    m.diff_matched_db = 20.0 * std::log10((std::sqrt(diff_m2 / n) + 1e-12) / (dry_rms + 1e-12));

    // AM depth from 40 Hz block RMS envelope after first 0.5 s
    const size_t env_step = kSr / 40;
    std::vector<double> env_vals;
    for (size_t pos = std::min(n, static_cast<size_t>(kSr / 4)); pos + env_step <= n; pos += env_step) {
        double s2 = 0;
        for (size_t k = 0; k < env_step; ++k) s2 += out.left[pos + k] * out.left[pos + k];
        env_vals.push_back(std::sqrt(s2 / env_step));
    }
    if (!env_vals.empty()) {
        auto [mn, mx] = std::minmax_element(env_vals.begin(), env_vals.end());
        m.am_depth = (*mx + *mn > 1e-9) ? ((*mx - *mn) / (*mx + *mn)) : 0.0;
    }

    // FFT spectral centroid & bands
    size_t Nfft = 1;
    while (Nfft < std::min<size_t>(n, 32768)) Nfft <<= 1;
    if (Nfft >= 1024) {
        std::vector<std::complex<double>> a(Nfft, {0.0, 0.0});
        for (size_t i = 0; i < Nfft; ++i) {
            const double w = 0.5 - 0.5 * std::cos(2.0 * kPi * i / (Nfft - 1));
            a[i] = {out.left[i] * w, 0.0};
        }
        fft_radix2(a);
        double num = 0, den = 0, p_lo = 0, p_mid = 0, p_hi = 0;
        for (size_t k = 1; k < Nfft / 2; ++k) {
            const double f = static_cast<double>(k) * kSr / Nfft;
            const double p = std::norm(a[k]);
            num += f * p;
            den += p;
            if (f < 250.0) p_lo += p;
            else if (f <= 2500.0) p_mid += p;
            else p_hi += p;
        }
        m.centroid_hz = (den > 1e-20) ? (num / den) : 0.0;
        m.low_db = 10.0 * std::log10((p_lo + 1e-20) / (den + 1e-20));
        m.mid_db = 10.0 * std::log10((p_mid + 1e-20) / (den + 1e-20));
        m.high_db = 10.0 * std::log10((p_hi + 1e-20) / (den + 1e-20));
    }

    if (compute_thd) {
        const double f1 = goertzel_amp(out.left, 440.0);
        double hs = 0;
        for (int h = 2; h <= 8; ++h) {
            const double fh = goertzel_amp(out.left, 440.0 * h);
            hs += fh * fh;
        }
        m.thd_db = 20.0 * std::log10((std::sqrt(hs) + 1e-12) / (f1 + 1e-12));
    }
    if (compute_imd) {
        const double f1 = goertzel_amp(out.left, 600.0);
        const double f2 = goertzel_amp(out.left, 700.0);
        const double im1 = goertzel_amp(out.left, 100.0);
        const double im2 = goertzel_amp(out.left, 500.0);
        const double im3 = goertzel_amp(out.left, 800.0);
        const double im4 = goertzel_amp(out.left, 1300.0);
        const double im_rms = std::sqrt(im1 * im1 + im2 * im2 + im3 * im3 + im4 * im4);
        m.imd_db = 20.0 * std::log10((im_rms + 1e-12) / (std::hypot(f1, f2) + 1e-12));
    }
    return m;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        fs::path out_csv = "docs/regression/m5/audio-comparison.csv";
        fs::path wav_dir;
        fs::path user_di_dir;
        bool write_wavs = false;
        OpticalCalibration cand_cal;
        {
            const auto base = make_vibe_preset(VibeVoicing::ClassicChorus);
            cand_cal.lampAttack = base.tuning.lamp_attack_sec * 2.4f;
            cand_cal.lampRelease = base.tuning.lamp_release_sec * 1.75f;
            cand_cal.ldrCurve = 1.2f * std::max(0.5f, std::min(2.0f, base.tuning.ldr_curve / 7.6009f));
        }

        for (int i = 1; i < argc; ++i) {
            std::string arg = argv[i];
            auto next = [&]() -> std::string {
                if (i + 1 >= argc) throw std::runtime_error("Missing value for " + arg);
                return argv[++i];
            };
            if (arg == "--out-csv") out_csv = next();
            else if (arg == "--wav-out-dir") { wav_dir = next(); write_wavs = true; }
            else if (arg == "--user-di-dir") user_di_dir = next();
            else if (arg == "--cand-bias-region") {
                std::istringstream iss(next());
                iss >> cand_cal.lampBias >> cand_cal.intensityBias >> cand_cal.lampDrive >> cand_cal.regionPower;
                cand_cal.lampAttack = 0.024f;
                cand_cal.lampRelease = 0.070f;
            }
        }

        // Validate existing repo chords.wav cleanly (never silently process corrupt files)
        const fs::path chords_path = "desktop_tools/test_audio/chords.wav";
        if (fs::exists(chords_path)) {
            std::string reason;
            if (!is_valid_wav_file(chords_path, reason)) {
                std::cout << "[audio_check] Skipped invalid audio fixture " << chords_path << ": " << reason << '\n';
            }
        }

        struct SignalItem {
            std::string name;
            StereoBuffer buf;
            bool check_thd = false;
            bool check_imd = false;
        };
        std::vector<SignalItem> signals = {
            {"synthetic_sine_440hz", gen_sine(440.0, 0.50, 2.0), true, false},
            {"synthetic_multitone", gen_multitone(2.0), false, false},
            {"synthetic_imd_twotone", gen_imd_twotone(2.0), false, true},
            {"synthetic_log_sweep", gen_log_sweep(4.0), false, false},
            {"synthetic_frozen_impulse", gen_impulse(1.0), false, false},
            {"synthetic_white_noise", gen_white_noise(2.0), false, false},
            {"synthetic_pink_noise", gen_pink_noise(2.0), false, false},
            {"synthetic_guitar", gen_guitar(3.0), false, false},
            {"synthetic_chord", gen_chord(3.0), false, false},
            {"synthetic_bass", gen_bass(3.0), false, false},
            {"synthetic_rhodes", gen_rhodes(3.0), false, false},
            {"synthetic_pad", gen_pad(4.0), false, false},
        };

        if (!user_di_dir.empty() && fs::exists(user_di_dir)) {
            for (const auto& entry : fs::directory_iterator(user_di_dir)) {
                if (entry.is_regular_file() && entry.path().extension() == ".wav") {
                    std::string reason;
                    if (is_valid_wav_file(entry.path(), reason)) {
                        StereoBuffer di = read_wav_file(entry.path().string());
                        signals.push_back({"user_di_" + entry.path().stem().string(), std::move(di), false, false});
                    } else {
                        std::cout << "[audio_check] Skipped invalid user WAV " << entry.path() << ": " << reason << '\n';
                    }
                }
            }
        }

        // Conditions A..E
        UnivibeParams p_studio;
        p_studio.factory_preset = 0; // Classic Uni-Vibe
        p_studio.quality_mode = UnivibeParams::QualityMode::high;
        p_studio.output_conditioning = true;

        UnivibeParams p_ref_m41 = pico2vibe_ref::make_reference_base(true, 0.78f, 0.76f, 0.56f, 0.96f, 1.10f, true);
        p_ref_m41.mix = 0.50f;

        UnivibeParams p_ref_cand = p_ref_m41;
        p_ref_cand.has_optical_calibration = true;
        p_ref_cand.optical_calibration = cand_cal;

        UnivibeParams p_studio_cand = p_studio;
        p_studio_cand.has_optical_calibration = true;
        p_studio_cand.optical_calibration = cand_cal;

        struct Cond { std::string id; UnivibeParams params; bool is_dry; };
        std::vector<Cond> conds = {
            {"A_dry", {}, true},
            {"B_studio_m41", p_studio, false},
            {"C_ref_m41", p_ref_m41, false},
            {"D_ref_cand_b", p_ref_cand, false},
            {"E_studio_cand_b", p_studio_cand, false},
        };

        fs::create_directories(out_csv.parent_path());
        std::ofstream csv(out_csv);
        csv << std::setprecision(6);
        csv << "signal,condition,rms,peak,crest_db,dc_offset,centroid_hz,low_db,mid_db,high_db,stereo_corr,mono_fold_db,am_depth,thd_db,imd_db,diff_rms_raw_db,diff_rms_matched_db,match_gain_used\n";

        for (const auto& sig : signals) {
            for (const auto& cond : conds) {
                StereoBuffer out = sig.buf;
                if (!cond.is_dry) {
                    DesktopUnivibeProcessor proc(cond.params);
                    proc.process_in_place(out.left, out.right);
                }
                const auto m = analyze(out, sig.buf, sig.check_thd, sig.check_imd);
                csv << sig.name << ',' << cond.id << ',' << m.rms << ',' << m.peak << ','
                    << m.crest_db << ',' << m.dc << ',' << m.centroid_hz << ','
                    << m.low_db << ',' << m.mid_db << ',' << m.high_db << ','
                    << m.stereo_corr << ',' << m.mono_fold_db << ',' << m.am_depth << ','
                    << m.thd_db << ',' << m.imd_db << ',' << m.diff_raw_db << ','
                    << m.diff_matched_db << ',' << m.match_gain << '\n';

                if (write_wavs) {
                    const fs::path raw_dir = wav_dir / "raw" / sig.name;
                    const fs::path match_dir = wav_dir / "loudness_matched" / sig.name;
                    fs::create_directories(raw_dir);
                    fs::create_directories(match_dir);
                    write_wav_file_float32((raw_dir / (cond.id + ".wav")).string(), out);
                    StereoBuffer matched = out;
                    for (size_t k = 0; k < matched.left.size(); ++k) {
                        matched.left[k] *= static_cast<float>(m.match_gain);
                        matched.right[k] *= static_cast<float>(m.match_gain);
                    }
                    write_wav_file_float32((match_dir / (cond.id + ".wav")).string(), matched);
                }
            }
        }

        std::cout << "m5_audio_compare complete: " << out_csv << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "m5_audio_compare error: " << e.what() << '\n';
        return 1;
    }
}
