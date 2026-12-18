# M5 Scientific Summary — Calibration & Reference Architecture

## 1. Branch Basis and Scope

M5 (`codex/m5-scientific-reference-architecture`) branches from the latest M4.1 stabilization commit (`8e74c8f195e892381f787d34e20ab5c74b5e6812`), as `origin/main` (`19288ee`) had not yet merged M4.1. Consequently, the M5 branch preserves all M4.1 host phase-convergence, tempo-ramp, and real-time safety fixes alongside M5 changes.

This milestone establishes an internal, selectable `ProcessingVariant::Reference` path inside `src/dsp/vibe_core.hpp` alongside the unchanged production `ProcessingVariant::Studio` default, and systematically evaluates grey-box stage discretization, optical operating-region calibration, independent spectral notch branches, factory analysis profile mapping, and controlled A/B comparison tools.

---

## 2. Evidence Epistemology (Strict Separation of Evidence Tiers)

| Evidence Tier | Items in M5 | Verification Status |
| :--- | :--- | :--- |
| **1. Corroborated Primary / Technical Literature** | Shin-ei Uni-Vibe topology (single incandescent bulb + 4 CdS photocells + 4 asymmetric RC phase stages: `15 nF`, `220 nF`, `470 pF`, `4.7 nF` + `4.7 kOhm` series leg resistor + `1 uF` coupling; absent global 4-stage feedback loop; Chorus `dry+wet` vs Vibrato `wet-only`); DAFx-19 authorship (Darabundit, Wedelich, Bischoff, Birmingham 2019) and measurement grid design (`14` speeds x `11` intensities, `64` phase samples/cycle). | Corroborated via `search_web` against DAFx/published Uni-Vibe circuit analyses (R.G. Keen GeoFex, schematics). |
| **2. Repository-Transcribed Data (Unverified Directly Against PDF)** | DAFx-19 Table 1 CdS resistance constraints (`Cell 1: 405000 / 12700 / 2790000`, `Cell 2: 233000 / 6860 / 2590000`, `Cell 3: 290000 / 7690 / 3320000`, `Cell 4: 240000 / 6220 / 4160000` ohms; suspected duplicated label `2` on Cell 4 row); emitter gains `[1.01, 0.98, 0.97, 0.95]` and collector gains `[1.11, 1.09, 1.10, 1.09]`. | **Direct PDF download of `https://www.dafx.de/paper-archive/2019/DAFx2019_paper_31.pdf` timed out locally (`TimeoutError`).** Treated explicitly as repository-transcribed from `kDafxCells` and `docs/m2-1-optical-calibration.md`. |
| **3. Independently Derived Analytical Results** | Double-precision continuous-time `s`-domain derivation of the asymmetrical RC lattice (`greybox_analog_reference_test`), bilinear prewarp/Bode error decomposition, Jacobian singular values `[9.8852, 0.1290, 0.0058, 0.0001]` for aggregate-mean optimization. | Independently derived from circuit transfer equations in `desktop_tools/src/greybox_analog_reference_test.cpp` and `desktop_tools/scripts/m5_optical_id.py`. |
| **4. Controlled Simulation Results** | 14x11 and 14x10 optical sweeps (`optical_id_tool`), finite-difference parameter sensitivities, 4-stage cascade clamp deltas, multi-branch notch tracking (`notch_branch_analysis`), controlled synthetic A/B metrics (`m5_audio_compare`), Studio vs M4.1 bit-identical regression (`192` WAV renders), CPU/memory benchmarks. | Directly executed and measured on M5 C++ code; dependent on the repository model assumptions. |
| **5. Calibration Hypotheses** | `Cand_B_StudioWin`, `Cand_C1_StudioWin`, `Cand_C2_AltStart`, `Cand_D_CdS_Raw/Fit` tested on `0.58..0.98` and `0.00..1.00` sweep windows. | Evaluated offline against aggregate DAFx-19 constraints (`source-constraints.csv`); non-unique because only 4 aggregate means are available (`rank << dof`). |
| **6. Musical & Safeguarding Choices** | `Studio` stereo lamp offset, Drift, stereo width/focus, wet energy compensation, adaptive auto-level, creative global feedback, hiss/tone/clarity, and shared `20 Hz` / `12 kHz` / `VIBE_470PF_MAX_CORNER_HZ = 15000 Hz` (~`17.88 kOhm` Stage 3 LDR floor) numerical/musical clamps. | Intentionally preserved in `Studio`; isolated or omitted in raw `Reference` (with external `VibeOutputConditioner` safety selectable separately). |
| **7. Remaining Uncertainties** | Exact DAFx-19 speed panel Hz values, exact potentiometer resistance-to-intensity taper, trajectory weighting/sample counts, raw hardware time-domain LDR curves, subjective listening preference (no human listening performed). | Cannot be resolved without direct access to the DAFx-19 PDF/dataset and physical hardware bench measurements. |

