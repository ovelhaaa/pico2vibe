"""M5.3 Optical Model Identification, Sensitivity & Bounded Calibration.

Uses the compiled C++ `optical_id_tool --mode batch-eval` executable so every
objective evaluation runs the exact C++ OpticalModel + EffectLFO code.

Usage: python desktop_tools/scripts/m5_optical_id.py BUILD_OPTICAL_ID_TOOL OUT_DIR
"""
import csv
import json
import math
from pathlib import Path
import subprocess
import sys
import numpy as np
from scipy.optimize import least_squares

PAPER_MEAN = np.array([405000.0, 233000.0, 290000.0, 240000.0])
PAPER_MIN = np.array([12700.0, 6860.0, 7690.0, 6220.0])
PAPER_MAX = np.array([2790000.0, 2590000.0, 3320000.0, 4160000.0])

MANIFEST_PATH = Path(__file__).resolve().parents[1] / "calibrations" / "optical_calibrations.json"


def load_manifest_candidates(manifest_path: Path = MANIFEST_PATH) -> dict:
    if not manifest_path.exists():
        raise FileNotFoundError(
            f"Missing calibration manifest {manifest_path}; run optical_id_tool --mode manifest-only --export-manifest {manifest_path}"
        )
    data = json.loads(manifest_path.read_text(encoding="utf-8"))
    return {entry["candidate_id"]: entry for entry in data["candidates"]}


def candidate_to_eval_dict(entry: dict, tol_override: float = 0.0) -> dict:
    p = entry["parameters"]
    dom = entry["fitting_domain"]
    return {
        "lampAttack": float(p["lampAttack"]),
        "lampRelease": float(p["lampRelease"]),
        "lampGamma": float(p["lampGamma"]),
        "lampBias": float(p["lampBias"]),
        "intensityBias": float(p["intensityBias"]),
        "lampDrive": float(p["lampDrive"]),
        "ldrAttack": float(p["ldrAttack"]),
        "ldrRelease": float(p["ldrRelease"]),
        "ldrCurve": float(p["ldrCurve"]),
        "regionPower": float(p["regionPower"]),
        "sweepMin": float(dom["sweep_min"]),
        "sweepMax": float(dom["sweep_max"]),
        "cdsFlag": 0,
        "cell0Sens": 1.0,
        "cell0Resp": 1.0,
        "tol": tol_override,
    }


BASELINE = candidate_to_eval_dict(load_manifest_candidates()["cand_a_m41"], tol_override=0.0)

ORDER = [
    "lampAttack", "lampRelease", "lampGamma", "lampBias", "intensityBias", "lampDrive",
    "ldrAttack", "ldrRelease", "ldrCurve", "regionPower", "sweepMin", "sweepMax",
    "cdsFlag", "cell0Sens", "cell0Resp", "tol"
]


class CppOpticalEvaluator:
    def __init__(self, exe_path: Path, sample_rate: int = 44100):
        self.sample_rate = sample_rate
        self.proc = subprocess.Popen(
            [str(exe_path), "--mode", "batch-eval", "--sample-rate", str(sample_rate)],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            bufsize=1,
        )
        self.eval_count = 0

    def eval_dict(self, d: dict) -> dict:
        vals = [d[k] for k in ORDER]
        line = " ".join(str(int(v)) if k == "cdsFlag" else f"{v:.8g}" for k, v in zip(ORDER, vals))
        self.proc.stdin.write(line + "\n")
        self.proc.stdin.flush()
        out = self.proc.stdout.readline()
        if not out:
            err = self.proc.stderr.read()
            raise RuntimeError(f"optical_id_tool EOF: {err}")
        nums = [float(x) for x in out.strip().split(",")]
        self.eval_count += 1
        arith = np.array([nums[0], nums[4], nums[8], nums[12]])
        geom = np.array([nums[1], nums[5], nums[9], nums[13]])
        rmin = np.array([nums[2], nums[6], nums[10], nums[14]])
        rmax = np.array([nums[3], nums[7], nums[11], nums[15]])
        b_mean, slow_exc, fast_slow_ratio, lag_cyc, asym, mid_r_ratio, notch_hz = nums[16:23]
        return {
            "arith": arith,
            "geom": geom,
            "min": rmin,
            "max": rmax,
            "b_mean": b_mean,
            "slow_exc": slow_exc,
            "fast_slow_ratio": fast_slow_ratio,
            "lag_cycles": lag_cyc,
            "asym": asym,
            "mid_r_ratio": mid_r_ratio,
            "notch_hz": notch_hz,
        }

    def close(self):
        if self.proc.stdin:
            self.proc.stdin.close()
        self.proc.wait(timeout=10)


