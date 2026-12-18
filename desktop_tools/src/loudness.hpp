#pragma once

#include "audio_analysis.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace pico2vibe_audio {

struct Bs1770Biquad {
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;

    double process(double x) {
        const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1;
        x1 = x;
        y2 = y1;
        y1 = y;
        return y;
    }
};

struct Bs1770FilterPair {
    Bs1770Biquad shelf;
    Bs1770Biquad rlb;
};

inline Bs1770FilterPair make_bs1770_k_weighting(double sample_rate_hz) {
    Bs1770FilterPair fp;
    // Stage 1: ITU-R BS.1770-4 pre-filter high shelf
    constexpr double f0_s1 = 1681.974450955533;
    constexpr double g_db = 3.999843853973347;
    constexpr double q_s1 = 0.7071752369554196;
    const double vh = std::pow(10.0, g_db / 20.0);
    const double vb = std::pow(vh, 0.4996667741545416);
    const double k1 = std::tan(kPi * f0_s1 / sample_rate_hz);
    const double a0_1 = 1.0 + k1 / q_s1 + k1 * k1;
    fp.shelf.b0 = (vh + vb * k1 / q_s1 + k1 * k1) / a0_1;
    fp.shelf.b1 = 2.0 * (k1 * k1 - vh) / a0_1;
    fp.shelf.b2 = (vh - vb * k1 / q_s1 + k1 * k1) / a0_1;
    fp.shelf.a1 = 2.0 * (k1 * k1 - 1.0) / a0_1;
    fp.shelf.a2 = (1.0 - k1 / q_s1 + k1 * k1) / a0_1;

    // Stage 2: ITU-R BS.1770-4 RLB high-pass
    constexpr double f0_s2 = 38.13547087602444;
    constexpr double q_s2 = 0.5003270373238773;
    const double k2 = std::tan(kPi * f0_s2 / sample_rate_hz);
    const double a0_2 = 1.0 + k2 / q_s2 + k2 * k2;
    fp.rlb.b0 = 1.0;
    fp.rlb.b1 = -2.0;
    fp.rlb.b2 = 1.0;
    fp.rlb.a1 = 2.0 * (k2 * k2 - 1.0) / a0_2;
    fp.rlb.a2 = (1.0 - k2 / q_s2 + k2 * k2) / a0_2;
    return fp;
}

struct LoudnessResult {
    bool lufs_valid = false;
    double lufs = -120.0;
    double rms = 0.0;
    double peak = 0.0;
    uint64_t clipping_count = 0;
};

