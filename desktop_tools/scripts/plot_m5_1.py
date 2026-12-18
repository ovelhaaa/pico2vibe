"""Generate all 8 M5.1 validation, ablation, notch, and spectral plots cleanly."""
import csv
from collections import defaultdict
from pathlib import Path
import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

REPO_ROOT = Path(__file__).resolve().parents[2]
REG_DIR = REPO_ROOT / "docs" / "regression" / "m5-1"
NOTCH_TRACES = REPO_ROOT / "build" / "m5-1" / "notch_traces.csv"
SPEED_SWEEP_DIR = REPO_ROOT / "build" / "m5-1" / "speed_sweep"

COLORS = {
    "cand_a_m41": "#1f77b4",
    "cand_b_m5": "#d62728",
    "cand_b_region": "#2ca02c",
    "cand_b_thermal": "#ff7f0e",
    "cand_b_power": "#9467bd",
    "cand_b_refit": "#17becf",
}
LABELS = {
    "cand_a_m41": "A (Orig M4.1)",
    "cand_b_m5": "B (M5 Full)",
    "cand_b_region": "B_REGION",
    "cand_b_thermal": "B_THERMAL",
    "cand_b_power": "B_POWER",
    "cand_b_refit": "B_REFIT",
}


def load_csv(path: Path):
    with open(path, newline="", encoding="utf-8") as f:
        return list(csv.DictReader(f))


def plot_cycle_coverage():
    rows = [r for r in load_csv(REG_DIR / "cycle-coverage-before-after.csv") if r["n_frames"] == "192"]
    labels = [f"{int(r['sample_rate_hz'])//1000}k/{r['rate_hz']}Hz" for r in rows]
    before = [float(r["before_cycle_coverage"]) * 100.0 for r in rows]
    after = [float(r["after_cycle_coverage"]) * 100.0 for r in rows]

    x = np.arange(len(labels))
    w = 0.38
    fig, ax = plt.subplots(figsize=(11.5, 4.8))
    ax.bar(x - w / 2, before, w, label="M5 Truncated Step-Blocks", color="#e07a5f")
    ax.bar(x + w / 2, after, w, label="M5.1 Sample-Aware Schedule", color="#2a9d8f")
    ax.set_xticks(x)
    ax.set_xticklabels(labels, rotation=30, ha="right", fontsize=9)
    ax.set_ylabel("Cycle Coverage (%)")
    ax.set_ylim(0, 120)
    ax.set_title("M5.1D — Optical Cycle Coverage Before vs After (N=192 frames)")
    ax.grid(axis="y", alpha=0.3)
    ax.legend(loc="upper center", ncol=2, framealpha=0.95)
    for xi, bv, av in zip(x, before, after):
        ax.text(xi - w / 2, bv + 1.2, f"{bv:.1f}%", ha="center", va="bottom", fontsize=7.5, rotation=90)
        ax.text(xi + w / 2, av + 1.2, f"{av:.1f}%", ha="center", va="bottom", fontsize=7.5, rotation=90)
    fig.tight_layout()
    fig.savefig(REG_DIR / "cycle-coverage-before-after.png", dpi=160)
    plt.close(fig)


def plot_candidate_ab_trajectories():
    rows = load_csv(REG_DIR / "optical-trajectory-comparison.csv")
    by_key = defaultdict(list)
    for r in rows:
        by_key[(r["candidate_id"], r["speed_hz"])].append(r)

    fig, axes = plt.subplots(2, 2, figsize=(11.5, 7.6), sharex=True)
    for col, sp_key, sp_label in [(0, "1", "1.0 Hz"), (1, "7", "7.0 Hz")]:
        for cid in ("cand_a_m41", "cand_b_m5", "cand_b_region", "cand_b_refit"):
            pts = sorted(by_key[(cid, sp_key)], key=lambda x: float(x["phase"]))
            if not pts:
                continue
            ph = [float(p["phase"]) for p in pts]
            br = [float(p["brightness"]) for p in pts]
            r1 = [float(p["r1"]) / 1000.0 for p in pts]
            axes[0, col].plot(ph, br, color=COLORS[cid], label=LABELS[cid], linewidth=1.8)
            axes[1, col].plot(ph, r1, color=COLORS[cid], label=LABELS[cid], linewidth=1.8)
        axes[0, col].set_title(f"Optical Brightness vs Phase ({sp_label}, Studio Win I=0.85)")
        axes[1, col].set_title(f"Photocell R1 vs Phase ({sp_label})")
        axes[1, col].set_yscale("log")
        axes[1, col].set_xlabel("Oscillator Phase (cycles)")
        for row_i in (0, 1):
            axes[row_i, col].grid(True, alpha=0.3)
    axes[0, 0].set_ylabel("Lamp Brightness (0..1)")
    axes[1, 0].set_ylabel("R1 Resistance (kOhm, log)")
    axes[0, 0].legend(fontsize=8.5, loc="upper right")
    fig.tight_layout()
    fig.savefig(REG_DIR / "candidate-ab-trajectories.png", dpi=160)
    plt.close(fig)


