#pragma once

#include "wav_io.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace pico2vibe_audio {

inline constexpr double kPi = 3.14159265358979323846;
inline constexpr uint32_t kMinSampleRateHz = 8000u;
inline constexpr uint32_t kMaxSampleRateHz = 384000u;
inline constexpr std::array<uint32_t, 6> kStandardSampleRatesHz = {
    44100u, 48000u, 88200u, 96000u, 176400u, 192000u
};

inline bool is_supported_sample_rate(uint32_t sample_rate_hz) {
    return sample_rate_hz >= kMinSampleRateHz && sample_rate_hz <= kMaxSampleRateHz;
}

inline size_t next_pow2(size_t n) {
    size_t p = 1;
    while (p < n) {
        p <<= 1;
    }
    return p;
}

inline bool validate_stereo_buffer(const StereoBuffer& buf, std::string& err) {
    if (!is_supported_sample_rate(buf.sample_rate)) {
        std::ostringstream oss;
        oss << "Unsupported sample rate " << buf.sample_rate << " Hz (expected "
            << kMinSampleRateHz << ".." << kMaxSampleRateHz << " Hz)";
        err = oss.str();
        return false;
    }
    if (buf.left.empty() || buf.right.empty()) {
        err = "Empty audio buffer";
        return false;
    }
    if (buf.left.size() != buf.right.size()) {
        std::ostringstream oss;
        oss << "Stereo channel length mismatch (" << buf.left.size()
            << " vs " << buf.right.size() << ")";
        err = oss.str();
        return false;
    }
    for (size_t i = 0; i < buf.left.size(); ++i) {
        if (!std::isfinite(buf.left[i]) || !std::isfinite(buf.right[i])) {
            err = "Non-finite sample detected in audio buffer";
            return false;
        }
    }
    return true;
}

inline void fft_radix2(std::vector<std::complex<double>>& a) {
    const size_t n = a.size();
    if (n <= 1) return;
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
        const double ang = -2.0 * kPi / static_cast<double>(len);
        const std::complex<double> wlen(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0, 0.0);
            for (size_t j = 0; j < len / 2; ++j) {
                const auto u = a[i + j];
                const auto v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= wlen;
            }
        }
    }
}

inline double goertzel_amp(const std::vector<float>& x, double freq_hz, double sample_rate_hz) {
    if (x.empty() || !std::isfinite(freq_hz) || !std::isfinite(sample_rate_hz) ||
        sample_rate_hz <= 0.0 || freq_hz <= 0.0 || freq_hz >= 0.5 * sample_rate_hz) {
        return 0.0;
    }
    const size_t N = x.size();
    const double omega = 2.0 * kPi * freq_hz / sample_rate_hz;
    const double coeff = 2.0 * std::cos(omega);
    double q0 = 0.0, q1 = 0.0, q2 = 0.0;
    for (float s : x) {
        const double sv = std::isfinite(s) ? static_cast<double>(s) : 0.0;
        q0 = coeff * q1 - q2 + sv;
        q2 = q1;
        q1 = q0;
    }
    const double p = std::max(0.0, q1 * q1 + q2 * q2 - coeff * q1 * q2);
    return std::sqrt(p) * (2.0 / static_cast<double>(N));
}

struct BasicAudioMetrics {
    uint32_t sample_rate_hz = 0;
    uint16_t channels = 2;
    size_t sample_count = 0;
    size_t window_samples = 0;
    size_t fft_size = 0;
    bool spectral_valid = false;
    double rms = 0.0;
    double peak = 0.0;
    double crest_db = 0.0;
    double dc_offset = 0.0;
    double centroid_hz = 0.0;
    double low_db = -120.0;
    double mid_db = -120.0;
    double high_db = -120.0;
    double stereo_corr = 1.0;
    double mono_fold_db = 0.0;
    double am_depth = 0.0;
    double diff_raw_db = -120.0;
    double diff_matched_db = -120.0;
    double match_gain = 1.0;
};