inline LoudnessResult measure_bs1770_loudness(const StereoBuffer& buf,
                                              size_t start_sample = 0,
                                              size_t sample_count = 0) {
    LoudnessResult res;
    std::string err;
    if (!validate_stereo_buffer(buf, err)) {
        return res;
    }
    const size_t n_total = buf.left.size();
    if (start_sample >= n_total) return res;
    const size_t n = (sample_count == 0) ? (n_total - start_sample) : std::min(sample_count, n_total - start_sample);
    if (n == 0) return res;

    const double sr = static_cast<double>(buf.sample_rate);
    auto flt_l = make_bs1770_k_weighting(sr);
    auto flt_r = make_bs1770_k_weighting(sr);

    std::vector<double> sq_l(n), sq_r(n);
    double sum_sq = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double l = static_cast<double>(buf.left[start_sample + i]);
        const double r = static_cast<double>(buf.right[start_sample + i]);
        const double abs_l = std::abs(l), abs_r = std::abs(r);
        res.peak = std::max(res.peak, std::max(abs_l, abs_r));
        if (abs_l >= 1.0 || abs_r >= 1.0) {
            ++res.clipping_count;
        }
        sum_sq += 0.5 * (l * l + r * r);
        const double yl = flt_l.rlb.process(flt_l.shelf.process(l));
        const double yr = flt_r.rlb.process(flt_r.shelf.process(r));
        sq_l[i] = yl * yl;
        sq_r[i] = yr * yr;
    }
    res.rms = std::sqrt(sum_sq / static_cast<double>(n));

    const size_t block_len = static_cast<size_t>(std::llround(0.400 * sr));
    const size_t hop_len = std::max<size_t>(1u, static_cast<size_t>(std::llround(0.100 * sr)));
    if (block_len == 0 || n < block_len) {
        return res;
    }

    std::vector<double> pref_l(n + 1, 0.0), pref_r(n + 1, 0.0);
    for (size_t i = 0; i < n; ++i) {
        pref_l[i + 1] = pref_l[i] + sq_l[i];
        pref_r[i + 1] = pref_r[i] + sq_r[i];
    }

    std::vector<double> block_energies;
    for (size_t start = 0; start + block_len <= n; start += hop_len) {
        const double ml = (pref_l[start + block_len] - pref_l[start]) / static_cast<double>(block_len);
        const double mr = (pref_r[start + block_len] - pref_r[start]) / static_cast<double>(block_len);
        const double z_sum = ml + mr; // Channel weight 1.0 for L and R
        if (z_sum > 1e-24) {
            const double lkfs = -0.691 + 10.0 * std::log10(z_sum);
            if (lkfs > -70.0) {
                block_energies.push_back(z_sum);
            }
        }
    }
    if (block_energies.empty()) {
        return res;
    }

    double sum_abs = 0.0;
    for (double z : block_energies) sum_abs += z;
    const double mean_abs = sum_abs / static_cast<double>(block_energies.size());
    const double rel_thresh_db = -0.691 + 10.0 * std::log10(mean_abs) - 10.0;

    double sum_rel = 0.0;
    size_t count_rel = 0;
    for (double z : block_energies) {
        const double lkfs = -0.691 + 10.0 * std::log10(z);
        if (lkfs > rel_thresh_db) {
            sum_rel += z;
            ++count_rel;
        }
    }
    if (count_rel == 0 || sum_rel <= 0.0) {
        return res;
    }

    res.lufs_valid = true;
    res.lufs = -0.691 + 10.0 * std::log10(sum_rel / static_cast<double>(count_rel));
    return res;
}

enum class LevelMatchMethod {
    Bs1770Lufs,
    RmsFallback,
    UnitySilent,
};

inline const char* level_match_method_name(LevelMatchMethod m) {
    switch (m) {
        case LevelMatchMethod::Bs1770Lufs: return "bs1770_4_lufs";
        case LevelMatchMethod::RmsFallback: return "rms_fallback";
        case LevelMatchMethod::UnitySilent:
        default: return "unity_silent";
    }
}

struct LevelMatchEntry {
    double orig_rms = 0.0;
    bool orig_lufs_valid = false;
    double orig_lufs = -120.0;
    LevelMatchMethod method = LevelMatchMethod::UnitySilent;
    double match_gain = 1.0;
    double common_headroom_gain = 1.0;
    double applied_gain = 1.0;
    double final_rms = 0.0;
    bool final_lufs_valid = false;
    double final_lufs = -120.0;
    double peak_lin = 0.0;
    double peak_dbfs = -120.0;
    uint64_t clipping_count = 0;
    uint32_t sample_rate_hz = 0;
    uint16_t channels = 2;
    size_t sample_count = 0;
    size_t analysis_start = 0;
    size_t analysis_samples = 0;
};

