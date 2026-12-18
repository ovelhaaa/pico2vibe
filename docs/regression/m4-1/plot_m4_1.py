#!/usr/bin/env python3
"""Render M4.1 host phase convergence, block-size invariance, and tempo-ramp plots."""

import csv
import math
from pathlib import Path
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt


ROOT = Path(__file__).resolve().parent


def load_csv(path: Path):
    with path.open(newline="") as f:
        return list(csv.DictReader(f))


def plot_convergence_before_after():
    before = load_csv(ROOT / "phase-convergence-before.csv")
    after = load_csv(ROOT / "phase-convergence-after.csv")

    fig, axes = plt.subplots(1, 2, figsize=(12.0, 4.6), dpi=140)
    styles = {
        "64": ("#2b6cb0", "-", 1.8, "N = 64"),
        "960": ("#2f855a", "--", 1.5, "N = 960"),
        "1920": ("#d69e2e", "-.", 1.6, "N = 1920"),
        "2048": ("#dd6b20", "-", 1.9, "N = 2048"),
        "4096": ("#c53030", "-", 2.1, "N = 4096"),
    }

    # Left: M4 Baseline
    ax = axes[0]
    for bs in ["64", "1920", "2048", "4096"]:
        rows = [r for r in before if r["block_size"] == bs and float(r["elapsed_ms"]) <= 280.0]
        t = [float(r["elapsed_ms"]) for r in rows]
        e = [float(r["phase_err"]) for r in rows]
        color, ls, lw, label = styles[bs]
        ax.plot(t, e, color=color, linestyle=ls, linewidth=lw, marker="o", markersize=2.5 if bs == "64" else 4.0, label=label)
    ax.axhline(0.02, color="#718096", linestyle=":", linewidth=1.2, label="Snap threshold (+0.02)")
    ax.axhline(-0.02, color="#718096", linestyle=":", linewidth=1.2)
    ax.axhline(0.0, color="#1a202c", linewidth=0.8, alpha=0.5)
    ax.set_title("M4 Baseline: Instability for N >= 1920 (48 kHz, tau = 20 ms)")
    ax.set_xlabel("Elapsed time since +0.005 cycle offset (ms)")
    ax.set_ylabel("Phase error (cycles)")
    ax.set_xlim(0, 260)
    ax.set_ylim(-0.024, 0.058)
    ax.grid(True, alpha=0.25)
    ax.legend(fontsize=8, loc="upper left")

    # Right: M4.1 Sample-Continuous Exponential
    ax = axes[1]
    t_ana = [i * 2.0 for i in range(131)]
    e_ana = [0.005 * math.exp(-t / 20.0) for t in t_ana]
    ax.plot(t_ana, e_ana, color="#1a202c", linestyle="-", linewidth=2.4, alpha=0.35, label="Analytical 0.005*exp(-t/20ms)")
    for bs in ["64", "960", "1920", "2048", "4096"]:
        rows = [r for r in after if r["block_size"] == bs and float(r["elapsed_ms"]) <= 260.0]
        t = [float(r["elapsed_ms"]) for r in rows]
        e = [float(r["phase_err"]) for r in rows]
        color, ls, lw, label = styles[bs]
        ax.plot(t, e, color=color, linestyle=ls, linewidth=1.4, marker="o", markersize=2.5 if bs == "64" else 4.5, label=label)
    ax.axhline(0.0, color="#1a202c", linewidth=0.8, alpha=0.5)
    ax.set_title("M4.1 Fixed: Sample-Continuous Exponential Convergence")
    ax.set_xlabel("Elapsed time since +0.005 cycle offset (ms)")
    ax.set_ylabel("Phase error (cycles)")
    ax.set_xlim(0, 260)
    ax.set_ylim(-0.0005, 0.0055)
    ax.grid(True, alpha=0.25)
    ax.legend(fontsize=8, loc="upper right")

    fig.tight_layout()
    fig.savefig(ROOT / "phase-convergence-comparison.png", dpi=140)
    plt.close(fig)


