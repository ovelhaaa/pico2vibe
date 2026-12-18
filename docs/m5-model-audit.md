# M5 Model Audit — Signal Path, Classification, and Parameter Inventory

## 1. Scope and Source Status

This audit documents the complete M4.1 (`codex/m4-1-phase-convergence`, commit `8e74c8f195e892381f787d34e20ab5c74b5e6812`) DSP signal path in [vibe_core.hpp](../src/dsp/vibe_core.hpp), [optical_model.hpp](../src/dsp/optical_model.hpp), and [nonlinear_transfer.hpp](../src/dsp/nonlinear_transfer.hpp).

Source verification status (see [source-constraints.csv](regression/m5/source-constraints.csv)):

- **Repository-transcribed from DAFx-19 Table 1** ([Darabundit, Wedelich, Bischoff, 2019](https://www.dafx.de/paper-archive/2019/DAFx2019_paper_31.pdf)): Direct HTTPS download of `DAFx2019_paper_31.pdf` timed out locally (`TimeoutError`), so the exact Table 1 cell resistance values (`kDafxCells[4]`), duplicated PDF row label `"2"` on Cell 4, and stage emitter/collector gain constants (`1.01/0.98/0.97/0.95` and `1.11/1.09/1.10/1.09`) are labeled as *repository-transcribed from DAFx-19* pending direct PDF verification.
- **Corroborated via web search & independent literature**: DAFx-19 paper authorship/conference, discrete BJT emitter/collector phase splitter topology, asymmetric phasing capacitors (`15 nF`, `220 nF`, `470 pF`, `4.7 nF`), fixed `4.7 kOhm` series resistance, `1 uF` coupling cap, 14 speed x 11 intensity 64-point wavetable protocol, single incandescent lamp illuminating four CdS cells, and R.G. Keen's GeoFex analysis ([The Technology of the Univibe](https://www.geofex.com/article_folders/univibe/univtech.htm)) confirming stock Shin-ei Uni-Vibe has local preamp feedback but **no global feedback loop around the four phasing stages**, with Chorus summing dry+wet and Vibrato passing wet only.

## 2. Classification Taxonomy

Every processing element and constant is classified into:

- **A**: Directly supported by published circuit information (schematics / nodal analysis).
- **B**: Directly supported by published measurements (DAFx-19 Table 1 constraints).
- **C**: Physically motivated approximation (incandescent thermal & CdS memory proxies, finite blocking caps).
- **D**: Empirical musical adjustment (curves, biases, rational waveshaper parameters calibrated by ear/engineering).
- **E**: Creative Studio processing (second stereo lamp, Drift, M/S focus, global feedback, wet energy compensation, auto level, tone tilt, clarity, hiss).
- **F**: Numerical protection or implementation safeguard (`clampf`, `zap_denormal`, `20 Hz..12 kHz` corner clamp, `470 pF` min resistance floor, `a1` pole bound, `VibeOutputConditioner`).

## 3. Complete Signal Path Audit (M4.1 Production Path)

### 3.1 Control & LFO Path

1. **Public control ingestion & smoothing** (**D/F**): 20 public controls in `VibeUserParams` clamped to `sanitize_user_params()`, smoothed per block in `update_smoothed_user_params()` at `control_smoothing_hz` (`18 Hz` default; `26 Hz` in `FastRotaryVibe`), while M2 optical controls (`Depth`, `LfoRateHz`, `LampLag`, `SweepMin`, `SweepMax`, `StereoWidth`, `DriftAmount`, `DriftRateHz`) smooth per sample in `Vibe::out()` via `optical_control_alpha` (partition-invariant). M3 nonlinear controls switch to per-sample smoothing once automated mid-stream.
2. **Phase accumulation** (**C/E/F**): `EffectLFO` advances a 32-bit unsigned accumulator (`reference_phase_ticks`) in `ReferenceOptical`, or float accumulator in `LegacyOptical`. Optional host tempo sync locks phase via M4.1 sample-continuous exponential convergence (`tau = 20 ms`). Optional creative `Drift` (**E**) combines sinusoidal (`drift_lfo_phase`) and seeded LCG noise (`drift_rng`, smoothed by `drift_alpha`).
3. **Stereo phase offset & LFO shaping** (**E/C**): Left channel gets `phase`; Right channel adds `stereo_phase_offset * stereo_width` (**E**). In `ReferenceOptical`, excitation uses exact `(1 - cos(2*pi*phase))/2` via a 257-entry LUT (**C**); `LegacyOptical` supports `BulbAsym` (42/58 smoothstep) and `TriangleSmooth` + `lfo_shape_smoothing` (**D/E**).

### 3.2 Optical Path (`OpticalModel`)

4. **Musical sweep region to drive mapping** (**D**): `regionDrive_ = (s^regionPower)^(1/(2*lampGamma))` with `regionPower = 3.5`, inverting equilibrium power `P = q^2` and emission `B = T^lampGamma` (**C/D**).
5. **Operating-point bias & intensity mapping** (**D**): `u = clamp(lampBias + intensityBias*d + d*lampDrive*(excitation - 0.5), 0, 1)` where `lampBias = 0.42`, `intensityBias = 0.04`, `lampDrive = 1.0`. Mapped linearly between `drive(SweepMin)` and `drive(SweepMax)`.
6. **Thermal lamp state** (**C**): Normalized power `P = frame_.drive^2` drives an asymmetric 1-pole filter with `heat_` (`lampAttack = 24 ms` scaled x2.4 from `tuning.lamp_attack_sec` and `LampLag`) and `cool_` (`lampRelease = 70 ms` scaled x1.75 and `LampLag`). Exact discrete `-expm1(-1 / (Fs * tau))`.
7. **Incandescent emission** (**C**): `brightness = T^lampGamma` (`lampGamma = 1.5`) via 65-entry `brightness_` LUT.
8. **CdS photocell conductance memory** (**C**): Per-cell 1-pole illumination state `light_[i]` with `ldrAttack = 3 ms` and `ldrRelease = 12 ms` (`cellUp_`, `cellDown_` scaled by `responseScale`).
9. **Resistance curve & DAFx-19 constraints** (**B/C/D**): 65-entry `conductance_[4][65]` LUT interpolates conductance `G(b) = exp(span * b^exponent) / (Rmax * scale[i])`, with `exponent` computed so nominal `b = 0.5` yields `kDafxCells[i].measuredMeanResistance`, modulated by `ldrCurve` (`1.2`) and `cell.sensitivity` (default `1`). Resistance is clamped to `[Rmin * scale[i], Rmax * scale[i]]`. Note the undocumented double-parameterization defect documented in `Vibe::init_vibes()`: `tuning.lamp_attack_sec` (`0.010 s` * `2.4`) and `lamp_release_sec` (`0.040 s` * `1.75`) are multiplied by voicing profile factors (`1.20x`/`1.24x` Classic, `0.86x`/`0.90x` Modern).
10. **Topology** (**A/E**): `reference_lamp` (`optical_frames[0]`) is shared across all 4 cells; in `StudioStereo` (**E**), `studio_lamp` (`optical_frames[1]`) runs independently for the Right channel.

### 3.3 Audio Path (Per Channel, Left and Right)

11. **Input AC coupling (`hp_pre`)** (**C**): 1-pole high-pass at `pre_hpf_hz` (`22 Hz` default, `[8..160 Hz]`), prevents sub-sonic DC offset from biasing downstream stages.
12. **Global feedback injection & shaping** (**E/F**): *Creative Studio addition* (absent in stock Shin-ei Uni-Vibe per GeoFex schematic analysis). `feedback_musical_gain()` shapes `0..0.65` to `0..0.70`, taps wet output before output BJT shaper scaled by `phase_feedback_trim` (`0.69` Classic, `0.84` Modern), shapes through `bulb_fb_drive`, `soft_clip_cubic_midpoint` (High) or direct, hard clamps (`+-1.20`, `+-1.15`), envelope gain reduction (`fb_lim_threshold`/`fb_lim_floor`), `+-0.95` state clamp, and `feedback_profile_process` (bandpass + Classic mid grit).
13. **Input BJT-like saturation** (**D**): `bjt_shape_midpoint()` (High) or `bjt_shape_core()` (Eco/Standard) evaluates `g * (f(a*x + b) - f(b))` with `f(z) = z*(27+z^2)/(27+9*z^2)`, `a = 0.84 * dynamic_drive`, `b = sat_asymmetry * dynamic_drive`, where `dynamic_drive` adapts to input envelope (`dyn_k1=1.05`), feedback (`dyn_k2=0.92`), and depth (`dyn_k3=0.36`), bounded `[0.75..3.10]`.
14. **Four grey-box phase-shift stages** (**A/B/F**): Cascade of 4 first-order stages using `base_C1 = {15e-9, 220e-9, 470e-12, 4.7e-9}` F (plus seeded `cap_tolerance` `2.5%` Classic / `1.0%` Modern **C**), `R1 = 4700` Ohm series resistance (**A**), `cdc = 1 uF` DC blocking cap scaled by `1/model_amount` (**A** in Classic where `model_amount=1.0`, **E** in Modern where `model_amount=0.45`), emitter gains `{1.01, 0.98, 0.97, 0.95}` (**B**), collector gains `{1.11, 1.09, 1.10, 1.09}` (**B**). Coefficients update every `1/4/8` samples (`High/Standard/Eco`) and slew via `ldr_coeff_alpha` (`tau = 1.5 ms`) (**C/D**). Numerical safeguards (**F**): corner clamped `[20 Hz .. min(12000 Hz, 0.45*Fs)]`, Padé `vibe_fast_tan()`, `470 pF` stage resistance floor (`VIBE_470PF_MAX_CORNER_HZ = 15000 Hz`), pole clamp `a1 in [-0.9995, 0.9995]`.
15. **Output BJT-like saturation & makeup** (**D/F**): `bjt_shape_midpoint` at `output_drive = clamp(0.82 + 0.18*dynamic_drive, 0.85, 1.35)` multiplied by `wet_makeup = clamp(1 / (bjt_gain_trim * sat_out_trim), 1.0, 3.6)` and clamped `+-1.35` (**F**).
16. **Studio wet conditioning** (**E**): `tone_tilt_process()` (shelving tilt around `850 Hz` or `720 Hz` in `TrowerLead`), high-feedback `clarity_boost` wet blend (`+0.14*clarity_boost`), and `wet_antialias_process()` (1-pole LP at `5400/7200 Hz` scaled `0.76x/1.0x/1.18x` by `Eco/Standard/High`).
17. **Studio stereo/energy compensation (`studio_process_wet`)** (**E**): Mid/Side stereo focus & mono compatibility guard (`stereo_width`, `mono_compat`, `chorus_stereo_focus`, `notch_focus`), wet energy RMS envelope follower compensating `+-1.5 dB` (`wet_comp_l_raw_state`), and `vibrato_trim` (`0.98..1.015`).
18. **Dry/Wet mix & noise** (**E**): In Chorus mode, `sqrt(mix)`/`sqrt(1-mix)` with `notch_focus` emphasis (`+22%` wet, `-7%` dry) and power normalization `1/sqrt(dry^2+wet^2)` using un-filtered `dry_raw`. Vibrato ignores `dry_raw` and `mix`. Optional shaped LCG analog hiss (`noise_gain_base = noise^2 * 0.0019`) scaled by drive, lamp heat, and mix.
19. **Studio auto output gain (`studio_output_gain`)** (**E**): `1/(1 + 0.35*stress) * (1 - gain_comp_depth*(mix - 0.5))` blended via `auto_level_amount` and multiplied by `output_gain`.
20. **External output safety conditioner (`VibeOutputConditioner`)** (**F**): Optional 8 Hz DC blocker, linked stereo peak envelope auto-headroom above `0.92`, and rational soft limiter `soft_clip_cubic(1.25 * x) / 1.25`.

## 4. Complete Parameter & Constant Classification Table

Full machine-readable inventory in [parameter-classification.csv](regression/m5/parameter-classification.csv) covers all 21 required signal elements (lamp heating/cooling/excitation/emission/bias/intensity-bias/brightness, photocell attack/recovery, resistance interpolation, cell/capacitor mismatch, stage gains/impedance, input/BJT/feedback/wet/mix/stereo/dynamic/output conditioning, plus numerical safeguards).

## 5. Undocumented Constants & Duplicated Assumptions

1. **Undocumented / Legacy Scaling Multipliers**:
   - `Vibe::init_vibes()` scales `params.tuning.lamp_attack_sec` (`0.010f`) by `2.4f` and `lamp_release_sec` (`0.040f`) by `1.75f` instead of storing target `OpticalCalibration` seconds directly, causing profile multipliers (`1.20x/1.24x` Classic vs `0.86x/0.90x` Modern) to cascade silently onto `OpticalCalibration`.
   - `b = 0.5` brightness pivot in `OpticalModel::configure()`: anchors DAFx-19 Table 1 *mean* resistance to `brightness = 0.5`, even though lamp excitation spends more cycle mass below `0.5` (`lampBias = 0.42`) and `R = 1/G` is strongly convex — directly causing the `+65%` to `+110%` M2.1 aggregate mean offset.
   - `soft_clip_cubic` knee `+-1` at `z = +-3` vs `0.84` input scaling inside `vibe_bjt_transfer`: empirically matched to previous waveshaper headroom rather than transistor Ebers-Moll equations.
2. **Duplicated Model Assumptions**:
   - **Tolerance / mismatch**: `Vibe::init_vibes()` previously sets *both* `stage[i].ldr_mismatch` (for `LegacyOptical` + `1.2%` RNG) and `OpticalCalibration::tolerance` (`0.012f` for `ReferenceOptical`), plus `cap_tolerance` (`2.5%`/`1.0%`) on `C1[i]`. In nominal Reference studies, disabling only `OpticalCalibration::tolerance` would still leave `cap_tolerance` and `channel_lamp_slew` active unless controlled by a single `nominal_components` toggle.
   - **Two resistance floors on Stage 3 (470 pF)**: `min_stage_res[i]` enforces `15 kHz` (`VIBE_470PF_MAX_CORNER_HZ`) *before* `greybox_stage_coefficients()` enforces `12 kHz` (`min(12000, 0.45*sr)`), making the `15 kHz` floor redundant whenever `12 kHz` is tighter (`sr >= 26.7 kHz`), while still hiding behind `#if VIBE_LIMIT_470PF_STAGE`.
   - **Two sample-clock smoothing loops**: `Vibe::out()` runs both per-block `ParamRamp` smoothers (`smoothed_user`) and per-sample `optical_control_alpha` (`optical_user`) for overlapping controls (`Depth`, `SweepMin`, `SweepMax`), with Chorus mix using `depth_ramp` while `OpticalModel` uses `optical_user.depth`.