inline BasicAudioMetrics analyze_basic_audio(const StereoBuffer& out,
                                             const StereoBuffer* dry = nullptr,
                                             bool rectangular_window = false,
                                             size_t max_fft_window = 32768u) {
    std::string err;
    if (!validate_stereo_buffer(out, err)) {
        throw std::runtime_error("analyze_basic_audio(out): " + err);
    }
    if (dry) {
        if (!validate_stereo_buffer(*dry, err)) {
            throw std::runtime_error("analyze_basic_audio(dry): " + err);
        }
        if (dry->sample_rate != out.sample_rate) {
            throw std::runtime_error("analyze_basic_audio: sample rate mismatch between out and dry");
        }
        if (dry->left.size() != out.left.size()) {
            throw std::runtime_error("analyze_basic_audio: length mismatch between out and dry");
        }
    }

    BasicAudioMetrics m;
    m.sample_rate_hz = out.sample_rate;
    m.channels = out.source_channels;
    m.sample_count = out.left.size();
    const size_t n = out.left.size();
    const double sr = static_cast<double>(out.sample_rate);

    double l2 = 0.0, r2 = 0.0, lr = 0.0, mid2 = 0.0, sum = 0.0;
    double diff_raw2 = 0.0, dry2 = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double l = out.left[i];
        const double r = out.right[i];
        const double mono = 0.5 * (l + r);
        m.peak = std::max(m.peak, std::max(std::abs(l), std::abs(r)));
        l2 += l * l;
        r2 += r * r;
        lr += l * r;
        mid2 += mono * mono;
        sum += mono;
        if (dry) {
            const double dl = dry->left[i];
            const double dr = dry->right[i];
            dry2 += 0.5 * (dl * dl + dr * dr);
            diff_raw2 += 0.5 * ((l - dl) * (l - dl) + (r - dr) * (r - dr));
        }
    }

    m.rms = std::sqrt(0.5 * (l2 + r2) / static_cast<double>(n));
    m.dc_offset = sum / static_cast<double>(n);
    m.crest_db = (m.rms > 1e-12 || m.peak > 1e-12)
        ? 20.0 * std::log10((m.peak + 1e-12) / (m.rms + 1e-12))
        : 0.0;
    if (l2 > 1e-24 && r2 > 1e-24) {
        m.stereo_corr = std::max(-1.0, std::min(1.0, lr / std::sqrt(l2 * r2)));
    } else {
        m.stereo_corr = 1.0;
    }
    m.mono_fold_db = (m.rms > 1e-12)
        ? 20.0 * std::log10((std::sqrt(mid2 / static_cast<double>(n)) + 1e-12) / (m.rms + 1e-12))
        : 0.0;

    if (dry) {
        const double dry_rms = std::sqrt(dry2 / static_cast<double>(n));
        m.match_gain = (m.rms > 1e-9 && dry_rms > 1e-9)
            ? std::max(0.25, std::min(4.0, dry_rms / m.rms))
            : 1.0;
        double diff_m2 = 0.0;
        for (size_t i = 0; i < n; ++i) {
            const double dl = out.left[i] * m.match_gain - dry->left[i];
            const double dr = out.right[i] * m.match_gain - dry->right[i];
            diff_m2 += 0.5 * (dl * dl + dr * dr);
        }
        m.diff_raw_db = 20.0 * std::log10((std::sqrt(diff_raw2 / static_cast<double>(n)) + 1e-12) / (dry_rms + 1e-12));
        m.diff_matched_db = 20.0 * std::log10((std::sqrt(diff_m2 / static_cast<double>(n)) + 1e-12) / (dry_rms + 1e-12));
    }

    // 40 Hz (25 ms) RMS envelope modulation depth; skip initial 0.25 s warmup only if signal >= 1.0 s
    const size_t env_step = std::max<size_t>(1, out.sample_rate / 40u);
    const size_t env_skip = (n >= out.sample_rate) ? (out.sample_rate / 4u) : 0u;
    std::vector<double> env_vals;
    for (size_t pos = env_skip; pos + env_step <= n; pos += env_step) {
        double s2 = 0.0;
        for (size_t k = 0; k < env_step; ++k) {
            const double lv = out.left[pos + k];
            s2 += lv * lv;
        }
        env_vals.push_back(std::sqrt(s2 / static_cast<double>(env_step)));
    }
    if (env_vals.size() >= 2) {
        const auto [mn, mx] = std::minmax_element(env_vals.begin(), env_vals.end());
        m.am_depth = (*mx + *mn > 1e-9) ? ((*mx - *mn) / (*mx + *mn)) : 0.0;
    }

    // Bounded zero-padded FFT spectral centroid & band energy
    const size_t n_win = std::min(n, max_fft_window);
    m.window_samples = n_win;
    if (n_win >= 2) {
        const size_t n_fft = std::max<size_t>(2048u, next_pow2(n_win));
        m.fft_size = n_fft;
        std::vector<std::complex<double>> a(n_fft, {0.0, 0.0});
        for (size_t i = 0; i < n_win; ++i) {
            const double w = rectangular_window
                ? 1.0
                : (0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(i) / static_cast<double>(n_win - 1)));
            a[i] = {static_cast<double>(out.left[i]) * w, 0.0};
        }
        fft_radix2(a);
        double num = 0.0, den = 0.0, p_lo = 0.0, p_mid = 0.0, p_hi = 0.0;
        for (size_t k = 1; k <= n_fft / 2; ++k) {
            const double f = static_cast<double>(k) * sr / static_cast<double>(n_fft);
            const double p = std::norm(a[k]) * (k == n_fft / 2 ? 0.5 : 1.0);
            num += f * p;
            den += p;
            if (f < 250.0) p_lo += p;
            else if (f <= 2500.0) p_mid += p;
            else p_hi += p;
        }
        if (den > 1e-24) {
            m.spectral_valid = true;
            m.centroid_hz = num / den;
            m.low_db = 10.0 * std::log10((p_lo + 1e-24) / den);
            m.mid_db = 10.0 * std::log10((p_mid + 1e-24) / den);
            m.high_db = 10.0 * std::log10((p_hi + 1e-24) / den);
        }
    }

    return m;
}

}  // namespace pico2vibe_audio
