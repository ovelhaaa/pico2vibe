# M5.2 & M5.4 — Grey-Box Phase Stages and Individual Notch Trajectories

> [!NOTE]
> **M5.1 Update**: Integer block truncation at speeds such as `4.0 Hz` (`55.7%` cycle coverage), Domain A vs Domain B vs Domain C distinctions, separate `temporal_coverage` vs `assignment_confidence`/`detection_confidence` reporting, and the `VIBE_470PF_MAX_CORNER_HZ = 15000 Hz` (`17,875.17 Ohm` LDR floor) documentation correction are documented in [m5-1-validation-hardening.md](m5-1-validation-hardening.md) with recalculated evidence in [regression/m5-1/](regression/m5-1/notch-branch-summary.csv).

## 1. M5.2 Independent Analog Grey-Box Stage Validation

An independent double-precision continuous-time model ([greybox_analog_reference_test.cpp](../desktop_tools/src/greybox_analog_reference_test.cpp)) was derived directly from the BJT splitter nodal equations ($R_{\text{eff}} = 4700 + R_{\text{LDR}}$, $C_{\text{eq}} = \frac{C_p C_{dc}}{C_p + C_{dc}}$, $\omega_0 = \frac{1}{R_{\text{eff}} C_{\text{eq}}}$, $k_e = \frac{C_{dc}}{C_p + C_{dc}}$, $k_c = \frac{C_p}{C_p + C_{dc}}$):

$$H_{\text{analog}}(j\omega) = \frac{(k_e g_e - k_c g_c)\omega_0 - g_c j\omega}{\omega_0 + j\omega}$$

Production coefficients (`greybox_stage_coefficients()` using float32 and `vibe_fast_tan()`) were compared across `44.1 / 48 / 96 / 192 kHz`, all 4 stages (`15 nF, 220 nF, 470 pF, 4.7 nF`), published extrema/means, and `10 kOhm .. 4.7 MOhm` sweeps ([greybox-stage-errors.csv](regression/m5/greybox-stage-errors.csv), [greybox-stage-response.csv](regression/m5/greybox-stage-response.csv), [clamp-impact.csv](regression/m5/clamp-impact.csv)):

### Error Decomposition

1. **Production Numerical Error (`vibe_fast_tan` + float32 vs Exact Double Bilinear at Same $f_c$)**:
   - Stages 1, 2, 4: `< 0.0003 dB` magnitude, `< 0.003 deg` phase.
   - Stage 3 (`470 pF`) up to `12 kHz`: `<= 0.0093 dB` magnitude, `< 0.98 deg` phase.
   - Every digital pole stays strictly inside the unit circle (`|a1| < 0.9995`), and `2048`-sample impulse decays remain finite.
2. **Bilinear Frequency Warping ($H_{\text{bilin}}$ vs $H_{\text{analog}}$, Unclamped)**:
   - Below `2 kHz`, unclamped magnitude error is `< 0.014 dB` on Stage 3 and `< 0.0012 dB` on Stages 1/2/4.
3. **Quantified Impact of Intentional Safeguard Clamps (`20 Hz`, `12 kHz`, `470 pF` 15 kHz R Floor)**:
   - **Stage 2 (`220 nF`)**: Because `1 / (2*pi * 237.7k * 180.3 nF) = 3.71 Hz` (and `0.34 Hz` at `2.59 MOhm`), **Stage 2 hits the `20 Hz` lower corner clamp over virtually the entire DAFx resistance range** (`>= 47 kOhm`). Clamping at `20 Hz` alters the 4-stage cascade by up to **`1.74 dB` / `57.7 deg`** at published mean resistances and **`1.84 dB` / `72.6 deg`** at `pub_max`.
   - **Stage 1 (`15 nF`) & Stage 4 (`4.7 nF`)**: Analog corner drops below `20 Hz` only in dark high-resistance states (`>= 1 MOhm` for Stage 1, `>= 2.2 MOhm` for Stage 4).
   - **Stage 3 (`470 pF`)**: At `pub_min = 7.69 kOhm`, its analog corner is `27.34 kHz` (above Nyquist at `44.1/48 kHz`, sub-Nyquist at `96/192 kHz`). Both the `VIBE_LIMIT_470PF_STAGE` `15 kHz` resistance floor and the `12 kHz` upper clamp cap it to `~11.88–12.00 kHz`, shifting the high-frequency chorus cancellation notch at that extreme bright endpoint by **`-2.62 oct` at `44.1 kHz`**, `-0.74 oct` at `96 kHz`, and `-0.59 oct` at `192 kHz`.