---

## 3. Summary of Key Technical Findings

### 3.1 Studio Preservation & Reference Architecture ([m5-reference-architecture.md](m5-reference-architecture.md))
- `ProcessingVariant` (`Studio` default, `Reference` internal) separates circuit-oriented single-lamp 4-cell Reference modeling from creative Studio processing (`studio_process_wet`, `studio_output_gain`, stereo offset, Drift, feedback, hiss, clarity) without changing VST3, WASM, or RP2350 production defaults.
- Comparing frozen M4.1 baseline (`build/m5/before`) vs M5 (`build/m5/after`) across all 12 factory presets, Standard and High quality: **0 changed metrics and 0 changed WAVs out of 96+96 WAVs** (`192` rows in `docs/regression/m5/factory-regression.csv`), and **identical parameter manifest** (`docs/regression/m5/parameter-manifest.csv`).

### 3.2 Grey-Box Stage Validation & Clamp Quantification ([clamp-impact.csv](regression/m5/clamp-impact.csv), [greybox-stage-errors.csv](regression/m5/greybox-stage-errors.csv))
- Away from clamps, production `float` bilinear coefficients using `vibe_fast_tan()` match the independently derived double-precision bilinear analog reference within **< 0.0094 dB** magnitude error across tested resistance values (`10 kOhm` to `4.7 MOhm`) and sample rates (`44.1`–`192 kHz`).
- **Intentional clamps dominate model deviation from the continuous-time analog RC prototype**:
  - **20 Hz lower corner-frequency floor** (`clamp_reason = 20hz_floor`): Affects Stage 2 (`220 nF`) across its nominal operating region (`>= 47 kOhm`, including `pub_mean = 233 kOhm` where analog `fc = 3.713 Hz`), introducing up to **1.737 dB magnitude / 57.69 deg phase** delta at `pub_mean` and **1.837 dB / 72.59 deg** at `pub_max = 2.59 MOhm`. Also clamps Stage 1 (`15 nF`) above `1 MOhm` (`3.85 Hz` analog at `2.79 MOhm`) and Stage 4 (`4.7 nF`) at `4.16 MOhm` (`8.17 Hz` analog).
  - **12 kHz ceiling + `VIBE_470PF_MAX_CORNER_HZ = 15000 Hz` (`17,875.17 Ohm` derived LDR floor; `23,532.22 Ohm` effective floor at `12 kHz` clamp using `C_eq = 469.78 pF`)**: Affects Stage 3 (`470 pF`) at low resistances (`<= 23.5 kOhm`; at `pub_min = 7.69 kOhm`, analog `fc = 27.34 kHz` is clamped to `11.88 kHz` at `44.1 kHz` and `11.99 kHz` at `96 kHz`), shifting the upper chorus notch cancellation by **`-2.616` octaves** (`44.1 kHz`) / **`-0.743` octaves** (`96 kHz`).
  - **Bilinear warping without clamps**: Significant only near Nyquist at `44.1`/`48 kHz` on Stage 3 `7.69 kOhm` (`27.34 kHz -> 21.83 kHz` at `44.1 kHz`).