def plot_calibration_ablation():
    rows = load_csv(REG_DIR / "calibration-ablation.csv")
    cids = ["cand_a_m41", "cand_b_thermal", "cand_b_power", "cand_b_region", "cand_b_m5", "cand_b_refit"]
    dom_ext = {r["candidate_id"]: r for r in rows if r["row_type"] == "candidate" and r["domain"] == "ext_14x10_equal"}
    dom_m21 = {r["candidate_id"]: r for r in rows if r["row_type"] == "candidate" and r["domain"] == "m21_6x5_varied"}
    dom_fac = {r["candidate_id"]: r for r in rows if r["row_type"] == "candidate" and r["domain"] == "factory_classic"}

    x = np.arange(len(cids))
    w = 0.26
    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(12.0, 4.9))
    for i, (dom, lbl, clr) in enumerate([
        (dom_ext, "Extended 14x10", "#264653"),
        (dom_m21, "M2.1 6x5 (varied)", "#2a9d8f"),
        (dom_fac, "Factory Classic", "#e76f51"),
    ]):
        vals = [float(dom[c]["hw_rms_rel_err_pct"]) for c in cids]
        ax1.bar(x + (i - 1) * w, vals, w, label=lbl, color=clr)
    ax1.set_xticks(x)
    ax1.set_xticklabels([LABELS[c] for c in cids], rotation=22, ha="right", fontsize=8.5)
    ax1.set_ylabel("4-Cell Table 1 RMS Relative Error (%)")
    ax1.set_title("M5.1G — Resistance Fit Error Across Calibration Arms")
    ax1.grid(axis="y", alpha=0.3)
    ax1.legend(fontsize=8.5)

    fs_vals = [float(dom_ext[c]["fast_slow_b_ratio"]) for c in cids]
    notch_vals = [float(dom_ext[c]["cascade_chorus_notch_hz"]) for c in cids]
    ax2_twin = ax2.twinx()
    b1 = ax2.bar(x - 0.18, notch_vals, 0.36, label="Principal Notch (Hz)", color="#457b9d")
    b2 = ax2_twin.bar(x + 0.18, fs_vals, 0.36, label="7 Hz / 0.2 Hz Excursion Ratio", color="#f4a261")
    ax2.set_xticks(x)
    ax2.set_xticklabels([LABELS[c] for c in cids], rotation=22, ha="right", fontsize=8.5)
    ax2.set_ylabel("Geometric-Mean Chorus Notch (Hz)")
    ax2_twin.set_ylabel("High-Speed / Slow Brightness Ratio")
    ax2.set_ylim(0, 680)
    ax2_twin.set_ylim(0, 0.62)
    ax2.set_title("Center Notch vs Dynamic Excursion Retention")
    ax2.grid(axis="y", alpha=0.3)
    ax2.legend([b1, b2], ["Principal Notch (Hz)", "7 Hz / 0.2 Hz Excursion"], loc="upper left", fontsize=8.5)
    fig.tight_layout()
    fig.savefig(REG_DIR / "calibration-ablation.png", dpi=160)
    plt.close(fig)


def plot_notch_trajectories():
    rows = load_csv(NOTCH_TRACES)
    by_case_br = defaultdict(list)
    for r in rows:
        by_case_br[(r["case_id"], int(r["branch_id"]))].append(r)

    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(12.0, 5.0), sharey=True)
    for ax, rate_tag, title in [
        (ax1, "_1hz", "Primary Upper Notch Trajectory (1.0 Hz, Complete Cycle)"),
        (ax2, "_7hz", "Primary Upper Notch Trajectory (7.0 Hz, Complete Cycle)"),
    ]:
        for cid in ("cand_a_m41", "cand_b_m5", "cand_b_region", "cand_b_refit"):
            case = f"ablation_{cid}{rate_tag}"
            # Select primary upper branch (>100 Hz geometric mean)
            cand_branches = [(bid, pts) for (cid_k, bid), pts in by_case_br.items() if cid_k == case]
            upper = max(cand_branches, key=lambda kv: np.median([float(p["freq_hz"]) for p in kv[1]]))
            pts = sorted(upper[1], key=lambda p: float(p["phase"]))
            ax.plot([float(p["phase"]) for p in pts], [float(p["freq_hz"]) for p in pts],
                    color=COLORS[cid], label=LABELS[cid], linewidth=1.8)
        ax.set_yscale("log")
        ax.set_xlabel("Cycle Phase (cycles)")
        ax.set_title(title)
        ax.grid(True, which="both", alpha=0.3)
    ax1.set_ylabel("Notch Frequency (Hz, log)")
    ax1.legend(fontsize=8.5, loc="upper right")
    fig.tight_layout()
    fig.savefig(REG_DIR / "notch-trajectories-m5-1.png", dpi=160)
    plt.close(fig)


