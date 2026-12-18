"""Render compact M5 scientific plots into docs/regression/m5/.

Usage: python desktop_tools/scripts/plot_m5.py
"""
import csv
from pathlib import Path
import numpy as np
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt


REG_DIR = Path("docs/regression/m5")


def plot_optical_trajectories():
    traj_csv = Path("build/m5/optics_ext_studio_win/selected_trajectories.csv")
    if not traj_csv.exists():
        print("Skipping optical-trajectories.png (no selected_trajectories.csv)")
        return
    with traj_csv.open(newline="", encoding="utf-8") as f:
        rows = list(csv.DictReader(f))

    fig, axes = plt.subplots(1, 3, figsize=(13.5, 4.0), dpi=130)
    # 1. Temp & Brightness across phase @ 1 Hz, 0.85
    sub1 = sorted([r for r in rows if abs(float(r["speed_hz"]) - 1.0) < 0.01 and abs(float(r["intensity"]) - 0.85) < 0.01], key=lambda x: float(x["phase"]))
    ph = [float(r["phase"]) for r in sub1]
    axes[0].plot(ph, [float(r["drive"]) for r in sub1], "--", label="Elec. Drive", alpha=0.8)
    axes[0].plot(ph, [float(r["temp"]) for r in sub1], label="Thermal State T")
    axes[0].plot(ph, [float(r["brightness"]) for r in sub1], label="Brightness B", linewidth=2)
    axes[0].set_title("1 Hz / I=0.85 Optical States")
    axes[0].set_xlabel("LFO Phase (cycles)")
    axes[0].set_ylabel("Normalized Level")
    axes[0].legend(fontsize=8)
    axes[0].grid(True, alpha=0.25)

    # 2. Brightness vs Phase at 0.2, 1.0, 7.0 Hz (asymmetry & compression)
    for sp, col in [(0.2, "#1f77b4"), (1.0, "#ff7f0e"), (7.0, "#d62728")]:
        sub = sorted([r for r in rows if abs(float(r["speed_hz"]) - sp) < 0.01 and abs(float(r["intensity"]) - 0.85) < 0.01], key=lambda x: float(x["phase"]))
        axes[1].plot([float(r["phase"]) for r in sub], [float(r["brightness"]) for r in sub], label=f"{sp} Hz", color=col)
    axes[1].set_title("Heating/Cooling Asymmetry & Compression")
    axes[1].set_xlabel("LFO Phase (cycles)")
    axes[1].set_ylabel("Lamp Brightness")
    axes[1].legend(fontsize=8)
    axes[1].grid(True, alpha=0.25)

    # 3. Four CdS Cell Resistances @ 1 Hz, 0.85
    for idx, label in [(1, "Cell 1 (405k ref)"), (2, "Cell 2 (233k ref)"), (3, "Cell 3 (290k ref)"), (4, "Cell 4 (240k ref)")]:
        axes[2].semilogy(ph, [float(r[f"r{idx}"]) / 1e3 for r in sub1], label=label)
    axes[2].set_title("1 Hz / I=0.85 Cell Resistances")
    axes[2].set_xlabel("LFO Phase (cycles)")
    axes[2].set_ylabel("Resistance (kOhm)")
    axes[2].legend(fontsize=8)
    axes[2].grid(True, which="both", alpha=0.25)

    fig.tight_layout()
    fig.savefig(REG_DIR / "optical-trajectories.png", dpi=130)
    plt.close(fig)