### 3.3 Optical Model Identification ([m5-optical-identification.md](m5-optical-identification.md), [calibration-objectives.csv](regression/m5/calibration-objectives.csv))
- Reproduced the exact M2.1 discrepancy (`+65.5%, +89.9%, +93.3%, +110.0%`) in `optical_id_tool m21-grid` and audited sensitivity to grid definition (`studio_window 0.58..0.98` vs `full_span 0.00..1.00`) and statistical weighting (cell-1 M4.1 error ranges from `+65.33%` equal-weight nonzero `14x10`, `+95.78%` time-weighted, `-11.63%` harmonic mean `1/E[G]`, to `+369.75%` full-span `0.00..1.00`).
- **Strictly underdetermined inverse problem**: Jacobian SVD across `[lampBias, intensityBias, lampDrive, regionPower]` gives singular values **`[9.8852, 0.1290, 0.0058, 0.0001]`**, confirming that 4 aggregate mean constraints cannot uniquely identify 4+ correlated optical/LDR parameters (plus unmeasured speed/taper mappings).
- **Candidate comparison (`studio_window 0.58..0.98`, arithmetic RMS log/rel error vs M2.1 targets)**:
  - `Cand_A_StudioWin` (frozen M4.1): **85.90% RMS rel error** (`+65.33%`..`+103.31%`).
  - `Cand_B_StudioWin` (minimal operating-point adjustment `lampAttack=0.024, lampRelease=0.070, lampBias=0.4237, intensityBias=0.0537, lampDrive=0.9725, regionPower=2.6280`): **8.83% RMS rel error** (`+3.85%`..`+12.43%`).
  - `Cand_C1_StudioWin` (M5 `9.11%`) vs `Cand_C2_AltStart` (M5 `10.78%`): in M5, `optimize_subset` regularized toward `x0` rather than a shared center `c_ref` at a clamped `8000 Hz` search rate; after fixing shared `c_ref` regularization and `11025 Hz` search in M5.1, `Cand_C1_StudioWin` and `Cand_C2_AltStart` converge to the **same** regularized minimum (`2.38%` RMS error, identical params to ~4 sig figs: `lampAttack=0.02496, lampRelease=0.06952, lampGamma=1.5167, ldrCurve=1.0987, regionPower=2.7856`). Unregularized **non-uniqueness** remains established by the rank-deficient Jacobian SVD and distinct minima achieving ~`2.16%–2.38%` error (`Cand_B_Refit`, `Cand_B_CorrectedRate`, `Cand_C1/C2`).
  - `Cand_D_CdS_Fit` (linear CdS conductance law `G(b)`): **12.25% RMS** but inflates 1 Hz R excursion ratio to `59.22x` (vs `26.50x` for `Cand_A` and `25.63x` for `Cand_B`).
- Because of underdetermination and missing time-domain bench data, **M4.1 calibration remains the production default**, and `Cand_B_StudioWin` is documented only as an offline experimental Reference calibration candidate.

### 3.4 Individual Notch Trajectory Analysis ([m5-spectral-trajectories.md](m5-spectral-trajectories.md), [reference-vs-studio.csv](regression/m5/reference-vs-studio.csv))
- `notch_branch_tracker.hpp` separates true spectral cancellation branches cleanly across synthetic crossings/appearances and frozen full-cycle Reference sweeps.
- At `1 Hz`, `depth = 0.85` (nominal Reference):
  - **Cand A (M4.1 calibration)**: Main mid branch sweeps **`102.0 -> 2671.3 Hz`** (geometric mean `438.9 Hz`, `4.711` octaves, avg depth `-16.93 dB`); low branch sweeps **`10.8 -> 44.2 Hz`** (`2.030` octaves, avg `-21.62 dB`).
  - **Cand B (experimental fit)**: Main mid branch shifts up by **~0.61 octaves** to **`143.8 -> 3773.6 Hz`** (geometric mean `669.5 Hz`, `4.714` octaves, avg `-16.96 dB`); low branch sweeps **`11.4 -> 60.3 Hz`** (`2.400` octaves, avg `-21.66 dB`).