def load_speed_sweep_summary(cid: str):
    rows = load_csv(SPEED_SWEEP_DIR / cid / "extended_grid.csv")
    # Filter Cell 1 and Intensity 0.8 (closest to classic I=0.78..0.85)
    pts = defaultdict(list)
    for r in rows:
        if r["cell"] == "1" and abs(float(r["intensity"]) - 0.8) < 1e-4:
            pts[float(r["speed_hz"])].append(r)
    speeds = sorted(pts.keys())
    if len(speeds) != 14 or any(len(v) != 1 for v in pts.values()):
        raise ValueError(f"Incomplete speed sweep for {cid}")
    lags = [float(pts[s][0]["lamp_lag_cycles"]) for s in speeds]
    b_exc = [float(pts[s][0]["b_mod_depth"]) for s in speeds]
    return speeds, lags, b_exc


def plot_speed_sweeps():
    cids = ["cand_a_m41", "cand_b_m5", "cand_b_region", "cand_b_thermal", "cand_b_refit"]
    summaries = {cid: load_speed_sweep_summary(cid) for cid in cids}
    fig1, ax1 = plt.subplots(figsize=(8.6, 4.8))
    fig2, ax2 = plt.subplots(figsize=(8.6, 4.8))
    for cid in cids:
        sp, lags, b_exc = summaries[cid]
        ls = "--" if cid in ("cand_b_region", "cand_b_thermal") else "-"
        ax1.plot(sp, lags, marker="o", markersize=4, linestyle=ls, color=COLORS[cid], label=LABELS[cid])
        ax2.plot(sp, b_exc, marker="o", markersize=4, linestyle=ls, color=COLORS[cid], label=LABELS[cid])
    ax1.set_xscale("log")
    ax1.set_xlabel("LFO Speed (Hz, log)")
    ax1.set_ylabel("Lamp Thermal Phase Lag (cycles)")
    ax1.set_title("Thermal Phase Lag vs Modulation Speed (Studio Window, I=0.80)")
    ax1.grid(True, which="both", alpha=0.3)
    ax1.legend(fontsize=8.5)
    fig1.tight_layout()
    fig1.savefig(REG_DIR / "thermal-lag-vs-speed.png", dpi=160)
    plt.close(fig1)

    ax2.set_xscale("log")
    ax2.set_xlabel("LFO Speed (Hz, log)")
    ax2.set_ylabel("Brightness Peak-to-Peak Excursion")
    ax2.set_title("Optical Excursion Compression vs Speed (Studio Window, I=0.80)")
    ax2.grid(True, which="both", alpha=0.3)
    ax2.legend(fontsize=8.5)
    fig2.tight_layout()
    fig2.savefig(REG_DIR / "candidate-excursion-vs-speed.png", dpi=160)
    plt.close(fig2)