def plot_speed_excursion_and_candidates():
    grid_csv = Path("build/m5/optics_ext_studio_win/extended_grid.csv")
    obj_csv = REG_DIR / "calibration-objectives.csv"
    fig, axes = plt.subplots(1, 2, figsize=(12.0, 4.2), dpi=130)

    if grid_csv.exists():
        with grid_csv.open(newline="", encoding="utf-8") as f:
            grows = [r for r in csv.DictReader(f) if int(r["cell"]) == 1]
        for depth in (0.2, 0.5, 0.8, 1.0):
            sub = sorted([r for r in grows if abs(float(r["intensity"]) - depth) < 0.01], key=lambda x: float(x["speed_hz"]))
            axes[0].semilogx([float(r["speed_hz"]) for r in sub], [float(r["b_mod_depth"]) for r in sub], "o-", label=f"I={depth}")
        axes[0].set_title("Speed vs Brightness Excursion (14x11 Grid)")
        axes[0].set_xlabel("LFO Rate (Hz)")
        axes[0].set_ylabel("Peak-to-Peak Brightness Swing")
        axes[0].legend(fontsize=8)
        axes[0].grid(True, which="both", alpha=0.25)

    if obj_csv.exists():
        with obj_csv.open(newline="", encoding="utf-8") as f:
            orows = list(csv.DictReader(f))
        sel = [r for r in orows if r["candidate_id"] in ("Cand_A_StudioWin", "Cand_B_StudioWin", "Cand_B_FullSpan", "Cand_C1_StudioWin", "Cand_C2_AltStart", "Cand_D_CdS_Fit")]
        x = np.arange(len(sel))
        w = 0.2
        for c in range(4):
            vals = [float(r[f"r{c+1}_err_pct"]) for r in sel]
            axes[1].bar(x + (c - 1.5) * w, vals, width=w, label=f"Cell {c+1}")
        axes[1].axhline(0, color="k", linewidth=0.8)
        axes[1].set_xticks(x)
        axes[1].set_xticklabels([r["candidate_id"].replace("_StudioWin", "") for r in sel], rotation=20, ha="right", fontsize=8)
        axes[1].set_ylabel("Arith. Mean Error vs Table 1 (%)")
        axes[1].set_title("Candidate Calibration Comparison")
        axes[1].legend(fontsize=8)
        axes[1].grid(True, axis="y", alpha=0.25)

    fig.tight_layout()
    fig.savefig(REG_DIR / "optical-speed-excursion.png", dpi=130)
    plt.close(fig)


def plot_sensitivity():
    sens_csv = REG_DIR / "optical-sensitivity.csv"
    if not sens_csv.exists():
        return
    with sens_csv.open(newline="", encoding="utf-8") as f:
        rows = list(csv.DictReader(f))
    names = [r["parameter"] for r in rows]
    s_mean = [float(r["sens_r1_arith_mean"]) for r in rows]
    s_comp = [float(r["sens_fast_slow_ratio"]) for r in rows]
    s_lag = [float(r["sens_lag_cycles"]) for r in rows]

    y = np.arange(len(names))
    fig, axes = plt.subplots(1, 2, figsize=(12.5, 5.0), dpi=130)
    axes[0].barh(y, s_mean, color="#1f77b4")
    axes[0].set_yticks(y)
    axes[0].set_yticklabels(names, fontsize=8)
    axes[0].invert_yaxis()
    axes[0].axvline(0, color="k", lw=0.8)
    axes[0].set_title("Sensitivity of Cell 1 Mean R")
    axes[0].set_xlabel("Normalized Elasticity / Rel. Sensitivity")
    axes[0].grid(True, axis="x", alpha=0.25)

    axes[1].barh(y - 0.18, s_comp, height=0.35, label="Speed Compression (7/0.2 Hz)")
    axes[1].barh(y + 0.18, s_lag, height=0.35, label="1 Hz Lag (cycles)")
    axes[1].set_yticks(y)
    axes[1].set_yticklabels(names, fontsize=8)
    axes[1].invert_yaxis()
    axes[1].axvline(0, color="k", lw=0.8)
    axes[1].set_title("Sensitivity of Dynamics (Compression & Lag)")
    axes[1].set_xlabel("Normalized Elasticity")
    axes[1].legend(fontsize=8)
    axes[1].grid(True, axis="x", alpha=0.25)

    fig.tight_layout()
    fig.savefig(REG_DIR / "optical-sensitivity.png", dpi=130)
    plt.close(fig)