def run_sensitivity(ev: CppOpticalEvaluator, out_csv: Path):
    base = dict(BASELINE)
    r0 = ev.eval_dict(base)
    params = [
        ("lampAttack", 0.002, True),
        ("lampRelease", 0.005, True),
        ("lampGamma", 0.1, True),
        ("lampBias", 0.03, False),
        ("intensityBias", 0.02, False),
        ("lampDrive", 0.05, True),
        ("ldrAttack", 0.0005, True),
        ("ldrRelease", 0.001, True),
        ("ldrCurve", 0.1, True),
        ("regionPower", 0.25, True),
        ("cell0Sens", 0.05, True),
        ("cell0Resp", 0.10, True),
        ("tol", 0.012, False),
        ("sweepMin", 0.03, True),
        ("sweepMax", 0.02, True),
    ]
    rows = []
    jac_cols = []
    jac_names = []
    for name, delta, is_mult in params:
        p_hi = dict(base)
        p_lo = dict(base)
        if name == "tol":
            p_hi[name] = delta
            p_lo[name] = 0.0
            step = delta
        else:
            p_hi[name] = min(1.0, base[name] + delta) if "sweep" in name or name in ("lampBias", "lampDrive") else base[name] + delta
            p_lo[name] = max(1e-4, base[name] - delta) if name not in ("intensityBias",) else base[name] - delta
            step = p_hi[name] - p_lo[name]
        r_hi = ev.eval_dict(p_hi)
        r_lo = ev.eval_dict(p_lo)

        def deriv_log(metric_hi, metric_lo, ref_val):
            d_y = (metric_hi - metric_lo) / step
            if is_mult and abs(base[name]) > 1e-9 and abs(ref_val) > 1e-12:
                return d_y * (base[name] / ref_val)
            elif abs(ref_val) > 1e-12:
                return d_y / ref_val
            return 0.0

        d_r1_arith = deriv_log(r_hi["arith"][0], r_lo["arith"][0], r0["arith"][0])
        d_r1_geom = deriv_log(r_hi["geom"][0], r_lo["geom"][0], r0["geom"][0])
        d_exc = deriv_log(r_hi["slow_exc"], r_lo["slow_exc"], r0["slow_exc"])
        d_comp = deriv_log(r_hi["fast_slow_ratio"], r_lo["fast_slow_ratio"], r0["fast_slow_ratio"])
        d_lag = deriv_log(r_hi["lag_cycles"], r_lo["lag_cycles"], r0["lag_cycles"])
        d_asym = deriv_log(r_hi["asym"], r_lo["asym"], r0["asym"])
        d_rrat = deriv_log(r_hi["mid_r_ratio"], r_lo["mid_r_ratio"], r0["mid_r_ratio"])
        d_notch = deriv_log(r_hi["notch_hz"], r_lo["notch_hz"], r0["notch_hz"])

        # Log-mean vector derivative across 4 cells for identifiability SVD
        col = (np.log(r_hi["arith"] / PAPER_MEAN) - np.log(r_lo["arith"] / PAPER_MEAN)) / step
        if is_mult and abs(base[name]) > 1e-9:
            col = col * base[name]
        if name not in ("tol", "cell0Sens", "cell0Resp", "sweepMin", "sweepMax"):
            jac_cols.append(col)
            jac_names.append(name)

        rows.append([
            name, f"{base[name]:.6g}", f"{step:.6g}", "log_elasticity" if is_mult else "rel_sensitivity_per_unit",
            f"{d_r1_arith:.6f}", f"{d_r1_geom:.6f}", f"{d_exc:.6f}", f"{d_comp:.6f}",
            f"{d_lag:.6f}", f"{d_asym:.6f}", f"{d_rrat:.6f}", f"{d_notch:.6f}"
        ])

    J = np.column_stack(jac_cols)
    _, svals, _ = np.linalg.svd(J, full_matrices=False)
    print("4-cell log-mean Jacobian singular values across 10 core optical params:", [round(float(s), 4) for s in svals])

    with out_csv.open("w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow([
            "parameter", "baseline_value", "step", "normalization",
            "sens_r1_arith_mean", "sens_r1_geom_mean", "sens_slow_brightness_exc",
            "sens_fast_slow_ratio", "sens_lag_cycles", "sens_lamp_asym",
            "sens_1hz_r_ratio", "sens_notch1_est_hz"
        ])
        w.writerows(rows)


