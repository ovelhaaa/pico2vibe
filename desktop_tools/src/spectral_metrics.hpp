#pragma once

#include "audio_analysis.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <vector>

namespace pico2vibe_audio {

enum class SpectralWindow {
    Hann,
    BlackmanHarris4,
    Rectangular,
};

inline double spectral_window_sample(SpectralWindow win, size_t i, size_t n_win) {
    if (win == SpectralWindow::Rectangular || n_win <= 1) return 1.0;
    const double t = 2.0 * kPi * static_cast<double>(i) / static_cast<double>(n_win - 1);
    if (win == SpectralWindow::Hann) {
        return 0.5 - 0.5 * std::cos(t);
    }
    // 4-term Blackman-Harris (-92 dB peak sidelobe)
    return 0.35875 - 0.48829 * std::cos(t) + 0.14128 * std::cos(2.0 * t) - 0.01168 * std::cos(3.0 * t);
}

inline int spectral_window_half_bw(SpectralWindow win) {
    switch (win) {
        case SpectralWindow::Rectangular: return 1;
        case SpectralWindow::Hann: return 2;
        case SpectralWindow::BlackmanHarris4:
        default: return 4;
    }
}

struct SpectralDistortionMetrics {
    uint32_t sample_rate_hz = 0;
    size_t n_win = 0;
    size_t n_fft = 0;
    double df_hz = 0.0;
    double f0_hz = 0.0;
    double f2_hz = 0.0;
    double lfo_hz = 0.0;
    bool valid = false;
    bool sidebands_resolved = true;
    bool harmonic_sideband_collision = false;
    double fundamental_amp = 0.0;
    double fundamental_dbfs = -120.0;
    std::array<double, 7> harmonics_dbc{-120.0, -120.0, -120.0, -120.0, -120.0, -120.0, -120.0}; // H2..H8
    double thd_db = -120.0;
    double thd_n_db = -120.0;
    double imd_db = -120.0;
    double sideband_db = -120.0;
    double residual_unclassified_db = -120.0;
    double noise_floor_db = -120.0;
};

namespace detail {

enum class BinClass : uint8_t {
    Unclassified = 0,
    DC,
    Fundamental,
    Harmonic,
    Sideband,
    ImdProduct,
};

inline void mark_band(std::vector<BinClass>& cls,
                      size_t n_half,
                      double center_bin,
                      double half_bw,
                      BinClass tag,
                      bool overwrite_existing) {
    const long long lo = std::max<long long>(1, static_cast<long long>(std::floor(center_bin - half_bw)));
    const long long hi = std::min<long long>(static_cast<long long>(n_half) - 1,
                                             static_cast<long long>(std::ceil(center_bin + half_bw)));
    for (long long k = lo; k <= hi; ++k) {
        if (overwrite_existing || cls[static_cast<size_t>(k)] == BinClass::Unclassified) {
            cls[static_cast<size_t>(k)] = tag;
        }
    }
}

inline bool band_overlaps(const std::vector<BinClass>& cls,
                          size_t n_half,
                          double center_bin,
                          double half_bw,
                          BinClass conflict_tag) {
    const long long lo = std::max<long long>(1, static_cast<long long>(std::floor(center_bin - half_bw)));
    const long long hi = std::min<long long>(static_cast<long long>(n_half) - 1,
                                             static_cast<long long>(std::ceil(center_bin + half_bw)));
    for (long long k = lo; k <= hi; ++k) {
        if (cls[static_cast<size_t>(k)] == conflict_tag) return true;
    }
    return false;
}

inline double median_value(std::vector<double> vals) {
    if (vals.empty()) return 0.0;
    std::sort(vals.begin(), vals.end());
    const size_t mid = vals.size() / 2;
    return (vals.size() & 1u) ? vals[mid] : 0.5 * (vals[mid - 1] + vals[mid]);
}

}  // namespace detail

inline SpectralDistortionMetrics analyze_tone_distortion(const std::vector<float>& x,
                                                       uint32_t sample_rate_hz,
                                                       double f0_hz,
                                                       double lfo_hz = 0.0,
                                                       SpectralWindow win = SpectralWindow::BlackmanHarris4,
                                                       int max_sideband_order = 8,
                                                       size_t max_window = 524288u,
                                                       size_t start_offset = 0u) {
    SpectralDistortionMetrics out;
    out.sample_rate_hz = sample_rate_hz;
    out.f0_hz = f0_hz;
    out.lfo_hz = lfo_hz;
    if (!is_supported_sample_rate(sample_rate_hz) || start_offset >= x.size() ||
        !std::isfinite(f0_hz) || !std::isfinite(lfo_hz) || lfo_hz < 0 || f0_hz <= 0.0 || f0_hz >= 0.5 * static_cast<double>(sample_rate_hz)) {
        return out;
    }
    const size_t avail = x.size() - start_offset;
    const size_t n_win = std::min(avail, max_window);
    if (n_win < 16) return out;

    const size_t n_fft = std::max<size_t>(2048u, next_pow2(n_win));
    const size_t n_half = n_fft / 2;
    const double sr = static_cast<double>(sample_rate_hz);
    const double df = sr / static_cast<double>(n_fft);
    out.n_win = n_win;
    out.n_fft = n_fft;
    out.df_hz = df;

    std::vector<std::complex<double>> buf(n_fft, {0.0, 0.0});
    double sum_w2 = 0.0;
    for (size_t i = 0; i < n_win; ++i) {
        const float s = x[start_offset + i];
        if (!std::isfinite(s)) return out;
        const double w = spectral_window_sample(win, i, n_win);
        sum_w2 += w * w;
        buf[i] = {static_cast<double>(s) * w, 0.0};
    }
    if (sum_w2 <= 0.0) return out;

    fft_radix2(buf);

    std::vector<double> bin_pow(n_half, 0.0);
    for (size_t k = 0; k < n_half; ++k) {
        bin_pow[k] = std::norm(buf[k]);
    }

    const int hbw_int = spectral_window_half_bw(win);
    const double half_bw = static_cast<double>(hbw_int) + 0.5;
    std::vector<detail::BinClass> cls(n_half, detail::BinClass::Unclassified);
    for (size_t k = 0; k <= static_cast<size_t>(hbw_int) && k < n_half; ++k) {
        cls[k] = detail::BinClass::DC;
    }

    const double k0 = f0_hz / df;
    detail::mark_band(cls, n_half, k0, half_bw, detail::BinClass::Fundamental, true);

    std::array<double, 7> harm_pow{};
    for (int h = 2; h <= 8; ++h) {
        const double fh = f0_hz * static_cast<double>(h);
        if (fh >= 0.49 * sr) break;
        const double kh = fh / df;
        const long long lo = std::max<long long>(1, static_cast<long long>(std::floor(kh - half_bw)));
        const long long hi = std::min<long long>(static_cast<long long>(n_half) - 1,
                                                 static_cast<long long>(std::ceil(kh + half_bw)));
        for (long long k = lo; k <= hi; ++k) {
            if (cls[static_cast<size_t>(k)] == detail::BinClass::Unclassified) {
                cls[static_cast<size_t>(k)] = detail::BinClass::Harmonic;
                harm_pow[static_cast<size_t>(h - 2)] += bin_pow[static_cast<size_t>(k)];
            }
        }
    }

    if (lfo_hz > 0.0) {
        const double sb_step_bins = lfo_hz * n_win / sample_rate_hz;
        out.sidebands_resolved = (sb_step_bins > (static_cast<double>(hbw_int) + 0.5));
        for (int m = 1; m <= max_sideband_order; ++m) {
            for (int sign : {-1, 1}) {
                const double fsb = f0_hz + static_cast<double>(sign * m) * lfo_hz;
                if (fsb <= half_bw * df || fsb >= 0.49 * sr) continue;
                const double ksb = fsb / df;
                if (detail::band_overlaps(cls, n_half, ksb, half_bw, detail::BinClass::Fundamental) ||
                    detail::band_overlaps(cls, n_half, ksb, half_bw, detail::BinClass::Harmonic)) {
                    out.harmonic_sideband_collision = true;
                }
                detail::mark_band(cls, n_half, ksb, half_bw, detail::BinClass::Sideband, false);
            }
            // Also classify first-order LFO sidebands around harmonics H2..H4 when separated
            for (int h = 2; h <= 4; ++h) {
                const double fh = f0_hz * static_cast<double>(h);
                if (fh >= 0.49 * sr) break;
                for (int sign : {-1, 1}) {
                    const double fsb = fh + static_cast<double>(sign * m) * lfo_hz;
                    if (fsb <= half_bw * df || fsb >= 0.49 * sr) continue;
                    const double ksb = fsb / df;
                    if (detail::band_overlaps(cls, n_half, ksb, half_bw, detail::BinClass::Harmonic)) {
                        out.harmonic_sideband_collision = true;
                    }
                    detail::mark_band(cls, n_half, ksb, half_bw, detail::BinClass::Sideband, false);
                }
            }
        }
    }

    double p_fund = 0.0, p_harm = 0.0, p_sb = 0.0, p_res = 0.0;
    std::vector<double> res_bins;
    res_bins.reserve(n_half);
    for (size_t k = 1; k < n_half; ++k) {
        switch (cls[k]) {
            case detail::BinClass::Fundamental: p_fund += bin_pow[k]; break;
            case detail::BinClass::Harmonic:    p_harm += bin_pow[k]; break;
            case detail::BinClass::Sideband:    p_sb += bin_pow[k]; break;
            case detail::BinClass::Unclassified:
                p_res += bin_pow[k];
                res_bins.push_back(bin_pow[k]);
                break;
            case detail::BinClass::DC:
            case detail::BinClass::ImdProduct:
                break;
        }
    }

    const double scale_norm = static_cast<double>(n_fft) * sum_w2;
    out.fundamental_amp = 2.0 * std::sqrt(std::max(0.0, p_fund) / scale_norm);
    out.fundamental_dbfs = 20.0 * std::log10(std::max(1e-12, out.fundamental_amp));

    if (p_fund <= 1e-24) {
        return out;
    }

    out.valid = true;
    for (int h = 0; h < 7; ++h) {
        out.harmonics_dbc[static_cast<size_t>(h)] = 10.0 * std::log10(std::max(1e-16, harm_pow[static_cast<size_t>(h)] / p_fund));
    }
    out.thd_db = 10.0 * std::log10(std::max(1e-16, p_harm / p_fund));
    out.sideband_db = 10.0 * std::log10(std::max(1e-16, p_sb / p_fund));
    out.residual_unclassified_db = 10.0 * std::log10(std::max(1e-16, p_res / p_fund));
    out.thd_n_db = 10.0 * std::log10(std::max(1e-16, (p_harm + p_res) / p_fund));

    const double med_res = detail::median_value(std::move(res_bins));
    const double bin_floor_amp = 2.0 * std::sqrt(std::max(0.0, med_res) / scale_norm);
    out.noise_floor_db = 20.0 * std::log10(std::max(1e-12, bin_floor_amp / std::max(1e-12, out.fundamental_amp)));

    return out;
}

inline SpectralDistortionMetrics analyze_twotone_imd(const std::vector<float>& x,
                                                     uint32_t sample_rate_hz,
                                                     double f1_hz,
                                                     double f2_hz,
                                                     double lfo_hz = 0.0,
                                                     SpectralWindow win = SpectralWindow::BlackmanHarris4,
                                                     int max_sideband_order = 8,
                                                     size_t max_window = 524288u,
                                                     size_t start_offset = 0u) {
    SpectralDistortionMetrics out;
    out.sample_rate_hz = sample_rate_hz;
    out.f0_hz = f1_hz;
    out.f2_hz = f2_hz;
    out.lfo_hz = lfo_hz;
    if (!is_supported_sample_rate(sample_rate_hz) || start_offset >= x.size() ||
        !std::isfinite(f1_hz) || !std::isfinite(f2_hz) || !std::isfinite(lfo_hz) || lfo_hz < 0 ||
        f1_hz >= 0.5 * sample_rate_hz || f1_hz <= 0.0 || f2_hz <= 0.0 || f2_hz >= 0.5 * static_cast<double>(sample_rate_hz)) {
        return out;
    }
    const size_t avail = x.size() - start_offset;
    const size_t n_win = std::min(avail, max_window);
    if (n_win < 16) return out;

    const size_t n_fft = std::max<size_t>(2048u, next_pow2(n_win));
    const size_t n_half = n_fft / 2;
    const double sr = static_cast<double>(sample_rate_hz);
    const double df = sr / static_cast<double>(n_fft);
    out.n_win = n_win;
    out.n_fft = n_fft;
    out.df_hz = df;

    std::vector<std::complex<double>> buf(n_fft, {0.0, 0.0});
    double sum_w2 = 0.0;
    for (size_t i = 0; i < n_win; ++i) {
        const float s = x[start_offset + i];
        if (!std::isfinite(s)) return out;
        const double w = spectral_window_sample(win, i, n_win);
        sum_w2 += w * w;
        buf[i] = {static_cast<double>(s) * w, 0.0};
    }
    if (sum_w2 <= 0.0) return out;

    fft_radix2(buf);

    std::vector<double> bin_pow(n_half, 0.0);
    for (size_t k = 0; k < n_half; ++k) {
        bin_pow[k] = std::norm(buf[k]);
    }

    const int hbw_int = spectral_window_half_bw(win);
    const double half_bw = static_cast<double>(hbw_int) + 0.5;
    std::vector<detail::BinClass> cls(n_half, detail::BinClass::Unclassified);
    for (size_t k = 0; k <= static_cast<size_t>(hbw_int) && k < n_half; ++k) {
        cls[k] = detail::BinClass::DC;
    }

    detail::mark_band(cls, n_half, f1_hz / df, half_bw, detail::BinClass::Fundamental, true);
    detail::mark_band(cls, n_half, f2_hz / df, half_bw, detail::BinClass::Fundamental, true);

    const std::array<double, 6> imd_freqs = {
        std::abs(f2_hz - f1_hz),
        std::abs(2.0 * f1_hz - f2_hz),
        std::abs(2.0 * f2_hz - f1_hz),
        f1_hz + f2_hz,
        2.0 * f1_hz + f2_hz,
        f1_hz + 2.0 * f2_hz,
    };
    for (double fim : imd_freqs) {
        if (fim > half_bw * df && fim < 0.49 * sr) {
            detail::mark_band(cls, n_half, fim / df, half_bw, detail::BinClass::ImdProduct, false);
        }
    }

    for (double fc : {f1_hz, f2_hz}) {
        for (int h = 2; h <= 4; ++h) {
            const double fh = fc * static_cast<double>(h);
            if (fh < 0.49 * sr) {
                detail::mark_band(cls, n_half, fh / df, half_bw, detail::BinClass::Harmonic, false);
            }
        }
    }

    if (lfo_hz > 0.0) {
        out.sidebands_resolved = ((lfo_hz * n_win / sample_rate_hz) > (static_cast<double>(hbw_int) + 0.5));
        for (double fc : {f1_hz, f2_hz}) {
            for (int m = 1; m <= max_sideband_order; ++m) {
                for (int sign : {-1, 1}) {
                    const double fsb = fc + static_cast<double>(sign * m) * lfo_hz;
                    if (fsb <= half_bw * df || fsb >= 0.49 * sr) continue;
                    const double ksb = fsb / df;
                    if (detail::band_overlaps(cls, n_half, ksb, half_bw, detail::BinClass::ImdProduct)) {
                        out.harmonic_sideband_collision = true;
                    }
                    detail::mark_band(cls, n_half, ksb, half_bw, detail::BinClass::Sideband, false);
                }
            }
        }
    }

    double p_fund = 0.0, p_imd = 0.0, p_harm = 0.0, p_sb = 0.0, p_res = 0.0;
    std::vector<double> res_bins;
    res_bins.reserve(n_half);
    for (size_t k = 1; k < n_half; ++k) {
        switch (cls[k]) {
            case detail::BinClass::Fundamental: p_fund += bin_pow[k]; break;
            case detail::BinClass::ImdProduct:  p_imd += bin_pow[k]; break;
            case detail::BinClass::Harmonic:    p_harm += bin_pow[k]; break;
            case detail::BinClass::Sideband:    p_sb += bin_pow[k]; break;
            case detail::BinClass::Unclassified:
                p_res += bin_pow[k];
                res_bins.push_back(bin_pow[k]);
                break;
            case detail::BinClass::DC:
                break;
        }
    }

    const double scale_norm = static_cast<double>(n_fft) * sum_w2;
    out.fundamental_amp = 2.0 * std::sqrt(std::max(0.0, p_fund) / scale_norm);
    out.fundamental_dbfs = 20.0 * std::log10(std::max(1e-12, out.fundamental_amp));
    if (p_fund <= 1e-24) return out;

    out.valid = true;
    out.imd_db = 10.0 * std::log10(std::max(1e-16, p_imd / p_fund));
    out.thd_db = 10.0 * std::log10(std::max(1e-16, p_harm / p_fund));
    out.sideband_db = 10.0 * std::log10(std::max(1e-16, p_sb / p_fund));
    out.residual_unclassified_db = 10.0 * std::log10(std::max(1e-16, p_res / p_fund));
    out.thd_n_db = 10.0 * std::log10(std::max(1e-16, (p_imd + p_harm + p_res) / p_fund));
    const double med_res = detail::median_value(std::move(res_bins));
    const double bin_floor_amp = 2.0 * std::sqrt(std::max(0.0, med_res) / scale_norm);
    out.noise_floor_db = 20.0 * std::log10(std::max(1e-12, bin_floor_amp / std::max(1e-12, out.fundamental_amp)));

    return out;
}

}  // namespace pico2vibe_audio
