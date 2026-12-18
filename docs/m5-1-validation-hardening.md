# M5.1 — Scientific Validation Hardening Summary

Branch basis: `codex/m5-scientific-reference-architecture` (extending M5 `7d2079a0d4408a2f875a343e657cad9c7701b9c1` directly on open [PR #39](https://github.com/ovelhaaa/pico2vibe/pull/39)).  
Production audio behavior (`Studio`), parameter manifest, factory presets, and frozen `Reference` baseline DSP are preserved 100% unchanged.

---

## 1. Initial Technical Audit & PR #39 Finding Verification

| Finding / Review Source | Target File / Scope | Audit Outcome | M5.1 Action Taken |
| :--- | :--- | :--- | :--- |
| Fixed `kSr = 44100` reinterprets non-44.1k WAVs | `m5_audio_compare.cpp` | **Confirmed defect** (48 kHz / 1000 Hz sine read `918.75 Hz`) | **M5.1A**: Propagated actual `sample_rate` through WAV loading, DSP, FFT bins, THD/IMD, envelope timing, warmup, export & CSVs (`audio_analysis.hpp`) |
| Unbounded FFT window read up to `Nfft` | `m5_audio_compare.cpp`, `analysis_main.cpp:550` | **Confirmed critical OOB** (1200-sample WAV crashed with `-D_GLIBCXX_ASSERTIONS`, RC=`3221226505`) | **M5.1B**: Zero-padded bounded FFT windows, rejected empty/mismatched/malformed WAVs cleanly in both `m5_audio_compare.cpp` & `analysis_main.cpp` |
| Stale Candidate B defaults in listening scripts | `generate_listening_pack.py`, `m5_audio_compare.cpp` | **Confirmed defect** (`lampBias=0.525, regionPower=2.5` instead of `0.4237, 2.628`) | **M5.1C**: Single source of truth in `optical_calibrations.hpp` + `optical_calibrations.json` with IEEE-754 FNV-1a fingerprints |
| Integer `step_blocks` truncated cycle coverage (`4 Hz -> 55.7%`) | `notch_branch_analysis.cpp` | **Confirmed defect** (48 kHz / 4 Hz truncated to `51.5%`; 44.1 kHz / 4 Hz `56.0%`) | **M5.1D**: Sample-aware, phase-origin cycle scheduler (`notch_cycle_scheduler.hpp`) achieving `100.0%` periodic coverage (`>= 0.99`) |
| Ambiguous transfer domain & coverage metrics | `notch_branch_analysis.cpp`, `notch_branch_tracker.hpp` | **Confirmed limitation** | **M5.1E**: Explicit Domain A (`target_network`) vs Domain B (`effective_network`) vs Domain C (`audio`), separate `temporal_coverage`, contiguous/wrap derivatives |
| `synthetic_frozen_impulse` processed moving effect | `m5_audio_compare.cpp` | **Confirmed defect** | **M5.1F**: Renamed moving probe (`synthetic_moving_impulse`) and added `VIBE_DESKTOP_ANALYSIS`-gated frozen-modulation IR/small-signal harness |
| Modulation sidebands inflated Reference THD/IMD (`-65.9 dB`) | `m5_audio_compare.cpp` | **Confirmed limitation** | **M5.1H**: 524,288-pt Blackman-Harris (`df = 0.084 Hz`) sideband/harmonic/IMD separation (`spectral_metrics.hpp`) |
| `m5_optical_id.py` clamped `ev_search` `4410 -> 8000 Hz` | `desktop_tools/scripts/m5_optical_id.py` (PR #39 Codex/CodeRabbit) | **Confirmed defect** | Fixed fast search rate to `11025 Hz` (clean integer divisor of `44100 Hz`) |
| `optimize_subset` `x - x0` regularization typo on `Cand_C1`/`C2` | `desktop_tools/scripts/m5_optical_id.py` (PR #39 Codex) | **Confirmed defect** | Fixed shared reference `c_ref` regularization (`Cand_C1` & `Cand_C2` converge consistently to `2.38%`) |
| `optical_id_tool.cpp` `store_stride` vs `obs_stride` & CLI validation | `desktop_tools/src/optical_id_tool.cpp` (PR #39 Codex) | **Confirmed defect** | Added dedicated `cycle_stride` for `b_cycle` & strict numeric CLI validation (`[8000..384000 Hz]`) |
| `set_nominal_components(true -> false)` lost custom tolerance | `src/dsp/vibe_core.hpp:2229` (PR #39 CodeRabbit) | **Confirmed defect** | Saved `custom_optical_tolerance` and restored when `nominal == false` (`optical_calibration_bounds_test` verifies) |
| `greybox_analog_reference_test.cpp` header mislabeled `<2 kHz` total err as bilinear err | `desktop_tools/src/greybox_analog_reference_test.cpp` (PR #39 Codex) | **Confirmed defect** | Exported distinct `max_bilin_*_lt2k` and `max_total_*_lt2k` columns |
| `15 kOhm` documented where `VIBE_470PF_MAX_CORNER_HZ = 15000 Hz` | `docs/m5-scientific-summary.md`, PR #39 audit | **Confirmed documentation error** | **M5.1I**: Corrected to `15000 Hz` (`17,875.17 Ohm` derived LDR floor for `470 pF`; `23,532.22 Ohm` effective floor at `12 kHz` clamp) |
| `desktop_tools/README.md` `\x07nalysis_main` & wrong M5 CLI flags | `desktop_tools/README.md` (PR #39 Codex) | **Confirmed documentation defect** | Cleaned text and documented verified M5 / M5.1 CLI commands |
| Pre-existing M4.1 PR diff comments (`PluginProcessor.cpp:512`, etc.) | `plugin/juce/*` (PR #39 CodeRabbit diffed `19288ee..7d2079a`) | **Out of M5.1 scope / pre-existing M4.1 code** | Left production `plugin/` untouched per M5.1 isolation rule |

---

## 2. Before vs After Reproduction Results

| Reproduction Check | M5 Baseline (`7d2079a`) | M5.1 Hardened Result | Evidence |
| :--- | :--- | :--- | :--- |
| **1000 Hz, 48000 Hz, 2 s mono PCM16 WAV (`peak ~0.488`)** | `A_dry centroid_hz = 918.75 Hz` (`44100/48000` shift); `D_ref_cand_b == C_ref_m41` | `A_dry input_sr=48000, output_sr=48000, centroid_hz = 1000.00 Hz`; `D_ref_cand_b (d562666a076d8ec8)` distinct from `C_ref_m41 (1c529500a2841d8a)` | [sample-rate-validation.csv](regression/m5-1/sample-rate-validation.csv) |
| **1200-sample WAV compiled with `-D_GLIBCXX_ASSERTIONS`** | Terminated with `stl_vector.h` bounds abort (`RC=3221226505`) | Clean exit `0`, finite metrics (`centroid=440 Hz, rms=0.2831`), `0..96000` bounds suite passes | [fft-boundary-validation.csv](regression/m5-1/fft-boundary-validation.csv), [sanitizer.log](regression/m5-1/sanitizer.log) |
| **Cycle coverage @ 44.1 kHz / 48 kHz (`4.0 Hz, N=192`)** | `56.04%` (`44.1k`, max gap `0.4456 cyc`), `51.53%` (`48k`, max gap `0.4907 cyc`) | `100.00%` (`44.1k..192k`, max gap `0.00521..0.00526 cyc`, `0` endpoint duplicates) | [cycle-coverage-before-after.csv](regression/m5-1/cycle-coverage-before-after.csv) |
| **Upper notch branch (`Ref cand_a @ 4.0 Hz`)** | `172.1..1475.7 Hz` (geom `323.4 Hz`, exc `3.10 oct`, asym `0.730`) | `172.2..1630.1 Hz` (geom `520.2 Hz`, exc `3.24 oct`, asym `1.704`) | [notch-branch-summary.csv](regression/m5-1/notch-branch-summary.csv) |
| **Moving Reference distortion (`440 Hz, 1 Hz LFO`)** | `thd_db = -65.86 dB`, `imd_db = -50.59 dB` (sideband leakage) | `thd_db = -131.9..-139.8 dB`, `imd_db = -82.4..-96.8 dB`, separated from LFO sidebands (`+1.2..+2.7 dBc`) | [spectral-measurement-validation.csv](regression/m5-1/spectral-measurement-validation.csv) |

![Cycle Coverage Before vs After](regression/m5-1/cycle-coverage-before-after.png)

---

## 3. Domain A / Domain B / Domain C Distinction & Confidence Reporting

1. **Domain A — Target Network (`domain_a_target_network`)**: Evaluates `v.analysis_greybox_target(0..3)` with idealized linear chorus dry/wet mixture `0.5 + 0.5*H_gb`. Isolates intrinsic optical+RC phase-network physics.
2. **Domain B — Effective Network (`domain_b_effective_network`)**: Evaluates `v.analysis_greybox_effective(0..3)` including block/per-sample coefficient interpolation (`Standard` cadence `4` vs `High` cadence `1`), input `hp_pre`, Studio power-normalized chorus weighting, the wet mid gain at zero stereo width, and small-signal BJT slope/tilt/anti-alias filters (`feedback = 0`). At `44.1 kHz / 1.0 Hz` (`studio_classic_1hz`), switching from Domain A to Domain B drops upper notch detection confidence `1.0 -> 0.910` and shallows avg depth `-16.91 -> -11.99 dB`, reflecting Studio's asymmetric wet mixing and shelf tilt.
3. **Domain C — Rendered Output (`m5_audio_compare`)**: Full nonlinear, feedback-active, time-varying audio rendering via `Vibe::out()`.
4. **Separated Branch Quality Metrics** ([notch-tracking-confidence.csv](regression/m5-1/notch-tracking-confidence.csv)):
   - `temporal_coverage`: Observed frames over total cycle frames (e.g., sub-`20 Hz` Branch 2 in `ref_classic_win_1hz` has `142/192 = 0.7396`).
   - `assignment_confidence`: Continuity within active span and merge freedom (`1.0` for clean `142`-frame track).
   - `detection_confidence`: Local dip prominence (`min(1, prom / 6 dB)`) penalized near frequency grid boundaries.
   - Velocity (`max_vel_oct_s`) and acceleration (`max_accel_oct_s2`) never differentiate across missing-frame gaps and only wrap at `[N-1 -> 0]` when contiguous full-cycle boundaries exist.

![Notch Trajectories M5.1](regression/m5-1/notch-trajectories-m5-1.png)

---

## 4. Genuine Frozen-Modulation & Spectral Separation (M5.1F & M5.1H)

Under `VIBE_DESKTOP_ANALYSIS` ONLY, `analysis_set_freeze_modulation(true)` warms the optical engine past `3..5+` cycles, seeks the wrap origin, advances to exact target phases `{0.000, 0.125, ..., 0.875}`, freezes LFO + lamp + LDR states, settles coefficient smoothing (`analysis_settle_greybox_coefficients()`), and clears only audio filter history (`clear_audio_history_keep_modulation()`).

- **Bit-exact frozen state**: `frozen_state_delta == 0` across all 8192-sample impulse captures ([frozen-response.csv](regression/m5-1/frozen-response.csv)).
- **Linear transfer parity**: Frozen Reference IR FFT agrees with the exact discrete transfer function (`hp_pre * H_gb`) within **`0.000012 .. 0.000460 dB`** across `40..12000 Hz` and all 8 phases.
- **Small-signal vs large-signal Studio nonlinearity (phase `0.250, 440 Hz`)**: Frozen Reference maintains `THD = -134.1 .. -139.2 dB` from `0.01` to `0.50` amplitude, while Frozen Studio scales cleanly (`-67.86 dB @ 0.01` -> `-46.24 dB @ 0.10` -> `-23.98 dB @ 0.50` on `cand_a_m41`).
- **Moving vs Frozen separation (`524,288` BlackmanHarris4, `df = 0.084 Hz`)**: Cleanly isolates LFO AM/FM modulation sidebands (`+1.47 .. +2.72 dBc` moving Reference; `-1.67 .. -0.21 dBc` moving Studio) from true harmonic distortion (`< -130 dBc` Reference vs `-32.6..-34.9 dBc` Studio) and two-tone IMD (`< -82 dBc` Reference vs `-19.7..-22.1 dBc` Studio).

![Frozen vs Moving Response](regression/m5-1/frozen-vs-moving-response.png)
![Sidebands vs Distortion](regression/m5-1/sidebands-vs-distortion.png)

---

## 5. DAFx-19 Source Verification & 470 pF Clamp Clarification (M5.1I)

- Attempted direct fetch of `https://www.dafx.de/paper-archive/2019/DAFx2019_paper_31.pdf`: **timed out** locally (`URLError timed out`). Therefore all DAFx-19 Table 1 means/extrema (`kDafxCells[4]`), suspected duplicated Cell 4 label, stage capacitors, emitter/collector gains, and `64` samples/cycle details remain explicitly documented as **`repository_transcribed_from_dafx19`** with unverified knob-to-speed/intensity taper mappings.
- **Stage 3 (`470 pF`) Clamp Clarification (`src/dsp/vibe_core.hpp`)**:
  - `VIBE_470PF_MAX_CORNER_HZ` is **`15000.0f` Hz** (frequency limit, NOT `15 kOhm`). At `C1[2] = 470 pF`, `min_total_r = 1 / (2 * pi * 15000 * 470e-12) = 22,575.17 Ohm`, yielding derived LDR resistance floor **`17,875.17 Ohm` (~`17.88 kOhm`)**.
  - Separately, `greybox_stage_coefficients()` clamps discrete pole corner `fc <= min(12000 Hz, 0.45 * sr)` using series combination `C_eq = (470 pF * 1 uF) / (470 pF + 1 uF) = 469.7792 pF`, imposing an effective series resistance floor of `28,232.22 Ohm` (**`23,532.22 Ohm` ~ `23.53 kOhm` LDR floor**) at `sr >= 26.67 kHz`. Production clamps remain unchanged in M5.1.

---

## 6. M5 Conclusions Audit: Still Valid vs Revised

| Topic | M5 Status | M5.1 Status |
| :--- | :--- | :--- |
| Studio parity & VST manifest invariance | Bit-identical (44.1/48/96 kHz, 12 presets) | **Confirmed valid** (`576/576` WAVs `0.0` diff in [studio-regression.csv](regression/m5-1/studio-regression.csv); manifest exact match) |
| Underdetermined optical inverse problem (`4` means, unknown taper) | Valid | **Confirmed valid** (`full_span` still `594..619%`; thermal vs region trade-off requires dynamic measurements) |
| Candidate B reduces Table 1 arithmetic mean error (`85.9% -> 8.8%`) | Valid on Studio window (`0.58..0.98`) | **Confirmed valid & refined**: `80.98%` comes from operating region (`regionPower = 2.628` alone gives `10.57%`), while `B_REFIT` hits `2.16%` with M4.1 thermal constants |
| `4.0 Hz` optical trajectory excursions & asym (`cand_a`: `172..1476 Hz`, geom `323 Hz`, asym `0.730`) | **Defective (55.7% coverage)** | **Revised**: True `100%` cycle shows `172.2..1630.1 Hz`, geom `520.2 Hz`, `3.24 oct`, asym `1.704` |
| Moving Reference distortion (`THD -65.9 dB`, `IMD -50.6 dB`) | **Defective (sideband leakage)** | **Revised**: Reference is linear (`THD -131..-140 dB`, `IMD -82..-97 dB`); prior energy was resolved LFO modulation sidebands |
| External 48 kHz WAV & short (`<32k`) FFT analysis | **Defective (44.1 kHz assumption / OOB crash)** | **Fixed & validated** (`8..384 kHz` native processing, bounded zero-padded FFT, `0..96000` sample tests pass) |

---

## 7. Cross-Target Verification, Footprint & Reproduction Commands

- **Desktop CTest (Release)**: **`30/30` PASS** (`84.33 s`, [core-tests.log](regression/m5-1/core-tests.log)).
- **Desktop CTest (`-DPICO2VIBE_ENABLE_BOUNDS_CHECK=ON` -> `-D_GLIBCXX_ASSERTIONS`)**: **`30/30` PASS** (`98.64 s`, [sanitizer.log](regression/m5-1/sanitizer.log)). Local MinGW GCC 14.2.0 lacks `libasan`/`libubsan`; GitHub Actions Ubuntu CI runs `-DPICO2VIBE_ENABLE_ASAN_UBSAN=ON -DPICO2VIBE_ENABLE_BOUNDS_CHECK=ON` on all `30` CTests.
- **JUCE VST3 CTest**: **`10/10` PASS** (`52.20 s`, [juce-tests.log](regression/m5-1/juce-tests.log)), `0` RT heap allocations.
- **`pluginval` Strictness Level 8**: **`SUCCESS`** (`0` errors, [pluginval.log](regression/m5-1/pluginval.log)).
- **RP2350 Release Firmware (`arm-none-eabi-gcc`)**: `108/108` targets PASS, `0` warnings in `univibe_rp2350_dma.cpp`, `text = 98,568 B (+152 B)`, `bss = 11,436 B (+4 B)`.
- **Emscripten WASM Preview**: `vibe_wasm.js (15,561 B)`, `vibe_wasm.wasm (63,861 B)`, PASS.
- **Production CPU & Memory (`-O3` x64, [cpu-summary.csv](regression/m5-1/cpu-summary.csv))**: `Studio Standard` `-0.03%`, `Studio High` `+0.45%`, `Reference High` `+0.83%`, `sizeof(OpticalModel) = 1816 B (+0)`, `sizeof(Vibe PICO_ON_DEVICE) = 6176 B (+0)`, `sizeof(Vibe prod) = 6232 B (+8 B from custom_optical_tolerance)`.

```powershell
# Desktop build + Release & Bounds CTests (30/30)
cmake -S desktop_tools -B build/m5-1/desktop -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/m5-1/desktop -j 4
ctest --test-dir build/m5-1/desktop --output-on-failure

cmake -S desktop_tools -B build/m5-1/desktop_bounds -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DPICO2VIBE_ENABLE_BOUNDS_CHECK=ON
cmake --build build/m5-1/desktop_bounds -j 4
ctest --test-dir build/m5-1/desktop_bounds --output-on-failure

# Regression exports & plots
build/m5-1/desktop/optical_id_tool.exe --mode ablation --ablation-csv docs/regression/m5-1/calibration-ablation.csv --trajectory-csv docs/regression/m5-1/optical-trajectory-comparison.csv
build/m5-1/desktop/notch_branch_analysis.exe --out-csv docs/regression/m5-1/notch-branch-summary.csv --confidence-csv docs/regression/m5-1/notch-tracking-confidence.csv --coverage-csv docs/regression/m5-1/cycle-coverage-before-after.csv --trace-csv build/m5-1/notch_traces.csv
build/m5-1/desktop/m5_audio_compare.exe --out-csv docs/regression/m5-1/audio-comparison.csv --levels-csv docs/regression/m5-1/listening-levels.csv --frozen-csv docs/regression/m5-1/frozen-response.csv --spectral-csv docs/regression/m5-1/spectral-measurement-validation.csv --set both --group classic_pulse --synth-only
python desktop_tools/scripts/plot_m5_1.py
```
