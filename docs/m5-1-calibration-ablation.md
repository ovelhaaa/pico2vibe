# M5.1G — Controlled Optical Calibration Ablation & Scientific Isolation

## 1. Scientific Motivation

M5 Candidate B (`cand_b_m5`) lowered 4-cell Table 1 aggregate resistance error from `85.90%` to `8.82%` on the extended `14x10` Studio window (`0.58..0.98`), **but changed two physically distinct groups of parameters simultaneously**:

1. **Thermal Dynamics (`lampAttack` / `lampRelease`)**: Accelerated from M4.1 `28.8 ms / 86.8 ms` to `24.0 ms / 70.0 ms`.
2. **Operating Region & Region Mapping (`lampBias`, `intensityBias`, `lampDrive`, `regionPower`)**: Shifted from `[0.4200, 0.0400, 1.0000, 3.5000]` to `[0.4237, 0.0537, 0.9725, 2.6280]`.

To isolate how much improvement came from operating-region placement versus `regionPower` nonlinearity versus thermal time constants, M5.1G implements a controlled 6-configuration factorial design using the shared single-source manifest ([optical_calibrations.json](../desktop_tools/calibrations/optical_calibrations.json), verified in [calibration-manifest.csv](regression/m5-1/calibration-manifest.csv) and [calibration-fingerprints.csv](regression/m5-1/calibration-fingerprints.csv)).

---

## 2. Experimental Configurations

| Candidate ID | Nominal Fingerprint | Thermal (`attack / release`) | `lampBias` | `intensityBias` | `lampDrive` | `regionPower` | Design Role |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :--- |
| `cand_a_m41` | `1c529500a2841d8a` | `0.0288 / 0.0868` | `0.4200000` | `0.0400000` | `1.0000000` | `3.5000000` | Frozen M4.1 Studio optical model (**Original A**) |
| `cand_b_m5` | `d562666a076d8ec8` | `0.0240 / 0.0700` | `0.4237000` | `0.0537000` | `0.9725000` | `2.6280000` | Full M5 optimized candidate (**Complete B**) |
| `cand_b_region` | `ff4daeed082e24a9` | `0.0288 / 0.0868` | `0.4237000` | `0.0537000` | `0.9725000` | `2.6280000` | **B_REGION**: Cand B operating region + Cand A thermal |
| `cand_b_thermal` | `448d033304d8f3f7` | `0.0240 / 0.0700` | `0.4200000` | `0.0400000` | `1.0000000` | `3.5000000` | **B_THERMAL**: Cand B thermal + Cand A operating region |
| `cand_b_power` | `0232ebe4f18e2f6a` | `0.0288 / 0.0868` | `0.4200000` | `0.0400000` | `1.0000000` | `2.6280000` | **B_POWER**: `regionPower = 2.6280` only |
| `cand_b_refit` | `67f5eeeec4416ab8` | `0.0288 / 0.0868` | `0.4214146` | `0.0539323` | `0.9713332` | `2.5428810` | **B_REFIT**: Constrained refit holding Cand A thermal fixed |

All experiments preserve production Studio calibration untouched and run under identical deterministic excitation (`seed = 1`, `fs = 44100 Hz`, `Reference` single-lamp LFO excitation). Note also that the M5.1 fix to `m5_optical_id.py` (`ev_search` sample rate `11025 Hz` replacing `4410 -> 8000 Hz` clamp) produced `B_REFIT` cleanly at `2.161%` RMS relative error on `ext_14x10_equal`.

---

## 3. Factorial Results on Extended `14x10` Equal-Weight Grid (`0.58..0.98`, Nominal)

Source: [calibration-ablation.csv](regression/m5-1/calibration-ablation.csv) (`domain = ext_14x10_equal`).