### 3.5 Factory Profile Mapping & Controlled Audio Comparison ([factory-analysis-profiles.csv](regression/m5/factory-analysis-profiles.csv), [audio-comparison.csv](regression/m5/audio-comparison.csv), [m5-listening-protocol.md](m5-listening-protocol.md))
- Fixed `calibration_target()` mismatch in `analysis_main.cpp` using explicit `VibeVoicing`-indexed mapping (`factory_0..factory_11`) proved by `factory_analysis_profile_test`.
- Inspected `desktop_tools/test_audio/chords.wav` (**invalid 2-byte fixture**) and guarded `m5_audio_compare` so invalid/non-WAV inputs are reported and skipped rather than silently processed.
- Across synthetic test signals (`440 Hz` sine, multitone, two-tone IMD, log sweep, frozen impulse, white/pink noise, guitar/chord/bass/Rhodes/pad): nominal Reference outputs `stereo_corr = 1.0`, `mono_fold_db = 0.0 dB`, and much lower harmonic/IMD distortion (`440 Hz` sine THD `-65.86 dB` Reference vs `-23.46 dB` Studio; two-tone IMD `-50.59 dB` Reference vs `-22.27 dB` Studio) due to omitted Studio stereo offset and lighter saturation/feedback paths. **No human listening evaluation was conducted.**

### 3.6 CPU & Memory Footprint ([cpu-summary.csv](regression/m5/cpu-summary.csv), [memory-summary.csv](regression/m5/memory-summary.csv))
- **Studio CPU overhead (5 alternating paired runs vs M4.1 `8e74c8f`)**: median ns/frame changed by **`-8.26%`** (Eco), **`-2.94%`** (Standard), **`-5.12%`** (High) — well below the `< +2%` target. Standalone Reference probe measures `493.63 ns/frame` (Standard) and `1014.03 ns/frame` (High).
- **Memory & Firmware**: `sizeof(OpticalModel) = 1816 B (+0)`, production x64 `sizeof(Vibe) = 6224 B (+0)`, `PICO_ON_DEVICE=1` x64 `sizeof(Vibe) = 6176 B (+8 B)`, **RP2350 ELF static RAM `.bss = 11432 B` (`+4 B` over M4.1 `11428 B`)**, `.text = 98416 B` (`+3752 B`), zero `-Wdouble-promotion` warnings, `0` RT heap allocations.

### 3.7 Verified Build & Test Matrix
- **Desktop Tools CTest**: `21/21` passed (`161.92 s`, [core-tests.log](regression/m5/core-tests.log)).
- **JUCE VST3 & Plugin CTest**: `10/10` passed (`125.46 s`, [juce-tests.log](regression/m5/juce-tests.log)), including `realtime_allocation_test` (`0` heap allocations inside `processBlock`), `host_phase_convergence_test`, and `host_transport_discontinuity_test`.
- **`pluginval` (Strictness Level 8, `--skip-gui-tests`)**: `SUCCESS` (exit code `0`, `--random-seed 0x7f78bbf`, [pluginval.log](regression/m5/pluginval.log)).
- **WASM & RP2350 Firmware**: Emscripten WASM build (`63,840 B` `.wasm`, `15,561 B` `.js`) and ARM32 RP2350 Release build (`108/108` targets, `univibe_rp2350_dma.uf2`, zero `-Wdouble-promotion` warnings) both succeeded; on-device RP2350 timing was not measured (no hardware board attached).

---

## 4. Direct Answers to Milestone Questions (A–H)

**A. Does the original Studio model remain sonically unchanged?**  
Yes. Controlled regression against the M4.1 `8e74c8f` baseline shows `0` changed metrics and `0` changed WAV files across `192` static factory renders (`Standard` and `High`, all 12 presets, `44.1 / 48 / 96 kHz`) and an identical VST parameter manifest.

**B. Is the current M4.1 optical calibration operating in a substantially different region from available hardware evidence?**  
Under the repository-transcribed DAFx-19 Table 1 arithmetic means and equal-weight grid assumptions, yes: M4.1 mean CdS resistances are `+65.3%` to `+103.3%` (non-zero depth `14x10`) or `+65.5%` to `+110.0%` (`m21-grid`) higher than the transcribed Table 1 means (`2.6x` to `4.2x` higher under `full_span 0.00..1.00`), shifting mid-band notch geometry lower (`438.9 Hz` vs `669.5 Hz` geometric mean for Cand B). However, under harmonic-mean (`1/E[G]`) weighting the difference shrinks to `-11.6%`..`-16.1%`, confirming sensitivity to unverified DAFx-19 aggregation details.