> **Retained Safeguard Decision**: Production clamps are retained pending further M5.x stability checks because `20 Hz` clamping prevents ultra-slow (`< 1 Hz`) poles from accumulating sub-sonic DC offsets during rapid modulation, and `12 kHz` prevents phase wrap near Nyquist at 44.1/48 kHz.

![Grey-box Bode and clamps](regression/m5/greybox-bode-and-clamps.png)

## 2. M5.4 Independent Notch Branch Tracking

Previous aggregate notch spans conflated distinct spectral cancellation minima (for example combining a 15 Hz bass minimum and a 1.3 kHz midrange minimum into a single multi-octave figure). [NotchBranchTracker](../desktop_tools/src/notch_branch_tracker.hpp) independently tracks refined local minima (`>= 1.0 dB` prominence over `2048` log bins `10 Hz..20 kHz`) via minimum-cost bipartite matching with coasting across brief crossings/merges (validated independently on 4 synthetic fixtures in `notch_branch_tracking_test`).

Full summary in [notch-branch-summary.csv](regression/m5/notch-branch-summary.csv) and [reference-vs-studio.csv](regression/m5/reference-vs-studio.csv):

| Case (`44.1 kHz`, Nominal) | Low Branch Span (Hz) | Low Geom Mean (Hz) | Low Exc (oct) | Mid/High Branch Span (Hz) | Mid/High Geom Mean (Hz) | Mid/High Exc (oct) | Avg Depth (dB) |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Studio / Ref M4.1 (`0.56..0.96`, `I=0.76`) | 10.8 .. 29.6 | 17.9 | 1.46 | 100.8 .. 1287 | 316.3 | 3.67 | -16.9 |
| Reference Cand A (`0.58..0.98`, `I=0.85`) | 10.8 .. 44.2 | 21.5 | 2.03 | 102.0 .. 2671 | 438.9 | 4.71 | -16.9 |
| Reference Cand B (`0.58..0.98`, `I=0.85`) | 11.4 .. 60.3 | 22.7 | 2.40 | **143.8 .. 3774** | **669.5** | 4.71 | -17.0 |
| Reference Cand C1 (`0.58..0.98`, `I=0.85`) | 11.3 .. 63.8 | 22.8 | 2.50 | 138.9 .. 4023 | 670.1 | 4.86 | -17.0 |
| Reference Cand A Full Span (`0..1`, `I=0.85`) | 10.9 .. 28.9 | 18.6 | 1.41 | 76.4 .. 1231 | 180.0 | 4.01 | -16.8 |

Key observations:
- Lowering aggregate optical resistance from M4.1's `+86%` RMS offset (`Cand A`) to `+8.8%` (`Cand B`) shifts the main audible cancellation branch up by **`+0.61 octaves`** (`439 Hz -> 670 Hz`), expanding midrange/vocal presence (`144..3774 Hz`) without changing the `4.71 oct` sweep span.
- Standard vs High coefficient cadence (`ref_std_1hz` vs `ref_m41_dp_0.85`) agrees within `0.001 Hz` on geometric notch centers under smooth 1 Hz modulation.

![Individual notch trajectories](regression/m5/notch-trajectories.png)