inline std::vector<LevelMatchEntry> compute_group_level_matching(const std::vector<StereoBuffer>& buffers,
                                                                 size_t reference_index = 0,
                                                                 double peak_ceiling_dbfs = -1.0) {
    if (buffers.empty()) return {};
    if (reference_index >= buffers.size()) {
        throw std::runtime_error("compute_group_level_matching: invalid reference_index");
    }

    size_t common_len = buffers[0].left.size();
    for (const auto& b : buffers) {
        std::string err;
        if (!validate_stereo_buffer(b, err)) {
            throw std::runtime_error("compute_group_level_matching: " + err);
        }
        common_len = std::min(common_len, b.left.size());
    }

    std::vector<LoudnessResult> orig(buffers.size());
    bool all_lufs_valid = true;
    bool any_non_silent = false;
    for (size_t i = 0; i < buffers.size(); ++i) {
        orig[i] = measure_bs1770_loudness(buffers[i], 0, common_len);
        for (size_t k = common_len; k < buffers[i].left.size(); ++k)
            orig[i].peak = std::max(orig[i].peak, static_cast<double>(
                std::max(std::abs(buffers[i].left[k]), std::abs(buffers[i].right[k]))));
        if (orig[i].rms > 1e-8) any_non_silent = true;
        if (!orig[i].lufs_valid) all_lufs_valid = false;
    }

    const auto& ref_res = orig[reference_index];
    LevelMatchMethod method = LevelMatchMethod::UnitySilent;
    if (any_non_silent && ref_res.rms > 1e-8) {
        method = (all_lufs_valid && ref_res.lufs_valid)
            ? LevelMatchMethod::Bs1770Lufs
            : LevelMatchMethod::RmsFallback;
    }

    std::vector<LevelMatchEntry> entries(buffers.size());
    const double ceiling_lin = std::pow(10.0, peak_ceiling_dbfs / 20.0);
    double max_scaled_peak = 0.0;

    for (size_t i = 0; i < buffers.size(); ++i) {
        auto& e = entries[i];
        e.orig_rms = orig[i].rms;
        e.orig_lufs_valid = orig[i].lufs_valid;
        e.orig_lufs = orig[i].lufs;
        e.method = method;
        e.sample_rate_hz = buffers[i].sample_rate;
        e.channels = buffers[i].source_channels;
        e.sample_count = buffers[i].left.size();
        e.analysis_start = 0;
        e.analysis_samples = common_len;

        if (i == reference_index || method == LevelMatchMethod::UnitySilent) {
            e.match_gain = 1.0;
        } else if (method == LevelMatchMethod::Bs1770Lufs && orig[i].lufs_valid) {
            const double delta_db = ref_res.lufs - orig[i].lufs;
            e.match_gain = std::max(0.0625, std::min(16.0, std::pow(10.0, delta_db / 20.0)));
        } else if (orig[i].rms > 1e-9) {
            e.match_gain = std::max(0.0625, std::min(16.0, ref_res.rms / orig[i].rms));
        } else {
            e.match_gain = 1.0;
        }

        max_scaled_peak = std::max(max_scaled_peak, orig[i].peak * e.match_gain);
    }

    const double common_headroom = (max_scaled_peak > ceiling_lin && max_scaled_peak > 1e-12)
        ? (ceiling_lin / max_scaled_peak)
        : 1.0;

    for (size_t i = 0; i < buffers.size(); ++i) {
        auto& e = entries[i];
        e.common_headroom_gain = common_headroom;
        e.applied_gain = e.match_gain * common_headroom;

        StereoBuffer scaled = buffers[i];
        const float g = static_cast<float>(e.applied_gain);
        for (size_t k = 0; k < scaled.left.size(); ++k) {
            scaled.left[k] *= g;
            scaled.right[k] *= g;
        }
        auto fin = measure_bs1770_loudness(scaled, 0, common_len);
        for (size_t k = common_len; k < scaled.left.size(); ++k) {
            const double peak = std::max(std::abs(scaled.left[k]), std::abs(scaled.right[k]));
            fin.peak = std::max(fin.peak, peak);
            if (peak >= 1.0) ++fin.clipping_count;
        }
        e.final_rms = fin.rms;
        e.final_lufs_valid = fin.lufs_valid;
        e.final_lufs = fin.lufs;
        e.peak_lin = fin.peak;
        e.peak_dbfs = 20.0 * std::log10(std::max(1e-12, fin.peak));
        e.clipping_count = fin.clipping_count;
    }

    return entries;
}

}  // namespace pico2vibe_audio