**C. Which model parameters most strongly influence the characteristic Uni-Vibe motion?**  
Based on finite-difference elasticity (`docs/regression/m5/optical-sensitivity.csv`): **average resistance and notch placement** are dominated by `sweepMax` (normalized sensitivity `-6.12` on geometric mean R), `lampBias` (`-4.20`), `intensityBias` (`-2.45`), `sweepMin` (`-2.51`), `ldrCurve` (`+1.78`), `cell0Sens` (`+1.78`), and `regionPower` (`+1.49`); **high-speed depth compression and lamp asymmetry/lag** are governed primarily by `lampRelease` (fast/slow ratio elasticity `-0.483`, phase lag `+0.621`, rise/fall asymmetry `+0.189`) and `lampAttack` (fast/slow `-0.335`, lag `+0.268`).

**D. Which parameters are genuinely identifiable from the available measurements?**  
Practically **only one to two effective operating-point directions** (overall mean brightness/resistance level via collinear `lampBias`/`intensityBias`/`lampDrive`/`regionPower`) plus tight external constraints (`C_k`, `R_series`, stage gains if Table 1 holds). Individual lamp/LDR time constants (`lampAttack`, `lampRelease`, `ldrAttack`, `ldrRelease`), exponents (`lampGamma`, `ldrCurve`), and individual taper law shapes are **non-identifiable** from 4 static arithmetic means alone: SVD is `[9.8852, 0.1290, 0.0058, 0.0001]`, and after M5.1 fixed `Cand_C1`/`C2` to share `c_ref` regularization (`2.38%`), distinct time-constant parameterizations still achieve nearly identical `2.16%–2.38%` fits (`Cand_B_Refit` `28.8/86.8 ms` @ `2.16%`, `Cand_B_CorrectedRate` `24/70 ms` @ `2.18%`, `Cand_C1/C2` `24.96/69.52 ms` @ `2.38%`).

**E. Which differences are attributable to creative Studio processing?**  
In controlled synthetic renders (`audio-comparison.csv`), Studio's non-unity stereo correlation (`0.964..0.988` vs `1.000` in nominal Reference), non-zero mono fold-down attenuation, elevated harmonic/IM distortion (`-23.5 dB` vs `-65.9 dB` THD at `440 Hz`), high-frequency tilt/noise floor differences, and dynamic envelope compression stem intentionally from Studio's inter-channel lamp offset, wet mid/side width, adaptive output trim/auto-level, global feedback, hiss, tone/clarity EQ, and nonlinear saturation staging.

**F. Is there sufficient evidence to adopt a revised optical calibration for the experimental Reference path?**  
**Not yet for promotion, and only provisionally for internal experiments.** `Cand_B_StudioWin` lowers the Table 1 aggregate RMS error from `85.90%` to `8.83%` cleanly while keeping physically plausible lamp/LDR ratios, making it a strong internal experimental candidate (`reference_configs.hpp`), but **insufficient for replacing production defaults** until DAFx-19 Table 1 / speed / intensity / weighting conditions and real CdS trajectories are independently verified.

**G. What physical measurements would most improve confidence in the model?**  
(1) Direct verification of the DAFx-19 PDF and dataset (or bench replication on a real Shin-ei/analog Uni-Vibe unit) recording time-domain CdS cell resistances at known panel knob angles, frequencies (`Hz`), and bulb filament voltage/current; (2) explicit step-response measurements to decouple `lampAttack`/`lampRelease` thermal inertia from `ldrAttack`/`ldrRelease` photo-carrier dynamics; (3) audio-band frequency sweeps confirming whether low-resistance `470 pF` behavior near `12–27 kHz` and `220 nF` sub-20 Hz rolloff match real op-amp/transistor-stage bandwidth limits.

**H. Should Reference eventually become a public processing option in the VST3?**  
Only **after** an M5.1/hardware-verification gate: (a) direct hardware time-domain trajectory validation removes the optical non-identifiability ambiguity, (b) double-blind human listening tests (using `generate_listening_pack.py`) confirm musical value and loudness parity expectations, and (c) product/UX scoping decides whether exposing two voicings justifies added VST parameter complexity. Until then, keep `Reference` internal.

---