def score_candidate(res: dict, vec: np.ndarray, ref_vec: np.ndarray, scales: np.ndarray):
    # Hardware evidence error: Table 1 log arithmetic mean error + hinge range violations (if min > paper_min*4 or max < paper_max*0.25)
    log_mean_err = np.log(res["arith"] / PAPER_MEAN)
    hw_rms_log = float(np.sqrt(np.mean(log_mean_err ** 2)))
    mean_rel = res["arith"] / PAPER_MEAN - 1.0
    hw_rms_rel_pct = float(100.0 * np.sqrt(np.mean(mean_rel ** 2)))
    # Range check against DAFx-19 global min/max (simulated min <= 3*paper_min? No, record exact ratio)
    min_ratio = float(np.mean(res["min"] / PAPER_MIN))
    max_ratio = float(np.mean(res["max"] / PAPER_MAX))
    # Plausibility: brightness excursion at 0.2 Hz >= 0.45 and speed compression (7 Hz / 0.2 Hz) in [0.25, 0.80]
    plaus_pen = float(max(0.0, 0.45 - res["slow_exc"]) ** 2 + max(0.0, res["fast_slow_ratio"] - 0.80) ** 2 + max(0.0, 0.25 - res["fast_slow_ratio"]) ** 2)
    reg_norm = float(np.sqrt(np.mean(((vec - ref_vec) / scales) ** 2))) if len(vec) else 0.0
    return {
        "hw_rms_log": hw_rms_log,
        "hw_rms_rel_pct": hw_rms_rel_pct,
        "min_ratio": min_ratio,
        "max_ratio": max_ratio,
        "plaus_pen": plaus_pen,
        "reg_norm": reg_norm,
        "log_mean_err": log_mean_err,
        "mean_rel": mean_rel,
    }


def optimize_subset(ev: CppOpticalEvaluator, names: list, x0: np.ndarray, x_ref: np.ndarray, lb: np.ndarray, ub: np.ndarray,
                    fixed_overrides: dict, scales: np.ndarray, reg_weight: float = 0.05):
    def unpack(x):
        d = dict(BASELINE)
        d.update(fixed_overrides)
        for n, v in zip(names, x):
            d[n] = float(v)
        return d

    def residual(x):
        d = unpack(x)
        r = ev.eval_dict(d)
        # Fit log arithmetic mean error across 4 cells + weak plausibility/regularization
        e_mean = np.log(r["arith"] / PAPER_MEAN)
        # Soft plausibility: preserve healthy excursion >= 0.55 at 0.2 Hz & keep min R reasonably close to Table 1
        e_exc = max(0.0, 0.55 - r["slow_exc"]) * 2.0
        e_min = 0.15 * np.maximum(0.0, np.log(r["min"] / (2.0 * PAPER_MIN)))
        e_reg = reg_weight * (x - x_ref) / scales
        return np.concatenate([e_mean, [e_exc], e_min, e_reg])

    res = least_squares(residual, x0, bounds=(lb, ub), diff_step=1e-3, max_nfev=80, xtol=1e-6, ftol=1e-6)
    return res.x, unpack(res.x)