| Candidate | 4-Cell Arith RMS Err | Cell 1 Arith / Geom (kOhm) | `0.2 Hz` B Exc | `7 Hz / 0.2 Hz` B Ratio | `1 Hz` Lamp Lag (cyc) | `1 Hz` Rise/Fall Asym | `1 Hz` R1 Ratio | Static Cascade Notch (Hz) |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| `cand_a_m41` | `85.90%` | `669.59 / 527.13` | `0.6242` | `0.4170` | `0.05371` | `1.1548` | `26.50x` | `316.91` |
| `cand_b_thermal` | `90.97%` | `686.49 / 533.59` | `0.6247` | `0.4887` | `0.04462` | `1.1105` | `27.65x` | `312.97` |
| `cand_b_power` | `10.57%` | `426.59 / 336.15` | `0.5744` | `0.4089` | `0.05372` | `1.1496` | `25.05x` | `516.13` |
| `cand_b_region` | `6.08%` | `410.99 / 324.47` | `0.5660` | `0.4080` | `0.05372` | `1.1490` | `24.43x` | `535.86` |
| `cand_b_m5` | `8.82%` | `420.53 / 328.81` | `0.5665` | `0.4788` | `0.04464` | `1.1064` | `25.63x` | `525.91` |
| `cand_b_refit` | `2.16%` | `391.76 / 310.43` | `0.5572` | `0.4072` | `0.05372` | `1.1485` | `23.65x` | `559.84` |

### 2x2 Factorial Effect Decomposition (`{A, B_REGION, B_THERMAL, B_M5}`)

| 2x2 Effect (`ext_14x10_equal`) | Arith RMS Rel Err | Cell 1 Arith Mean (Ohm) | Slow B Exc (`0.2 Hz`) | Fast/Slow B Ratio (`7 Hz/0.2 Hz`) | `1 Hz` Thermal Lag (cyc) | `1 Hz` Rise/Fall Asym | Cascade Notch (Hz) |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| **Operating Region Main Effect** | **`-80.98%`** | **`-261,206`** | `-0.0582` | `-0.0094` | `+0.000015` | `-0.0050` | **`+215.94 Hz`** |
| **Thermal Timing Main Effect** | **`+3.90%`** | `+12,146` | `+0.00045` | **`+0.0713`** | **`-0.00909`** | **`-0.0434`** | `-6.95 Hz` |
| **2x2 Interaction** | `-2.33%` | `-5,216` | `+0.000019` | `-0.00092` | `-0.0000005` | `+0.0017` | `-6.02 Hz` |

### Key Conclusions from the Factorial Decomposition

1. **Operating-region mapping (`regionPower` + bias/drive) accounts for >100% of the net Table 1 fit improvement (`-80.98%` main effect)**, while `regionPower = 2.6280` **alone (`B_POWER`) captures `87.7%` of the entire error reduction** (dropping RMS error from `85.90%` to `10.57%`, or `-75.33` of `-85.90` percentage points). Additional tuning of `lampBias`, `intensityBias`, and `lampDrive` (`B_REGION`) reduces error a further `4.49` percentage points (`10.57% -> 6.08%`).
2. **Accelerated M5 thermal timing (`24/70 ms`) slightly *worsens* aggregate Table 1 resistance error (`+3.90%` main effect; `B_THERMAL = 90.97%` vs `A = 85.90%`, `B_M5 = 8.82%` vs `B_REGION = 6.08%`)** because faster lamp cooling spends slightly more time at cooler/darker resistances during exponential decay.
3. **Thermal timing exclusively controls dynamic speed-response and asymmetry**: swapping `28.8/86.8 ms -> 24/70 ms` increases the high-speed `7 Hz / 0.2 Hz` brightness retention ratio from `~0.408..0.417` to `~0.479..0.489` (`+0.0713` main effect), reduces `1 Hz` thermal lag from `0.0537` to `0.0446` cycles, and makes pulses more symmetric (`1.15 -> 1.11`). Meanwhile `B_REGION` and `B_REFIT` preserve M4.1's slower lag (`0.0537` cyc), asymmetry (`1.149`), and high-speed rotary compression (`~0.407..0.408`).

