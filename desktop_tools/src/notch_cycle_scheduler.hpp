#pragma once

#include "dsp/vibe_core.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace pico2vibe_analysis {

struct CycleScheduleSample {
    int frame_index = 0;
    long long sample_index = 0;
    double time_s = 0.0;
    double phase = 0.0;
    std::array<GreyBoxStageCoefficients, 4> target{};
    std::array<GreyBoxStageCoefficients, 4> effective{};
    double r1_ohms = 0.0;
    double brightness = 0.0;
};

struct CycleCoverageStats {
    int n_frames = 0;
    double sample_rate_hz = 44100.0;
    double rate_hz = 1.0;
    double nominal_cycle_samples = 0.0;
    double exact_cycle_samples = 0.0;
    double period_s = 0.0;
    long long total_samples_advanced = 0;
    double first_phase = 0.0;
    double last_phase = 0.0;
    double raw_phase_span = 0.0;
    double max_phase_gap = 1.0;
    double mean_phase_gap = 0.0;
    double cycle_coverage = 0.0;
    bool duplicate_endpoint = false;
    int phase_wrap_count = 0;
};

struct CycleScheduleResult {
    CycleCoverageStats stats;
    std::vector<CycleScheduleSample> samples;
};

inline void advance_vibe_zero_samples(Vibe& v, long long n_samples) {
    std::array<float, PERIOD> z{};
    long long rem = n_samples;
    while (rem > 0) {
        const int take = static_cast<int>(std::min<long long>(PERIOD, rem));
        v.out(z.data(), z.data(), take);
        rem -= take;
    }
}

inline CycleCoverageStats compute_cycle_coverage_stats(const std::vector<CycleScheduleSample>& samples,
                                                       double sample_rate_hz,
                                                       double rate_hz,
                                                       double exact_cycle_samples,
                                                       long long total_samples_advanced) {
    CycleCoverageStats st;
    st.n_frames = static_cast<int>(samples.size());
    st.sample_rate_hz = sample_rate_hz;
    st.rate_hz = rate_hz;
    st.nominal_cycle_samples = sample_rate_hz / rate_hz;
    st.exact_cycle_samples = exact_cycle_samples;
    st.period_s = exact_cycle_samples / sample_rate_hz;
    st.total_samples_advanced = total_samples_advanced;
    if (samples.empty()) return st;

    std::vector<double> ph;
    ph.reserve(samples.size());
    int wraps = 0;
    for (size_t i = 0; i < samples.size(); ++i) {
        ph.push_back(samples[i].phase);
        if (i > 0 && samples[i].phase < samples[i - 1].phase) {
            ++wraps;
        }
    }
    st.phase_wrap_count = wraps;
    std::sort(ph.begin(), ph.end());

    st.first_phase = ph.front();
    st.last_phase = ph.back();
    st.raw_phase_span = st.last_phase - st.first_phase;

    double max_gap = 0.0;
    double gap_sum = 0.0;
    for (size_t i = 1; i < ph.size(); ++i) {
        const double g = ph[i] - ph[i - 1];
        max_gap = std::max(max_gap, g);
        gap_sum += g;
    }
    const double wrap_gap = 1.0 - (ph.back() - ph.front());
    max_gap = std::max(max_gap, wrap_gap);
    gap_sum += wrap_gap;

    st.max_phase_gap = max_gap;
    st.mean_phase_gap = gap_sum / static_cast<double>(ph.size());
    const double ideal_step = 1.0 / static_cast<double>(ph.size());
    // Effective periodic coverage: penalizes any missing arc beyond 1 nominal step
    st.cycle_coverage = std::max(0.0, std::min(1.0, 1.0 - std::max(0.0, max_gap - ideal_step * 1.15)));
    st.duplicate_endpoint = (ph.size() >= 2 && wrap_gap < ideal_step * 0.25);
    return st;
}

inline CycleScheduleSample capture_vibe_sample(const Vibe& v, int fi, long long sample_idx, double sample_rate_hz) {
    CycleScheduleSample s;
    s.frame_index = fi;
    s.sample_index = sample_idx;
    s.time_s = static_cast<double>(sample_idx) / sample_rate_hz;
    const auto& opt = v.optical_frame(0);
    s.phase = static_cast<double>(opt.phase);
    s.r1_ohms = static_cast<double>(opt.resistance[0]);
    s.brightness = static_cast<double>(opt.brightness);
    for (int c = 0; c < 4; ++c) {
        s.target[c] = v.analysis_greybox_target(c);
        s.effective[c] = v.analysis_greybox_effective(c);
    }
    return s;
}

