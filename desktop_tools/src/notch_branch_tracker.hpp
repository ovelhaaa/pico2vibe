#pragma once

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <vector>

namespace pico2vibe_analysis {

struct DetectedMinimum {
    double freq_hz = 0.0;
    double log2_f = 0.0;
    double depth_db = 0.0;     // signed gain dB at notch minimum (e.g. -18.5 dB)
    double prominence_db = 0.0;
    double bw_oct = 0.0;
    bool near_boundary = false;
};

struct BranchObservation {
    int frame_index = 0;
    double time_s = 0.0;
    double phase = 0.0;
    double freq_hz = 0.0;
    double log2_f = 0.0;
    double depth_db = 0.0;
    double prominence_db = 0.0;
    double bw_oct = 0.0;
    bool near_boundary = false;
    double r1_ohms = 0.0;
    double brightness = 0.0;
};

struct NotchBranch {
    int id = 0;
    bool closed = false;
    int last_frame = -1;
    double last_time_s = 0.0;
    double last_log2_f = 0.0;
    double prev_log2_f = 0.0;
    double vel_log2_per_frame = 0.0;
    double last_depth_db = 0.0;
    int coasting = 0;
    int missing_obs = 0;
    int merged_events = 0;
    std::vector<BranchObservation> obs;
};

struct BranchSummary {
    int branch_id = 0;
    int obs_count = 0;
    int total_frames = 0;
    int first_frame = 0;
    int last_frame = 0;
    int missing_obs = 0;
    int merged_events = 0;
    int boundary_hits = 0;
    double detection_confidence = 0.0;
    double assignment_confidence = 0.0;
    double temporal_coverage = 0.0;
    double tracking_confidence = 0.0;  // Kept equal to assignment_confidence; see temporal_coverage separately
    double min_hz = 0.0;
    double max_hz = 0.0;
    double median_hz = 0.0;
    double geom_mean_hz = 0.0;
    double excursion_oct = 0.0;
    double min_depth_db = 0.0;  // deepest (most negative) dB
    double max_depth_db = 0.0;  // shallowest (closest to 0) dB
    double avg_depth_db = 0.0;
    double avg_bw_oct = 0.0;
    double max_vel_oct_s = 0.0;
    double max_accel_oct_s2 = 0.0;
    double frac_low = 0.0;      // < 300 Hz
    double frac_mid = 0.0;      // 300 .. 2000 Hz
    double frac_high = 0.0;     // > 2000 Hz
    double rise_fall_asym = 1.0;
    double rel_phase_cycles = 0.0;
};

inline std::vector<DetectedMinimum> detect_spectrum_minima(
    const std::vector<double>& freqs_hz,
    const std::vector<double>& mag_db,
    double min_prominence_db = 1.0,
    double min_notch_depth_db = -0.8) {

    std::vector<DetectedMinimum> out;
    const size_t n = std::min(freqs_hz.size(), mag_db.size());
    if (n < 5) return out;

    const double dlog2 = std::log2(freqs_hz[1] / freqs_hz[0]);
    const int peak_radius = std::max(4, static_cast<int>(std::round(0.65 / std::max(1e-6, dlog2))));

    for (size_t j = 1; j + 1 < n; ++j) {
        if (!(mag_db[j] < mag_db[j - 1] && mag_db[j] <= mag_db[j + 1])) {
            continue;
        }
        // Compute local left/right ceiling within peak_radius to measure true dip prominence
        double left_peak = mag_db[j];
        for (int k = static_cast<int>(j) - 1; k >= std::max(0, static_cast<int>(j) - peak_radius); --k) {
            left_peak = std::max(left_peak, mag_db[k]);
        }
        double right_peak = mag_db[j];
        for (size_t k = j + 1; k <= std::min(n - 1, j + static_cast<size_t>(peak_radius)); ++k) {
            right_peak = std::max(right_peak, mag_db[k]);
        }
        const double ref_peak = std::min(left_peak, right_peak);
        const double prom = ref_peak - mag_db[j];
        if (prom < min_prominence_db || mag_db[j] > min_notch_depth_db) {
            continue;
        }

        // 3-point parabolic refinement in (bin offset, dB)
        const double y_m = mag_db[j - 1];
        const double y_0 = mag_db[j];
        const double y_p = mag_db[j + 1];
        const double denom = 2.0 * (y_m - 2.0 * y_0 + y_p);
        double delta = 0.0;
        double refined_db = y_0;
        if (std::abs(denom) > 1e-12) {
            delta = std::max(-0.5, std::min(0.5, (y_m - y_p) / denom));
            refined_db = y_0 - 0.25 * (y_m - y_p) * delta;
        }
        const double log2_f = std::log2(freqs_hz[j]) + delta * dlog2;
        const double freq_hz = std::pow(2.0, log2_f);

        // Bandwidth at +3 dB (or half prominence if shallower than 6 dB) above minimum
        const double rise_thresh = std::min(3.0, 0.5 * prom);
        const double bw_level = refined_db + rise_thresh;
        double left_log = log2_f;
        for (int k = static_cast<int>(j) - 1; k >= 0; --k) {
            if (mag_db[k] >= bw_level) {
                const double f_hi = mag_db[k];
                const double f_lo = mag_db[k + 1];
                const double frac = (f_hi > f_lo) ? ((bw_level - f_lo) / (f_hi - f_lo)) : 0.0;
                left_log = std::log2(freqs_hz[k + 1]) - frac * dlog2;
                break;
            }
            if (k == 0) left_log = std::log2(freqs_hz[0]);
        }
        double right_log = log2_f;
        for (size_t k = j + 1; k < n; ++k) {
            if (mag_db[k] >= bw_level) {
                const double f_hi = mag_db[k];
                const double f_lo = mag_db[k - 1];
                const double frac = (f_hi > f_lo) ? ((bw_level - f_lo) / (f_hi - f_lo)) : 0.0;
                right_log = std::log2(freqs_hz[k - 1]) + frac * dlog2;
                break;
            }
            if (k + 1 == n) right_log = std::log2(freqs_hz[n - 1]);
        }

        DetectedMinimum dm;
        dm.freq_hz = freq_hz;
        dm.log2_f = log2_f;
        dm.depth_db = refined_db;
        dm.prominence_db = prom;
        dm.bw_oct = std::max(0.0, right_log - left_log);
        dm.near_boundary = (j <= 3 || j + 4 >= n);
        out.push_back(dm);
    }
    return out;
}

class NotchBranchTracker {
public:
    explicit NotchBranchTracker(double max_jump_oct = 0.50, int max_coast_frames = 8)
        : max_jump_oct_(max_jump_oct), max_coast_frames_(max_coast_frames) {}