![Calibration Ablation](regression/m5-1/calibration-ablation.png)
![Thermal Lag vs Speed](regression/m5-1/thermal-lag-vs-speed.png)
![Candidate Excursion vs Speed](regression/m5-1/candidate-excursion-vs-speed.png)

---

## 4. Fitting Error vs Predictive Validation & Sweep-Mapping Sensitivity

Evaluating the candidates outside the `ext_14x10_equal` fitting grid confirms that **agreement with Table 1 arithmetic means is highly contingent on the assumed knob window and weighting**:

| Evaluation Domain (`nominal=1` except `m21_6x5_varied`) | `cand_a_m41` Err | `cand_b_m5` Err | `cand_b_region` Err | `cand_b_thermal` Err | `cand_b_power` Err | `cand_b_refit` Err |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `ext_14x10_equal` (fitting grid, `0.58..0.98`) | `85.90%` | `8.82%` | `6.08%` | `90.97%` | `10.57%` | `2.16%` |
| `m21_6x5_varied` (`tol=0.012, seed=1`, `0.58..0.98`) | `91.05%` | `12.48%` | `9.33%` | `96.79%` | `14.09%` | `4.28%` |
| `m21_6x5_nominal` (`0.58..0.98`) | `90.19%` | `11.89%` | `8.73%` | `95.90%` | `13.51%` | `3.58%` |
| `ext_14x11_all` (includes `Depth=0`, `0.58..0.98`) | `89.04%` | `10.26%` | `7.72%` | `93.64%` | `12.03%` | `2.61%` |
| `ext_14x10_time_weighted` (slow speeds dominate) | `129.18%` | `31.77%` | `30.53%` | `131.33%` | `36.69%` | `23.44%` |
| `factory_classic` (`0.78 Hz, I=0.76, 0.56..0.96, lag=1.1`) | `156.61%` | `53.09%` | `48.22%` | `164.55%` | `56.58%` | `40.25%` |
| `factory_hendrix` (`0.72 Hz, I=0.88, 0.48..1.00, lag=1.32`) | `222.20%` | `114.34%` | `104.62%` | `235.88%` | `118.07%` | `95.36%` |
| `factory_rotary` (`4.60 Hz, I=0.42, 0.60..0.88, lag=0.55`) | `150.14%` | `40.41%` | `37.76%` | `154.65%` | `40.86%` | `29.46%` |
| `factory_gentle` (`0.55 Hz, I=0.40, 0.62..0.86, lag=0.85`) | `179.97%` | `54.49%` | `53.71%` | `181.32%` | `57.00%` | `44.15%` |
| **`full_span_14x10` (`0.00..1.00`)** | **`607.97%`** | **`604.63%`** | **`593.78%`** | **`618.75%`** | **`607.97%`** | **`598.17%`** |

### Methodological Separation of Fitting vs Predictive Validation
- Matching the four aggregate means on `ext_14x10_equal` is a **within-domain fitting target**, not independent hardware validation.
- On the untouched `0.00..1.00` full sweep span (`full_span_14x10`), **every candidate collapses back to `594%..619%` error** because at `sweep_min = 0.0` (`region = 0`), `driveLo_ = 0`, which drives `b` toward dark megaohm resistances whenever `Intensity` sweeps low — overriding `regionPower` changes (`B_POWER` and `A` are identical `607.97%` at `0..1` because `(0)^p = 0` and `(1)^p = 1` at the endpoints!).
- On out-of-sample factory control points (`factory_classic`, `factory_hendrix`, `factory_rotary`, `factory_gentle`), `B_REGION` and `B_REFIT` consistently outperform `cand_b_m5` on Table 1 proximity by `~2.6..9.7` percentage points (`factory_classic`: `40.25%` vs `48.22%` vs `53.09%` vs M4.1 `156.61%`), **without altering M4.1's lamp thermal lag or asymmetry**.

![Candidate A/B Trajectories](regression/m5-1/candidate-ab-trajectories.png)
