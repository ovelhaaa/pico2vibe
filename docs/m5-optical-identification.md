# M5.3 — Optical Model Identification and Bounded Calibration Experiment

> [!NOTE]
> **M5.1 Update**: An `ev_search` rate clamp (`4410 -> 8000 Hz`) and regularization bug (`x - x0` instead of shared `c_ref`) in `Cand_C1/C2` were fixed (both now converge to the same `2.38%` regularized optimum), authoritative candidates were consolidated into `desktop_tools/calibrations/optical_calibrations.json`, and a controlled 6-candidate thermal vs operating-region factorial ablation (`B_REGION`, `B_THERMAL`, `B_POWER`, `B_REFIT`) was added in [m5-1-calibration-ablation.md](m5-1-calibration-ablation.md).

## 1. Investigation of M4.1 Operating Region (+65% to +110% Mean Error)

Using [optical_id_tool.cpp](../desktop_tools/src/optical_id_tool.cpp) (invoking the exact C++ `OpticalModel` and `EffectLFO`), we reproduced the M2.1 6×5 grid and extended measurements to the full **14 speeds (`0.1..8 Hz`) × 11 intensities (`0.0..1.0`)** grid across both the Studio `Sweep 0.58..0.98` window and the full `0.00..1.00` span ([optical-grid-summary.csv](regression/m5/optical-grid-summary.csv)):

| Weighting / Sweep Window | Cell 1 Mean kOhm (Err) | Cell 2 Mean kOhm (Err) | Cell 3 Mean kOhm (Err) | Cell 4 Mean kOhm (Err) |
| --- | --- | --- | --- | --- |
| DAFx-19 Table 1 (transcribed ref) | 405.0 | 233.0 | 290.0 | 240.0 |
| M2.1 6×5 Studio win (`0.58..0.98`) | 670.3 (+65.5%) | 442.4 (+89.9%) | 560.5 (+93.3%) | 504.0 (+110.0%) |
| Extended 14×10 nonzero (`0.58..0.98`) | 669.6 (+65.3%) | 428.2 (+83.8%) | 542.0 (+86.9%) | 487.9 (+103.3%) |
| Time-weighted 14×10 (`0.58..0.98`) | 792.9 (+95.8%) | 525.5 (+125.5%) | 667.7 (+130.2%) | 618.4 (+157.6%) |
| Harmonic mean (`1/E[G]`, `0.58..0.98`) | 357.9 (-11.6%) | 202.0 (-13.3%) | 246.5 (-15.0%) | 201.3 (-16.1%) |
| Extended 14×10 full span (`0.00..1.00`) | 1902.5 (+369.8%) | 1553.4 (+566.7%) | 1993.7 (+587.5%) | 2212.6 (+821.9%) |

### Root Causes Identified

1. **Jensen's Inequality on `R = 1 / G`**: `OpticalModel::configure()` anchors `measuredMeanResistance` at brightness `b = 0.5`. However, `R(b) = 1/G(b)` is strongly convex across a 200×–670× dark/bright span. Even when geometric/harmonic resistance means sit near Table 1 (`358k` harmonic mean on Cell 1), arithmetic averaging of excursions into high-resistance regions pulls `E[R]` sharply upward (`670k` arithmetic mean vs `527k` geometric mean).
2. **Low Default Operating Center + `regionPower = 3.5`**: Because `lampBias = 0.42` (`< 0.50`) and `region = s^3.5` compresses low `SweepMin` values toward dark states, time-weighted averages at low modulation frequencies dwell near megaohm resistances — escalating to `+370%..+822%` when `Sweep` opens to `0.00..1.00`.
3. **Hidden Weighting Sensitivity**: Shifting from equal trajectory weighting (`+65..+103%`) to time weighting (`+96..+158%`) or full `0..1` span (`+370..+822%`) demonstrates that static comparison against Table 1 depends critically on unknown DAFx-19 speed/intensity voltage distributions.

## 2. Parameter Sensitivity and Identifiability Analysis

Finite-difference elasticities over 15 parameters ([optical-sensitivity.csv](regression/m5/optical-sensitivity.csv)):

- **Average Operating Resistance**: Dominated by `sweepMax` (`-3.88`), `lampBias` (`-3.32`), `sweepMin` (`-2.53`), `ldrCurve` (`+1.70`), `cellSens` (`+1.70`), `intensityBias` (`-1.67`), and `regionPower` (`+1.45`).
- **Motion Dynamics (Speed Compression & Lag)**: Controlled almost exclusively by thermal lamp time constants `lampAttack` (`-0.335` on 7/0.2 Hz excursion ratio; `+0.268` on lag) and `lampRelease` (`-0.483` on speed compression; `+0.621` on lag).
- **Non-Identifiable Parameters**: `ldrAttack` (`+0.007` mean elasticity) and `ldrRelease` (`-0.030`) exert negligible influence on steady aggregate means (`0.000` on slow excursion and lag).
- **Jacobian SVD (4-Cell Log-Mean Matrix vs 10 Core Optical Parameters)**:
  Singular values: **`[9.8852, 0.1290, 0.0058, 0.0001]`** (condition ratio $\sigma_1/\sigma_2 = 76.6$, with a 6-dimensional exact nullspace). Only **1–2 combinations** of operating center and curve skew are weakly identifiable from Table 1 alone.