# M5.1 Update Notice (Validation Hardening):
> For corrected sample-rate/bounds handling, single-source calibration manifest (`optical_calibrations.json`), complete-cycle notch scheduling, factorial optical ablation, sideband-separated distortion metrics, and blind listening tooling, see [m5-1-validation-hardening.md](m5-1-validation-hardening.md), [m5-1-calibration-ablation.md](m5-1-calibration-ablation.md), and [m5-1-listening-guide.md](m5-1-listening-guide.md). Note that M5 metrics above at `4.0 Hz` notch tracking (`55.7%` cycle coverage), moving `Reference` THD/IMD (sideband contamination), M5 `Cand_C1`/`C2` divergence (caused by the old `x - x0` regularization bug before shared `c_ref` converged both to `2.38%`), and external non-44.1 kHz / short-WAV `m5_audio_compare` metrics were superseded in M5.1.

## 5. Reproduction Commands (Updated M5.1 Flags)

```powershell
# 1. Desktop configure, build & full CTest suite (30/30)
cmake -S desktop_tools -B build/m5-1/desktop -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/m5-1/desktop --parallel 4
ctest --test-dir build/m5-1/desktop --output-on-failure

# 2. Optical grid reproduction, sensitivity & ablation
build/m5-1/desktop/optical_id_tool --mode m21-grid --out-dir build/m5-1 # writes m21_repro.csv
python desktop_tools/scripts/m5_optical_id.py --tool build/m5-1/desktop/optical_id_tool.exe --out-dir build/m5-1/optics_id

# 3. Grey-box analog validation & individual notch branch analysis
build/m5-1/desktop/greybox_analog_reference_test --export-dir docs/regression/m5
build/m5-1/desktop/notch_branch_analysis --out-csv docs/regression/m5-1/notch-branch-summary.csv --confidence-csv docs/regression/m5-1/notch-tracking-confidence.csv --coverage-csv docs/regression/m5-1/cycle-coverage-before-after.csv --trace-csv build/m5-1/notch_traces.csv
# Note: docs/regression/m5/reference-vs-studio.csv preserves the frozen M5 table; M5.1 outputs docs/regression/m5-1/notch-branch-summary.csv.

# 4. Controlled A/B comparison, blind listening pack & plots
build/m5-1/desktop/m5_audio_compare --out-csv docs/regression/m5-1/audio-comparison.csv --levels-csv docs/regression/m5-1/listening-levels.csv --frozen-csv docs/regression/m5-1/frozen-response.csv --spectral-csv docs/regression/m5-1/spectral-measurement-validation.csv
python desktop_tools/scripts/generate_listening_pack.py --exe build/m5-1/desktop/m5_audio_compare.exe --out-dir build/m5-1/listening_pack --blind --seed 42
foreach ($cid in "cand_a_m41","cand_b_m5","cand_b_region","cand_b_thermal","cand_b_refit") {
    build/m5-1/desktop/optical_id_tool --mode extended-grid --candidate $cid --out-dir "build/m5-1/speed_sweep/$cid"
    if ($LASTEXITCODE -ne 0) { throw "Sweep failed for $cid" }
}
python desktop_tools/scripts/plot_m5_1.py

# 5. JUCE VST3 build, JUCE tests & pluginval (strictness 8)
cmake -S . -B build/m5/vst -G Ninja -DCMAKE_BUILD_TYPE=Release -DPICO2VIBE_BUILD_FIRMWARE=OFF -DPICO2VIBE_BUILD_JUCE_PLUGIN=ON -DBUILD_TESTING=ON -DPICO2VIBE_JUCE_DIR=C:/progs/vst/te2350/build/te2350-vst-ninja-net/_deps/juce-src
cmake --build build/m5/vst --parallel 4
ctest --test-dir build/m5/vst --output-on-failure -V *>&1 | Tee-Object -FilePath docs/regression/m5/juce-tests.log
build/m3-1/pluginval/pluginval.exe --validate-in-process --strictness-level 8 --timeout-ms 120000 --skip-gui-tests --random-seed 0x7f78bbf build/m5/vst/plugin/juce/Pico2VibePlugin_artefacts/Release/VST3/pico2vibe.vst3
```