def main():
    import argparse
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("pos_args", nargs="*", help="EXE OUT_DIR")
    ap.add_argument("--exe", "--tool", dest="exe_flag", default=None)
    ap.add_argument("--out-dir", dest="out_flag", default=None)
    ns = ap.parse_args()
    if ns.exe_flag and ns.out_flag and not ns.pos_args:
        exe = Path(ns.exe_flag)
        out_dir = Path(ns.out_flag)
    elif len(ns.pos_args) == 2 and not ns.exe_flag and not ns.out_flag:
        exe = Path(ns.pos_args[0])
        out_dir = Path(ns.pos_args[1])
    else:
        raise SystemExit(__doc__)
    out_dir.mkdir(parents=True, exist_ok=True)

    # Search at 11025 Hz (strictly within OpticalModel's supported [8000..384000] Hz range,
    # exact 1/4 of 44100 Hz); verify all candidates at exact 44100 Hz.
    ev_sens = CppOpticalEvaluator(exe, sample_rate=11025)
    ev_search = CppOpticalEvaluator(exe, sample_rate=11025)
    ev = CppOpticalEvaluator(exe, sample_rate=44100)
    try:
        run_sensitivity(ev_sens, out_dir / "optical-sensitivity.csv")

        candidates = []
        obj_rows = []

        def record(cid, desc, domain, d_cal, res, reg_vec=np.array([]), ref_vec=np.array([]), scales=np.array([1.0])):
            sc = score_candidate(res, reg_vec, ref_vec, scales)
            candidates.append([
                cid, desc, domain,
                f"{d_cal['lampAttack']:.8f}", f"{d_cal['lampRelease']:.8f}", f"{d_cal['lampGamma']:.8f}",
                f"{d_cal['lampBias']:.8f}", f"{d_cal['intensityBias']:.8f}", f"{d_cal['lampDrive']:.8f}",
                f"{d_cal['ldrAttack']:.8f}", f"{d_cal['ldrRelease']:.8f}", f"{d_cal['ldrCurve']:.8f}",
                f"{d_cal['regionPower']:.8f}", str(int(d_cal['cdsFlag'])),
                f"{d_cal['sweepMin']:.2f}", f"{d_cal['sweepMax']:.2f}"
            ])
            obj_rows.append([
                cid, domain,
                f"{res['arith'][0]:.1f}", f"{res['arith'][1]:.1f}", f"{res['arith'][2]:.1f}", f"{res['arith'][3]:.1f}",
                f"{100*sc['mean_rel'][0]:.2f}", f"{100*sc['mean_rel'][1]:.2f}", f"{100*sc['mean_rel'][2]:.2f}", f"{100*sc['mean_rel'][3]:.2f}",
                f"{res['geom'][0]:.1f}", f"{res['min'][0]:.1f}", f"{res['max'][0]:.1f}",
                f"{res['slow_exc']:.4f}", f"{res['fast_slow_ratio']:.4f}", f"{res['lag_cycles']:.4f}",
                f"{res['asym']:.4f}", f"{res['mid_r_ratio']:.2f}", f"{res['notch_hz']:.1f}",
                f"{sc['hw_rms_log']:.4f}", f"{sc['hw_rms_rel_pct']:.2f}", f"{sc['plaus_pen']:.5f}", f"{sc['reg_norm']:.4f}"
            ])

        # Candidate A (Frozen M4.1) on both Studio window and full Reference window
        d_a_studio = dict(BASELINE)
        record("Cand_A_StudioWin", "Frozen M4.1 calibration on Studio 0.58..0.98 sweep", "studio_window_0.58_0.98",
               d_a_studio, ev.eval_dict(d_a_studio))

        d_a_full = dict(BASELINE, sweepMin=0.0, sweepMax=1.0)
        record("Cand_A_FullSpan", "Frozen M4.1 calibration on Reference 0.00..1.00 sweep", "full_span_0.00_1.00",
               d_a_full, ev.eval_dict(d_a_full))

        # Candidate B: Minimal operating-region adjustment (bias, intensityBias, lampDrive, regionPower)
        manifest = load_manifest_candidates()
        b_names = ["lampBias", "intensityBias", "lampDrive", "regionPower"]
        b_x0 = np.array([BASELINE[k] for k in b_names])
        b_lb = np.array([0.35, -0.15, 0.70, 1.2])
        b_ub = np.array([0.70, 0.15, 1.0, 5.0])
        b_scales = np.array([0.15, 0.10, 0.15, 1.5])

        # M5 published Cand B loaded from authoritative manifest
        d_b_m5 = candidate_to_eval_dict(manifest["cand_b_m5"], tol_override=0.0)
        record("Cand_B_M5", "M5 Candidate B (0.024/0.070 thermal + published operating fit)", "studio_window_0.58_0.98",
               d_b_m5, ev.eval_dict(d_b_m5),
               np.array([d_b_m5[k] for k in b_names]), b_x0, b_scales)

        # Corrected search-rate refit with 0.024/0.070 thermal
        b_opt_studio, d_b_studio = optimize_subset(
            ev_search, b_names, b_x0, b_x0, b_lb, b_ub,
            {"lampAttack": 0.024, "lampRelease": 0.070, "sweepMin": 0.58, "sweepMax": 0.98},
            b_scales, reg_weight=0.04
        )
        record("Cand_B_CorrectedRate", "Operating-point fit (0.024/0.070) searched at 11025 Hz", "studio_window_0.58_0.98",
               d_b_studio, ev.eval_dict(d_b_studio), b_opt_studio, b_x0, b_scales)

        # M5.1G Constrained B_REFIT: preserve Candidate A thermal constants (0.0288 / 0.0868)
        b_refit_opt, d_b_refit = optimize_subset(
            ev_search, b_names, b_x0, b_x0, b_lb, b_ub,
            {"lampAttack": 0.0288, "lampRelease": 0.0868, "sweepMin": 0.58, "sweepMax": 0.98},
            b_scales, reg_weight=0.04
        )
        record("Cand_B_Refit", "Constrained operating-region refit preserving Cand A thermal (0.0288/0.0868)", "studio_window_0.58_0.98",
               d_b_refit, ev.eval_dict(d_b_refit), b_refit_opt, b_x0, b_scales)
        print("B_REFIT exact params:", {k: float(d_b_refit[k]) for k in b_names})

        b_opt_full, d_b_full = optimize_subset(
            ev_search, b_names, np.array([0.50, 0.04, 1.0, 2.5]), b_x0, b_lb, b_ub,
            {"lampAttack": 0.024, "lampRelease": 0.070, "sweepMin": 0.0, "sweepMax": 1.0},
            b_scales, reg_weight=0.04
        )
        record("Cand_B_FullSpan", "Minimal operating-point fit (bias/region) on Reference 0.00..1.00", "full_span_0.00_1.00",
               d_b_full, ev.eval_dict(d_b_full), b_opt_full, b_x0, b_scales)

        # Candidate C: Multi-parameter physical calibration with 2 starts & FIXED c_ref regularization center
        c_names = ["lampAttack", "lampRelease", "lampGamma", "lampBias", "intensityBias",
                   "ldrAttack", "ldrRelease", "ldrCurve", "regionPower"]
        c_ref = np.array([0.024, 0.070, 1.5, 0.46, 0.04, 0.003, 0.012, 1.2, 3.0])
        c_lb = np.array([0.008, 0.020, 1.0, 0.35, -0.15, 0.001, 0.004, 0.6, 1.2])
        c_ub = np.array([0.060, 0.180, 2.5, 0.70, 0.15, 0.015, 0.040, 2.4, 5.0])
        c_scales = np.array([0.015, 0.040, 0.5, 0.15, 0.10, 0.004, 0.012, 0.6, 1.2])

        c_opt1, d_c1 = optimize_subset(
            ev_search, c_names, c_ref, c_ref, c_lb, c_ub,
            {"sweepMin": 0.58, "sweepMax": 0.98, "lampDrive": 1.0}, c_scales, reg_weight=0.06
        )
        record("Cand_C1_StudioWin", "Bounded multi-param calibration (Start 1) on 0.58..0.98", "studio_window_0.58_0.98",
               d_c1, ev.eval_dict(d_c1), c_opt1, c_ref, c_scales)

        c_start2 = np.array([0.018, 0.090, 1.8, 0.56, 0.08, 0.005, 0.018, 0.95, 2.2])
        c_opt2, d_c2 = optimize_subset(
            ev_search, c_names, c_start2, c_ref, c_lb, c_ub,
            {"sweepMin": 0.58, "sweepMax": 0.98, "lampDrive": 1.0}, c_scales, reg_weight=0.06
        )
        record("Cand_C2_AltStart", "Bounded multi-param calibration (Start 2, shared reg center c_ref)", "studio_window_0.58_0.98",
               d_c2, ev.eval_dict(d_c2), c_opt2, c_ref, c_scales)

        # Candidate D: Alternative CdS linear conductance power law G(b)=Gd+(Gl-Gd)*b^p
        d_raw = dict(BASELINE, cdsFlag=1)
        record("Cand_D_CdS_Raw", "Linear CdS conductance law G(b)=Gd+(Gl-Gd)*b^p with M4.1 params", "studio_window_0.58_0.98",
               d_raw, ev.eval_dict(d_raw))

        d_opt, d_cds_opt = optimize_subset(
            ev_search, b_names, np.array([0.42, 0.04, 1.0, 3.5]), b_x0, b_lb, b_ub,
            {"lampAttack": 0.024, "lampRelease": 0.070, "sweepMin": 0.58, "sweepMax": 0.98, "cdsFlag": 1},
            b_scales, reg_weight=0.04
        )
        record("Cand_D_CdS_Fit", "Linear CdS conductance law + operating-point fit", "studio_window_0.58_0.98",
               d_cds_opt, ev.eval_dict(d_cds_opt), d_opt, b_x0, b_scales)

        with (out_dir / "calibration-candidates.csv").open("w", newline="", encoding="utf-8") as f:
            w = csv.writer(f)
            w.writerow([
                "candidate_id", "description", "sweep_domain",
                "lampAttack", "lampRelease", "lampGamma", "lampBias", "intensityBias", "lampDrive",
                "ldrAttack", "ldrRelease", "ldrCurve", "regionPower", "cdsPowerLaw", "sweepMin", "sweepMax"
            ])
            w.writerows(candidates)

        with (out_dir / "calibration-objectives.csv").open("w", newline="", encoding="utf-8") as f:
            w = csv.writer(f)
            w.writerow([
                "candidate_id", "sweep_domain",
                "r1_arith_ohms", "r2_arith_ohms", "r3_arith_ohms", "r4_arith_ohms",
                "r1_err_pct", "r2_err_pct", "r3_err_pct", "r4_err_pct",
                "r1_geom_ohms", "r1_global_min_ohms", "r1_global_max_ohms",
                "slow_0p2hz_b_excursion", "fast_to_slow_excursion_ratio", "1hz_lag_cycles",
                "1hz_rise_fall_asym", "1hz_r1_ratio", "notch1_est_hz",
                "hw_rms_log_err", "hw_rms_rel_err_pct", "plausibility_penalty", "reg_norm"
            ])
            w.writerows(obj_rows)

        print(f"Completed M5.1 sensitivity & calibration ({ev_sens.eval_count} sens @ 11025 Hz, {ev_search.eval_count} search @ 11025 Hz, {ev.eval_count} verify @ 44100 Hz)")
    finally:
        ev_sens.close()
        ev_search.close()
        ev.close()


if __name__ == "__main__":
    main()