    void push_frame(int frame_idx, double time_s, double phase,
                    const std::vector<DetectedMinimum>& dets,
                    double r1_ohms = 0.0, double brightness = 0.0) {
        total_frames_ = std::max(total_frames_, frame_idx + 1);

        std::vector<size_t> active_indices;
        for (size_t i = 0; i < branches_.size(); ++i) {
            if (!branches_[i].closed) active_indices.push_back(i);
        }

        const size_t A = active_indices.size();
        const size_t D = dets.size();
        std::vector<int> match_det_for_act(A, -1);
        std::vector<bool> det_used(D, false);

        if (A > 0 && D > 0) {
            // Compute predicted log2_f for each active branch
            std::vector<double> pred(A);
            for (size_t ai = 0; ai < A; ++ai) {
                const auto& br = branches_[active_indices[ai]];
                const int step = std::max(1, frame_idx - br.last_frame);
                pred[ai] = br.last_log2_f + br.vel_log2_per_frame * static_cast<double>(std::min(step, max_coast_frames_ + 2));
            }

            // Exact min-cost partial assignment for small branch/detection counts
            if (A <= 7 && D <= 7) {
                double best_cost = 1e30;
                std::vector<int> cur(A, -1), best(A, -1);
                std::vector<bool> used(D, false);
                auto search = [&](auto& self, size_t ai, double cost_acc) -> void {
                    if (cost_acc >= best_cost) return;
                    if (ai == A) {
                        best_cost = cost_acc;
                        best = cur;
                        return;
                    }
                    const auto& br = branches_[active_indices[ai]];
                    // Option 1: assign to compatible detection
                    for (size_t di = 0; di < D; ++di) {
                        if (used[di]) continue;
                        const double df = std::abs(dets[di].log2_f - pred[ai]);
                        if (df <= max_jump_oct_) {
                            const double dd = std::abs(dets[di].depth_db - br.last_depth_db);
                            const double c = df + 0.015 * dd;
                            used[di] = true;
                            cur[ai] = static_cast<int>(di);
                            self(self, ai + 1, cost_acc + c);
                            used[di] = false;
                        }
                    }
                    // Option 2: miss/occlude penalty slightly above gate
                    cur[ai] = -1;
                    self(self, ai + 1, cost_acc + max_jump_oct_ + 0.25);
                };
                search(search, 0, 0.0);
                match_det_for_act = best;
                for (int di : best) {
                    if (di >= 0) det_used[static_cast<size_t>(di)] = true;
                }
            } else {
                // Greedy nearest for unusually high detection counts
                struct Pair { double c; size_t ai; size_t di; };
                std::vector<Pair> pairs;
                for (size_t ai = 0; ai < A; ++ai) {
                    for (size_t di = 0; di < D; ++di) {
                        const double df = std::abs(dets[di].log2_f - pred[ai]);
                        if (df <= max_jump_oct_) pairs.push_back({df, ai, di});
                    }
                }
                std::sort(pairs.begin(), pairs.end(), [](const Pair& a, const Pair& b) { return a.c < b.c; });
                for (const auto& p : pairs) {
                    if (match_det_for_act[p.ai] < 0 && !det_used[p.di]) {
                        match_det_for_act[p.ai] = static_cast<int>(p.di);
                        det_used[p.di] = true;
                    }
                }
            }
        }

        // Update matched & unmatched active branches
        for (size_t ai = 0; ai < A; ++ai) {
            auto& br = branches_[active_indices[ai]];
            const int di = match_det_for_act[ai];
            if (di >= 0) {
                const auto& dm = dets[static_cast<size_t>(di)];
                const int step = std::max(1, frame_idx - br.last_frame);
                const double inst_vel = (dm.log2_f - br.last_log2_f) / static_cast<double>(step);
                br.vel_log2_per_frame = (br.obs.size() >= 2) ? (0.65 * inst_vel + 0.35 * br.vel_log2_per_frame) : inst_vel;
                br.prev_log2_f = br.last_log2_f;
                br.last_log2_f = dm.log2_f;
                br.last_depth_db = dm.depth_db;
                br.last_frame = frame_idx;
                br.last_time_s = time_s;
                br.coasting = 0;
                br.obs.push_back({frame_idx, time_s, phase, dm.freq_hz, dm.log2_f, dm.depth_db, dm.prominence_db, dm.bw_oct, dm.near_boundary, r1_ohms, brightness});
            } else {
                // Check if another detection is nearby (branch merge hypothesis)
                for (size_t d_check = 0; d_check < D; ++d_check) {
                    if (std::abs(dets[d_check].log2_f - br.last_log2_f) <= max_jump_oct_) {
                        ++br.merged_events;
                        break;
                    }
                }
                ++br.coasting;
                ++br.missing_obs;
                if (br.coasting > max_coast_frames_) {
                    br.closed = true;
                    if (br.missing_obs >= br.coasting) {
                        br.missing_obs -= br.coasting;  // Trailing misses after final termination aren't gaps
                    }
                }
            }
        }

        // Spawn new branches for unmatched detections
        for (size_t di = 0; di < D; ++di) {
            if (det_used[di]) continue;
            NotchBranch nb;
            nb.id = next_id_++;
            nb.last_frame = frame_idx;
            nb.last_time_s = time_s;
            nb.last_log2_f = dets[di].log2_f;
            nb.prev_log2_f = dets[di].log2_f;
            nb.last_depth_db = dets[di].depth_db;
            nb.obs.push_back({frame_idx, time_s, phase, dets[di].freq_hz, dets[di].log2_f,
                              dets[di].depth_db, dets[di].prominence_db, dets[di].bw_oct, dets[di].near_boundary, r1_ohms, brightness});
            branches_.push_back(std::move(nb));
        }
    }