def plot_frozen_and_spectral():
    f_rows = load_csv(REG_DIR / "frozen-response.csv")
    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(11.5, 4.8))
    for cid in ("cand_a_m41", "cand_b_m5", "cand_b_refit"):
        pts = sorted(
            [r for r in f_rows if r["measurement_mode"] == "frozen_linear_impulse" and r["calibration_id"] == cid],
            key=lambda x: float(x["target_phase"]),
        )
        ph = [float(p["target_phase"]) for p in pts]
        ana = [float(p["analytical_notch_hz"]) for p in pts]
        meas = [float(p["measured_notch_hz"]) for p in pts]
        ax1.scatter(ph, ana, s=64, facecolors="none", edgecolors=COLORS[cid], linewidths=1.8, label=f"{LABELS[cid]} Analytical TF")
        ax1.scatter(ph, meas, s=22, color=COLORS[cid], label=f"{LABELS[cid]} IR FFT")
    ax1.set_yscale("log")
    ax1.set_ylim(30, 1800)
    ax1.set_xlabel("Frozen Optical Phase (cycles)")
    ax1.set_ylabel("Deepest Global Minimum Frequency (Hz, log)")
    ax1.set_title("M5.1F — Frozen Linear IR FFT vs Analytical TF (max err < 0.0005 dB)")
    ax1.grid(True, which="both", alpha=0.3)
    ax1.legend(fontsize=7.5, loc="upper left", ncol=2)

    s_levels = [0.01, 0.10, 0.50]
    for mode_label, var_name, cid, clr, marker in [
        ("Frozen Ref (cand_a)", "reference", "cand_a_m41", "#2a9d8f", "s"),
        ("Frozen Ref (cand_b)", "reference", "cand_b_m5", "#1f77b4", "o"),
        ("Frozen Studio (cand_a)", "studio", "cand_a_m41", "#e76f51", "^"),
        ("Frozen Studio (cand_b)", "studio", "cand_b_m5", "#d62728", "v"),
    ]:
        pts = {
            round(float(r["input_level"]), 3): float(r["thd_db"])
            for r in f_rows
            if r["variant"] == var_name and r["calibration_id"] == cid and r["input_type"] == "sine_440hz"
        }
        ys = [pts[lvl] for lvl in s_levels if lvl in pts]
        xs = [lvl for lvl in s_levels if lvl in pts]
        ax2.plot(xs, ys, marker=marker, color=clr, label=mode_label)
    ax2.set_xscale("log")
    ax2.set_xlabel("Input 440 Hz Sine Amplitude (log)")
    ax2.set_ylabel("THD (dBc)")
    ax2.set_title("Frozen Small-Signal vs Large-Signal THD (Phase=0.25)")
    ax2.grid(True, which="both", alpha=0.3)
    ax2.legend(fontsize=8)
    fig.tight_layout()
    fig.savefig(REG_DIR / "frozen-vs-moving-response.png", dpi=160)
    plt.close(fig)

    sp_rows = [r for r in load_csv(REG_DIR / "spectral-measurement-validation.csv") if r["signal_type"] == "sine_440hz"]
    fig_s, ax_s = plt.subplots(figsize=(11.2, 5.2))
    labels = [f"{r['regime']}\n({r['calibration_id']})" for r in sp_rows]
    floor_db = -165.0
    thd = [max(floor_db, float(r["thd_db"])) for r in sp_rows]
    sb = [max(floor_db, float(r["sideband_db"])) for r in sp_rows]
    thdn = [max(floor_db, float(r["thd_n_db"])) for r in sp_rows]
    x = np.arange(len(labels))
    w = 0.26
    ax_s.bar(x - w, [v - floor_db for v in thd], w, bottom=floor_db, label="Harmonic THD (dBc)", color="#d62728")
    ax_s.bar(x, [v - floor_db for v in sb], w, bottom=floor_db, label="LFO Sidebands (dBc)", color="#1f77b4")
    ax_s.bar(x + w, [v - floor_db for v in thdn], w, bottom=floor_db, label="Residual THD+N (dBc)", color="#7f7f7f")
    ax_s.axhline(-90.0, color="#555555", linestyle="--", linewidth=0.9, alpha=0.7, label="Linearity Reference (-90 dBc)")
    ax_s.set_xticks(x)
    ax_s.set_xticklabels(labels, rotation=28, ha="right", fontsize=8)
    ax_s.set_ylim(floor_db, 16)
    ax_s.set_ylabel("Level Relative to Fundamental (dBc, from -165 dBc floor)")
    ax_s.set_title("M5.1H — Harmonic Distortion vs Modulation Sidebands (440 Hz, df=0.084 Hz)")
    ax_s.grid(axis="y", alpha=0.3)
    ax_s.legend(fontsize=8.5, loc="upper left", ncol=2)
    fig_s.tight_layout()
    fig_s.savefig(REG_DIR / "sidebands-vs-distortion.png", dpi=160)
    plt.close(fig_s)


def main():
    REG_DIR.mkdir(parents=True, exist_ok=True)
    plot_cycle_coverage()
    plot_candidate_ab_trajectories()
    plot_calibration_ablation()
    plot_notch_trajectories()
    plot_speed_sweeps()
    plot_frozen_and_spectral()
    print(f"Generated 8 M5.1 plots in {REG_DIR}")


if __name__ == "__main__":
    main()