inline double exact_reference_oscillator_cycle_samples(float rate_hz, float sample_rate_hz) {
    const float inv_fs = 1.0f / sample_rate_hz;
    const uint32_t step = static_cast<uint32_t>(rate_hz * (4294967296.0f * inv_fs) + 0.5f);
    if (step == 0u) {
        return static_cast<double>(sample_rate_hz) / static_cast<double>(rate_hz);
    }
    return 4294967296.0 / static_cast<double>(step);
}

inline CycleScheduleResult run_legacy_truncated_cycle_schedule(Vibe& v, float rate_hz, float sample_rate_hz, int n_frames) {
    const long long settle_samples = static_cast<long long>(
        std::ceil(std::max(5.0 / std::max(0.05f, rate_hz), 3.0) * sample_rate_hz));
    advance_vibe_zero_samples(v, settle_samples);

    const int cycle_samples = static_cast<int>(
        std::ceil(static_cast<double>(sample_rate_hz) / std::max(0.05f, rate_hz)));
    const int step_blocks = std::max(1, cycle_samples / (PERIOD * n_frames));
    const long long step_samples = static_cast<long long>(step_blocks) * PERIOD;

    CycleScheduleResult res;
    res.samples.reserve(static_cast<size_t>(n_frames));
    long long cur_sample = 0;
    for (int fi = 0; fi < n_frames; ++fi) {
        advance_vibe_zero_samples(v, step_samples);
        cur_sample += step_samples;
        res.samples.push_back(capture_vibe_sample(v, fi, cur_sample, static_cast<double>(sample_rate_hz)));
    }
    const double exact_cyc = exact_reference_oscillator_cycle_samples(rate_hz, sample_rate_hz);
    res.stats = compute_cycle_coverage_stats(res.samples, static_cast<double>(sample_rate_hz),
                                             static_cast<double>(rate_hz), exact_cyc, cur_sample);
    return res;
}

inline CycleScheduleResult run_sample_aware_cycle_schedule(Vibe& v, float rate_hz, float sample_rate_hz, int n_frames) {
    if (n_frames < 4) {
        throw std::runtime_error("n_frames must be >= 4");
    }
    if (rate_hz <= 0.0f || sample_rate_hz < kMinVibeSampleRateHz || sample_rate_hz > kMaxVibeSampleRateHz) {
        throw std::runtime_error("Invalid rate_hz or sample_rate_hz in cycle scheduler");
    }

    if (!std::isfinite(rate_hz) || !std::isfinite(sample_rate_hz) ||
        n_frames > static_cast<double>(sample_rate_hz) / rate_hz)
        throw std::runtime_error("Requested cycle frames exceed available samples");

    // 1. Warm optical model to periodic steady state
    const long long settle_samples = static_cast<long long>(
        std::ceil(std::max(5.0 / std::max(0.05f, rate_hz), 3.0) * sample_rate_hz));
    advance_vibe_zero_samples(v, settle_samples);

    // 2. Advance 1 sample at a time until an explicit phase wrap origin (phase crosses 1 -> 0)
    const long long max_seek = static_cast<long long>(
        std::ceil(2.5 * static_cast<double>(sample_rate_hz) / static_cast<double>(rate_hz))) + 16;
    double prev_phase = static_cast<double>(v.optical_frame(0).phase);
    bool found_wrap = false;
    for (long long k = 0; k < max_seek; ++k) {
        advance_vibe_zero_samples(v, 1);
        const double cur_phase = static_cast<double>(v.optical_frame(0).phase);
        if (cur_phase < prev_phase) {
            found_wrap = true;
            break;
        }
        prev_phase = cur_phase;
    }
    if (!found_wrap) {
        throw std::runtime_error("Failed to detect LFO phase wrap origin within 2.5 cycles");
    }

    // 3. Exact oscillator cycle length (32-bit unsigned ticks for ReferenceOptical)
    const double exact_cyc = exact_reference_oscillator_cycle_samples(rate_hz, sample_rate_hz);

    // 4. Sample uniformly across [0, exact_cyc) avoiding duplicate phase=0 / phase=1 endpoint
    CycleScheduleResult res;
    res.samples.reserve(static_cast<size_t>(n_frames));
    long long cur_sample = 0;
    for (int fi = 0; fi < n_frames; ++fi) {
        const long long target_sample = static_cast<long long>(
            std::llround(static_cast<double>(fi) * exact_cyc / static_cast<double>(n_frames)));
        const long long delta = target_sample - cur_sample;
        if (delta > 0) {
            advance_vibe_zero_samples(v, delta);
            cur_sample += delta;
        }
        res.samples.push_back(capture_vibe_sample(v, fi, cur_sample, static_cast<double>(sample_rate_hz)));
    }
    res.stats = compute_cycle_coverage_stats(res.samples, static_cast<double>(sample_rate_hz),
                                             static_cast<double>(rate_hz), exact_cyc, cur_sample);
    return res;
}

}  // namespace pico2vibe_analysis