## 3. Bounded Calibration Candidates (`scipy.optimize` + C++ `OpticalModel`)

Every candidate below was evaluated with the compiled C++ `OpticalModel` at `44100 Hz` ([calibration-candidates.csv](regression/m5/calibration-candidates.csv), [calibration-objectives.csv](regression/m5/calibration-objectives.csv)):

| Candidate | Key Parameters | Cell 1..4 Errors vs Table 1 (%) | RMS Rel Err (%) | Slow Exc (0.2 Hz) | Fast/Slow Ratio | `notch1_est` Hz |
| --- | --- | --- | --- | --- | --- | --- |
| **Cand_A_StudioWin** | Frozen M4.1 (`0.58..0.98`) | +65.3 / +83.8 / +86.9 / +103.3 | 85.90% | 0.624 | 0.417 | 20.0 |
| **Cand_A_FullSpan** | Frozen M4.1 (`0.00..1.00`) | +369.8 / +566.7 / +587.5 / +821.9 | 607.97% | 0.678 | 0.466 | 6.6 |
| **Cand_B_StudioWin** | `lampBias=0.4237`, `intBias=0.0537`, `drive=0.9725`, `regPow=2.628` | +3.85 / +8.11 / +8.79 / +12.43 | **8.83%** | 0.567 | 0.479 | 31.8 |
| **Cand_B_FullSpan** | `lampBias=0.70`, `intBias=0.15`, `drive=0.70`, `regPow=2.50` | +27.6 / +42.8 / +45.2 / +59.2 | 45.12% | 0.850 | 0.548 | 41.7 |
| **Cand_C1_StudioWin** | 9-param bounded fit (Start 1, M5 `x0`-reg baseline; M5.1 shared `c_ref`: `2.38%`) | +3.80 / +8.32 / +9.02 / +12.92 | 9.11% | 0.597 | 0.477 | 32.2 |
| **Cand_C2_AltStart** | 9-param bounded fit (Start 2, M5 `x0`-reg baseline; M5.1 shared `c_ref`: `2.38%`) | +4.72 / +9.89 / +10.70 / +15.16 | 10.78% | 0.613 | 0.460 | 33.4 |
| **Cand_D_CdS_Raw** | Linear CdS law `G(b)=Gd+(Gl-Gd)b^p` | +139.1 / +198.2 / +208.6 / +270.6 | 209.39% | 0.624 | 0.417 | 16.6 |
| **Cand_D_CdS_Fit** | Linear CdS law + operating fit | +3.17 / +10.54 / +12.23 / +18.14 | 12.25% | 0.548 | 0.476 | 38.7 |

### Scientific Conclusions on Identification

1. **Candidate B is the cleanest experimental Reference candidate** (dropping RMS error vs Table 1 nearly 10× from `85.90%` to `8.83%` while changing only the operating region `regionPower: 3.5 -> 2.628` and slightly raising `intensityBias` without overfitting time constants).
2. **Non-Uniqueness Demonstrated by Rank-Deficient SVD & Distinct Timing Solutions (M5.1 Revision)**: In M5, `Cand_C1` (`9.11%`) and `Cand_C2` (`10.78%`) diverged because `optimize_subset` regularized toward each run's `x0` rather than a shared center `c_ref` and searched at `4410 -> 8000 Hz`. After fixing both bugs in M5.1, `Cand_C1_StudioWin` and `Cand_C2_AltStart` converge to the **same** regularized minimum (`2.38%` RMS error, identical params to ~4 sig figs: `lampAttack=0.02496, lampRelease=0.06952, lampGamma=1.5167, ldrCurve=1.0987, regionPower=2.7856`). Fitting time constants to Table 1 summary means remains fundamentally underdetermined, however, as proved by the rank-deficient Jacobian SVD (`[9.8852, 0.1290, 0.0058, 0.0001]`) and distinct unregularized-region minima achieving `2.16%–2.38%` fit (`Cand_B_Refit` with `28.8/86.8 ms` @ `2.16%`, `Cand_B_CorrectedRate` with `24/70 ms` @ `2.18%`, and `Cand_C1/C2` @ `2.38%`).
3. **Candidate D Rejected**: Replacing the log-exponential conductance curve with linear CdS conductance increases Table 1 RMS error (`12.25%` vs `8.83%`) and doubles 1 Hz resistance swing asymmetry (`59.2×` vs `25.6×`).
4. **Studio Path Unchanged**: Because Table 1 alone cannot verify transient waveforms or DAFx-19 control scaling (`Sweep`), M4.1 Studio calibration remains frozen for shipping audio.

![Optical trajectories](regression/m5/optical-trajectories.png)
![Candidate comparison and speed excursion](regression/m5/optical-speed-excursion.png)
![Optical parameter sensitivity](regression/m5/optical-sensitivity.png)