def plot_greybox_bode():
    resp_csv = REG_DIR / "greybox-stage-response.csv"
    if not resp_csv.exists():
        return
    with resp_csv.open(newline="", encoding="utf-8") as f:
        rows = [r for r in csv.DictReader(f) if float(r["sample_rate_hz"]) == 44100.0]

    fig, axes = plt.subplots(2, 2, figsize=(11.5, 7.2), dpi=130)
    axes = axes.ravel()
    titles = {1: "Stage 1 (15 nF)", 2: "Stage 2 (220 nF - 20 Hz clamp)", 3: "Stage 3 (470 pF - 12/15k clamp)", 4: "Stage 4 (4.7 nF)"}
    for st in (1, 2, 3, 4):
        ax = axes[st - 1]
        for lbl, col in [("pub_min", "#2ca02c"), ("pub_mean", "#1f77b4"), ("pub_max", "#d62728")]:
            sub = sorted([r for r in rows if int(r["stage"]) == st and r["resistance_label"] == lbl], key=lambda x: float(x["freq_hz"]))
            fr = [float(r["freq_hz"]) for r in sub]
            ax.semilogx(fr, [float(r["analog_phase_deg"]) for r in sub], "--", color=col, alpha=0.65, label=f"{lbl} analog")
            ax.semilogx(fr, [float(r["prod_phase_deg"]) for r in sub], "-", color=col, linewidth=1.6, label=f"{lbl} prod")
        ax.set_title(titles[st])
        ax.set_xlabel("Frequency (Hz)")
        ax.set_ylabel("Phase (deg)")
        ax.grid(True, which="both", alpha=0.25)
        if st == 2 or st == 3:
            ax.legend(fontsize=7, ncol=2)

    fig.tight_layout()
    fig.savefig(REG_DIR / "greybox-bode-and-clamps.png", dpi=130)
    plt.close(fig)


def plot_notch_trajectories():
    tr_csv = Path("build/m5/notch_traces.csv")
    if not tr_csv.exists():
        return
    with tr_csv.open(newline="", encoding="utf-8") as f:
        rows = list(csv.DictReader(f))

    fig, axes = plt.subplots(1, 2, figsize=(12.2, 4.4), dpi=130)
    configs = [
        ("ref_m41_dp_0.850000", "Ref Cand A (M4.1)", "#1f77b4"),
        ("ref_cand_b_1hz", "Ref Cand B (Fit)", "#2ca02c"),
        ("studio_classic_1hz", "Studio Window (Frozen)", "#ff7f0e"),
    ]
    for cid, label, col in configs:
        sub = [r for r in rows if r["case_id"] == cid]
        branches = sorted(set(r["branch_id"] for r in sub))
        for bi, b in enumerate(branches):
            brows = sorted([r for r in sub if r["branch_id"] == b], key=lambda x: float(x["phase"]))
            ph = [float(r["phase"]) for r in brows]
            fq = [float(r["freq_hz"]) for r in brows]
            dp = [float(r["depth_db"]) for r in brows]
            ls = "-" if float(fq[0]) > 80.0 else ":"
            lbl = f"{label} ({'high' if ls == '-' else 'low'} branch)"
            axes[0].semilogy(ph, fq, linestyle=ls, color=col, linewidth=1.6, label=lbl)
            axes[1].plot(ph, dp, linestyle=ls, color=col, linewidth=1.6, label=lbl)

    axes[0].set_title("Tracked Individual Notch Branches (Freq vs Phase)")
    axes[0].set_xlabel("Optical Phase (cycles)")
    axes[0].set_ylabel("Notch Frequency (Hz)")
    axes[0].legend(fontsize=7)
    axes[0].grid(True, which="both", alpha=0.25)

    axes[1].set_title("Tracked Notch Attenuation (Depth vs Phase)")
    axes[1].set_xlabel("Optical Phase (cycles)")
    axes[1].set_ylabel("Cancellation Depth (dB)")
    axes[1].legend(fontsize=7)
    axes[1].grid(True, alpha=0.25)

    fig.tight_layout()
    fig.savefig(REG_DIR / "notch-trajectories.png", dpi=130)
    plt.close(fig)


def main():
    REG_DIR.mkdir(parents=True, exist_ok=True)
    plot_optical_trajectories()
    plot_speed_excursion_and_candidates()
    plot_sensitivity()
    plot_greybox_bode()
    plot_notch_trajectories()
    print(f"Generated M5 plots in {REG_DIR}")


if __name__ == "__main__":
    main()