    std::vector<BranchSummary> summarize(int min_obs = 4, double periodic_period_s = 0.0) const {
        std::vector<BranchSummary> out;
        // Reference first primary branch's minimum-frequency phase for relative phase computation
        double ref_peak_phase = 0.0;
        bool has_ref = false;

        for (const auto& br : branches_) {
            if (static_cast<int>(br.obs.size()) < min_obs) continue;
            BranchSummary s;
            s.branch_id = br.id;
            s.obs_count = static_cast<int>(br.obs.size());
            s.total_frames = std::max(total_frames_, s.obs_count);
            s.first_frame = br.obs.front().frame_index;
            s.last_frame = br.obs.back().frame_index;
            s.missing_obs = br.missing_obs;
            s.merged_events = br.merged_events;
            const int span_frames = std::max(1, br.obs.back().frame_index - br.obs.front().frame_index + 1);
            s.temporal_coverage = std::max(0.0, std::min(1.0,
                static_cast<double>(s.obs_count) / static_cast<double>(std::max(1, s.total_frames))));
            const double span_cont = static_cast<double>(s.obs_count) / static_cast<double>(span_frames);
            const double merge_pen = 1.0 - 0.5 * std::min(1.0, static_cast<double>(s.merged_events) / static_cast<double>(std::max(1, s.obs_count)));
            s.assignment_confidence = std::max(0.0, std::min(1.0, span_cont * merge_pen));
            s.tracking_confidence = s.assignment_confidence;

            std::vector<double> freqs;
            freqs.reserve(br.obs.size());
            double log_sum = 0.0, depth_sum = 0.0, bw_sum = 0.0, det_conf_sum = 0.0;
            s.min_hz = 1e30;
            s.max_hz = 0.0;
            s.min_depth_db = 1e9;
            s.max_depth_db = -1e9;
            int c_low = 0, c_mid = 0, c_high = 0;

            size_t imin_f = 0, imax_f = 0;
            for (size_t k = 0; k < br.obs.size(); ++k) {
                const auto& o = br.obs[k];
                freqs.push_back(o.freq_hz);
                if (o.freq_hz < s.min_hz) { s.min_hz = o.freq_hz; imin_f = k; }
                if (o.freq_hz > s.max_hz) { s.max_hz = o.freq_hz; imax_f = k; }
                log_sum += o.log2_f;
                s.min_depth_db = std::min(s.min_depth_db, o.depth_db);
                s.max_depth_db = std::max(s.max_depth_db, o.depth_db);
                depth_sum += o.depth_db;
                bw_sum += o.bw_oct;
                if (o.near_boundary) ++s.boundary_hits;
                const double prom_q = (o.prominence_db > 0.0) ? std::min(1.0, o.prominence_db / 6.0)
                                                              : std::min(1.0, std::abs(o.depth_db) / 6.0);
                det_conf_sum += prom_q * (o.near_boundary ? 0.75 : 1.0);
                if (o.freq_hz < 300.0) ++c_low;
                else if (o.freq_hz <= 2000.0) ++c_mid;
                else ++c_high;
            }
            const double inv_k = 1.0 / static_cast<double>(br.obs.size());
            s.detection_confidence = std::max(0.0, std::min(1.0, det_conf_sum * inv_k));
            s.geom_mean_hz = std::pow(2.0, log_sum * inv_k);
            s.excursion_oct = (s.min_hz > 0.0) ? std::log2(s.max_hz / s.min_hz) : 0.0;
            s.avg_depth_db = depth_sum * inv_k;
            s.avg_bw_oct = bw_sum * inv_k;
            s.frac_low = c_low * inv_k;
            s.frac_mid = c_mid * inv_k;
            s.frac_high = c_high * inv_k;

            std::sort(freqs.begin(), freqs.end());
            s.median_hz = freqs[freqs.size() / 2];

            // Contiguous-frame velocity & midpoint-dt acceleration (never differentiate across gap/disappearance)
            double prev_vel = 0.0;
            double prev_dt = 0.0;
            bool has_vel = false;
            for (size_t k = 1; k < br.obs.size(); ++k) {
                if (br.obs[k].frame_index - br.obs[k - 1].frame_index != 1) {
                    has_vel = false;
                    continue;
                }
                const double dt = br.obs[k].time_s - br.obs[k - 1].time_s;
                if (dt <= 1e-8) {
                    has_vel = false;
                    continue;
                }
                const double vel = (br.obs[k].log2_f - br.obs[k - 1].log2_f) / dt;
                s.max_vel_oct_s = std::max(s.max_vel_oct_s, std::abs(vel));
                if (has_vel) {
                    const double dt_mid = 0.5 * (prev_dt + dt);
                    const double accel = (vel - prev_vel) / std::max(1e-8, dt_mid);
                    s.max_accel_oct_s2 = std::max(s.max_accel_oct_s2, std::abs(accel));
                }
                prev_vel = vel;
                prev_dt = dt;
                has_vel = true;
            }
            if (periodic_period_s > 0.0 && br.obs.size() >= 3 &&
                br.obs.front().frame_index == 0 && br.obs.back().frame_index == s.total_frames - 1 &&
                (br.obs[1].frame_index == 1) && (br.obs[br.obs.size() - 2].frame_index == s.total_frames - 2)) {
                const double dt_wrap = periodic_period_s - (br.obs.back().time_s - br.obs.front().time_s);
                if (dt_wrap > 1e-8) {
                    const double vel_wrap = (br.obs.front().log2_f - br.obs.back().log2_f) / dt_wrap;
                    s.max_vel_oct_s = std::max(s.max_vel_oct_s, std::abs(vel_wrap));
                    const double dt_prev = br.obs.back().time_s - br.obs[br.obs.size() - 2].time_s;
                    if (dt_prev > 1e-8 && br.obs[1].time_s - br.obs.front().time_s > 1e-8) {
                        const double vel_prev = (br.obs.back().log2_f - br.obs[br.obs.size() - 2].log2_f) / std::max(1e-8, dt_prev);
                        const double dt_next = br.obs[1].time_s - br.obs.front().time_s;
                        const double vel_next = (br.obs[1].log2_f - br.obs.front().log2_f) / std::max(1e-8, dt_next);
                        const double a1 = (vel_wrap - vel_prev) / std::max(1e-8, 0.5 * (dt_prev + dt_wrap));
                        const double a2 = (vel_next - vel_wrap) / std::max(1e-8, 0.5 * (dt_wrap + dt_next));
                        s.max_accel_oct_s2 = std::max(s.max_accel_oct_s2, std::max(std::abs(a1), std::abs(a2)));
                    }
                }
            }

            // Rising vs falling duration asymmetry using actual wrapped phase difference (robust to partial coverage)
            if (imax_f != imin_f) {
                double rise_phase = br.obs[imax_f].phase - br.obs[imin_f].phase;
                rise_phase -= std::floor(rise_phase);
                if (rise_phase > 1e-4 && rise_phase < 1.0 - 1e-4) {
                    const double fall_phase = 1.0 - rise_phase;
                    s.rise_fall_asym = fall_phase / rise_phase;
                }
            }

            // Fundamental phase vs branch frequency modulation via circular correlation
            double cs = 0.0, sn = 0.0;
            for (const auto& o : br.obs) {
                const double ph = 2.0 * 3.14159265358979323846 * o.phase;
                cs += o.log2_f * std::cos(ph);
                sn += o.log2_f * std::sin(ph);
            }
            const double ang = std::atan2(sn, cs) / (2.0 * 3.14159265358979323846);
            if (!has_ref) {
                ref_peak_phase = ang;
                has_ref = true;
                s.rel_phase_cycles = 0.0;
            } else {
                s.rel_phase_cycles = std::remainder(ang - ref_peak_phase, 1.0);
            }

            out.push_back(s);
        }
        return out;
    }

    const std::vector<NotchBranch>& branches() const { return branches_; }

private:
    double max_jump_oct_ = 0.50;
    int max_coast_frames_ = 4;
    int total_frames_ = 0;
    int next_id_ = 1;
    std::vector<NotchBranch> branches_;
};

}  // namespace pico2vibe_analysis