def plot_block_size_invariance():
    summary = [r for r in load_csv(ROOT / "phase-convergence-summary.csv")
               if r["scenario"] in ("primary_48k_120bpm_div0.25", "irregular_48k_120bpm_div0.25")]

    labels = [r["block_pattern"] for r in summary]
    max_err = [float(r["max_err"]) for r in summary]
    overshoot = [float(r["max_overshoot"]) for r in summary]
    res20 = [float(r["abs_dev_20ms"]) if "abs_dev_20ms" in r
             else abs(float(r["residual_20ms"]) - float(r["analytical_20ms"])) for r in summary]
    res100 = [float(r["abs_dev_100ms"]) if "abs_dev_100ms" in r
              else abs(float(r["residual_100ms"]) - float(r["analytical_100ms"])) for r in summary]

    fig, axes = plt.subplots(1, 2, figsize=(12.6, 4.6), dpi=140)
    x = list(range(len(labels)))

    ax = axes[0]
    ax.plot(x, max_err, marker="o", color="#2b6cb0", label="Max |phase_err| (cycles)")
    ax.plot(x, overshoot, marker="s", color="#c53030", label="Max overshoot (cycles)")
    ax.set_xticks(x)
    ax.set_xticklabels(labels, rotation=45, ha="right", fontsize=8)
    ax.set_title("M4.1 Convergence Bounds Across Block Partitions (1..8192 + Irregular)")
    ax.set_ylabel("Cycles")
    ax.set_ylim(-0.0002, 0.0056)
    ax.grid(True, alpha=0.25)
    ax.legend(fontsize=8)

    ax = axes[1]
    exact_zero_y = 2.0e-18
    y20_pos_line = [v if v > 0.0 else float("nan") for v in res20]
    y100_pos_line = [v if v > 0.0 else float("nan") for v in res100]
    x20_zero = [xi for xi, v in zip(x, res20) if v == 0.0]
    x100_zero = [xi for xi, v in zip(x, res100) if v == 0.0]

    ax.plot(x, y20_pos_line, marker="o", color="#2f855a", linewidth=1.6, label="|Residual(20ms) - Analytical| (> 0)")
    ax.plot(x, y100_pos_line, marker="^", color="#805ad5", linewidth=1.6, label="|Residual(100ms) - Analytical| (> 0)")
    if x20_zero:
        ax.scatter(x20_zero, [exact_zero_y] * len(x20_zero), marker="x", s=55, color="#2f855a",
                   zorder=5, label="Exact 0 (20ms evaluated @ t=0ms)")
    if x100_zero:
        ax.scatter(x100_zero, [exact_zero_y] * len(x100_zero), marker="+", s=60, color="#805ad5",
                   zorder=5, label="Exact 0 (100ms)")

    ax.axhline(7.0e-18, color="#718096", linestyle="--", linewidth=1.0, alpha=0.7)
    ax.set_yscale("log")
    ax.set_xticks(x)
    ax.set_xticklabels(labels, rotation=45, ha="right", fontsize=8)
    ax.set_yticks([exact_zero_y, 1e-17, 1e-16, 1e-15, 1e-14])
    ax.set_yticklabels(["0 (exact)", "1e-17", "1e-16", "1e-15", "1e-14"])
    ax.set_title("Deviation from Analytical Exponential Reference")
    ax.set_ylabel("Absolute error vs exp(-t/20ms) (cycles)")
    ax.set_ylim(1.0e-18, 2.0e-14)
    ax.grid(True, which="both", alpha=0.25)
    ax.legend(fontsize=7.5, loc="upper left")

    fig.tight_layout()
    fig.savefig(ROOT / "block-size-invariance.png", dpi=140)
    plt.close(fig)


def plot_tempo_ramps():
    rows = load_csv(ROOT / "tempo-ramp-analysis.csv")
    profiles = [
        ("linear_60_to_180_10s", "60 -> 180 BPM (10s)"),
        ("linear_120_to_240_5s", "120 -> 240 BPM (5s)"),
        ("linear_180_to_60_10s", "180 -> 60 BPM (10s)"),
        ("sinusoidal_120_pm30_10s", "Sinusoidal 120+-30 (10s)"),
        ("m4_90_to_180_1s", "90 -> 180 BPM (1s, 90 BPM/s)"),
    ]
    block_sizes = ["64", "512", "2048", "4096"]

    fig, axes = plt.subplots(1, 2, figsize=(12.0, 4.4), dpi=140)
    for prof_id, label in profiles:
        sub = [r for r in rows if r["profile"] == prof_id]
        by_bs = {r["block_size"]: r for r in sub}
        xs = [int(bs) for bs in block_sizes]
        axes[0].plot(xs, [float(by_bs[bs]["vs_ref_a_db"]) for bs in block_sizes], marker="o", label=label)
        axes[1].plot(xs, [float(by_bs[bs]["vs_ref_b_db"]) for bs in block_sizes], marker="s", label=label)

    for ax, title in [
        (axes[0], "Tempo Ramp Diff vs Ref A (Ideal Sample-Continuous)"),
        (axes[1], "Tempo Ramp Diff vs Ref B (Block-Sampled Host BPM)"),
    ]:
        ax.set_xscale("log", base=2)
        ax.set_xticks([64, 512, 2048, 4096])
        ax.set_xticklabels(["64", "512", "2048", "4096"])
        ax.set_xlabel("Host callback block size (samples)")
        ax.set_ylabel("Relative RMS difference (dB)")
        ax.set_title(title)
        ax.grid(True, which="both", alpha=0.25)
        ax.legend(fontsize=8)

    fig.tight_layout()
    fig.savefig(ROOT / "tempo-ramp-tracking.png", dpi=140)
    plt.close(fig)


def main():
    plot_convergence_before_after()
    plot_block_size_invariance()
    plot_tempo_ramps()
    print("Generated plots in", ROOT)


if __name__ == "__main__":
    main()
