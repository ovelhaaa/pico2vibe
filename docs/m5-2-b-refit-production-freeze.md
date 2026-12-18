# LumniVibe Beta 1 — M5.2 B_REFIT Production Adoption & DSP Freeze

- **Product**: `LumniVibe Beta 1` (plugin wrapper target/binary name preserved as `pico2vibe` for Beta 1 transition; UI-1 handles rebranding separately)
- **DSP Revision**: `M5.2`
- **Freeze Identifier**: `LUMNIVIBE_BETA1_BREFIT_V1`
- **Production Optical Calibration**: `B_REFIT` (`cand_b_refit`)
- **Optical Model Version**: `optical_model_v2_dafx19_lut65`
- **Processing Variant**: `Studio` (`StudioStereo`, `ReferenceOptical`)
- **Official Calibration Fingerprint (varied, tol=0.012, seed=1)**: `a13b23431654e7ab`
- **Nominal Calibration Fingerprint (tol=0.0)**: `67f5eeeec4416ab8`
- **DSP Status**: `FROZEN`

## 1. Decision & Musical Justification

Following critical listening evaluation by the project owner during M5.1 (`docs/m5-1-calibration-ablation.md`), calibration candidate `cand_b_refit` (`B_REFIT`, previously audited as condition `G_studio_b_refit`) was approved as the sole production voicing for `LumniVibe Beta 1`.

**Musical selection basis**:
- **Lower `regionPower` (`2.542881` vs `3.5`) & tuned lamp bias/drive (`lampBias`, `intensityBias`, `lampDrive`)**: Shifts the optical LDR resistance trajectory upward in conductance (`optical_b_min` / `optical_b_max`), translating the tracked upper phasing notch upward by ~0.7 octaves (e.g., from geometric mean `322.8 Hz` to `525.7 Hz` on `classic_pulse` at 44.1 kHz and `381.4 Hz` to `537.3 Hz` on `slow_deep`) with reduced deep low-frequency resistance peaking (`R1_max` reduced from `1.849 MΩ` to `1.192 MΩ` on `classic_pulse`).
- **Owner auditory preference**: Selected by the project owner on musical grounds (supported by M4.1/M5/M5.1 scientific measurements), not claimed as physical/electrical equivalence to any unmeasured vintage hardware unit.

## 2. Origin & Differences vs M4.1

`cand_b_refit` derives directly from `make_cand_a_m41_calibration()` (`optical_calibrations.hpp`, origin commit `78d7594`, PR #39), keeping all timing, gamma, LDR envelope, tolerance, and DAFx-19 cell resistance parameters intact while updating four optical operating-point constants without rounding, refitting, or compensatory EQ:

| Parameter | M4.1 Baseline (`cand_a_m41`) | M5.2 Production (`B_REFIT` / `cand_b_refit`) | Exact Float32 Literal in Header |
| :--- | :--- | :--- | :--- |
| `lampAttack` | `0.0288f` | `0.0288f` (preserved) | `0.0288f` |
| `lampRelease` | `0.0868f` | `0.0868f` (preserved) | `0.0868f` |
| `lampGamma` | `1.5f` | `1.5f` (preserved) | `1.5f` |
| `lampBias` | `0.400000f` | **`0.421414614`** (updated) | `0.4214146236122678f` |
| `intensityBias` | `0.060000f` | **`0.0539323241`** (updated) | `0.053932325649448006f` |
| `lampDrive` | `1.000000f` | **`0.971333206`** (updated) | `0.9713332182202683f` |
| `ldrAttack` | `0.003f` | `0.003f` (preserved) | `0.003f` |
| `ldrRelease` | `0.012f` | `0.012f` (preserved) | `0.012f` |
| `ldrCurve` | `1.2f` | `1.2f` (preserved) | `1.2f` |
| `regionPower` | `3.500000f` | **`2.54288101`** (updated) | `2.5428810396024337f` |
| `tolerance` | `0.012f` | `0.012f` (preserved) | `0.012f` |
| `cells[0..3]` | `kDafxCells[0..3]`, `sens=1`, `scale=1` | `kDafxCells[0..3]`, `sens=1`, `scale=1` | Preserved (`405k/233k/290k/240k Ω` mean) |

Canonical JSON & fingerprint manifests:
- [docs/regression/m5-2/production-calibration.json](regression/m5-2/production-calibration.json)
- [docs/regression/m5-2/production-fingerprint.txt](regression/m5-2/production-fingerprint.txt)

## 3. Integration Architecture & Target Impact

- **Single Source of Truth**: [`src/dsp/production_optical_calibration.hpp`](../src/dsp/production_optical_calibration.hpp) defines `pico2vibe::make_production_optical_calibration()`, `optical_calibration_fingerprint_u64()` (zero-allocation FNV-1a via `memcpy`, `-Wfloat-equal` clean), `kProductionOpticalCalibrationId` (`"cand_b_refit"`), `kProductionOpticalCalibrationName` (`"B_REFIT"`), `kProductionDspRevision` (`"M5.2"`), `kProductionDspFreezeId` (`"LUMNIVIBE_BETA1_BREFIT_V1"`), `kProductionOpticalFingerprintVariedU64` (`0xa13b23431654e7abULL`), and `kProductionOpticalFingerprintNominalU64` (`0x67f5eeeec4416ab8ULL`).
- **Zero-dependency core**: The production DSP core (`src/dsp/`) introduces zero dependencies on `desktop_tools`, JUCE, JSON, filesystem, dynamic allocation, or test infrastructure.
- **Core activation ([`src/dsp/vibe_core.hpp`](../src/dsp/vibe_core.hpp))**:
  - `Vibe::init_vibes()` initializes all default optical models (`!custom_optical_calibration`) using `pico2vibe::make_production_optical_calibration()` rather than `OpticalCalibration{}` M4.1 defaults.
  - `Vibe::reset_audio_state()` now also calls `lamp.set_lag(optical_user.lamp_lag)` so reset restores smoothed lamp lag consistently with `prepare()` without resetting calibration or re-seeding unless requested.
  - `Vibe::studio_optical_calibration()` exposes the active effective calibration for verification without heap overhead (`sizeof(Vibe) = 6968 B`, `sizeof(OpticalModel) = 1816 B`, unchanged).
- **Scientific tools preservation ([`desktop_tools/`](../desktop_tools/))**:
  - `desktop_tools/src/optical_calibrations.hpp` routes `make_cand_b_refit_calibration()` and `optical_calibration_fingerprint()` directly to `src/dsp/production_optical_calibration.hpp`.
  - Historical `cand_a_m41` and all other M5/M5.1 candidates remain intact in `calibration_registry()`; `m5_audio_compare.cpp` and `notch_branch_analysis.cpp` (`studio_classic_1hz` / `studio_classic_std_1hz`) explicitly pass `cand_a_m41` / `cand_b` for regression comparisons.
- **Target paths sharing `src/dsp/vibe_core.hpp`**:
  - **VST3 Plugin (`plugin/juce/`)**: Both `DspState::vibes[0]` and `DspState::vibes[1]` (used during voicing/preset crossfades), `prepareToPlay()`, sample rate / block size changes, `reset()`, voicing/quality/Chorus-Vibrato/preset switches, bypass, host-sync, state restore, and silence reactivation preserve `B_REFIT`. No UI calibration selector, Legacy mode, or new host parameters were added; `vst_param_manifest.exe` matches `docs/regression/m5-1/parameter-manifest.csv` byte-for-byte (`SHA-256: A63AFD8ACFED8663E9F403E68D2F77E174DBD8AA47B931E84EC61DD0996B9A91`).
  - **Desktop Analysis (`desktop_tools/`)**: Default `Studio` invocations now use `B_REFIT`; explicit `has_optical_calibration = true` overrides remain available for `cand_a_m41` and scientific ablation.
  - **Embedded Firmware (`univibe_rp2350_dma.cpp`)**: Automatically inherits `B_REFIT` via `Vibe` (`Studio` variant); Release ARM ELF compiles cleanly with `.text = 99360 B` (`+792 B`), `.data = 0 B`, `.bss = 11436 B` (`+0 B`).
  - **WebAssembly (`web/wasm/vibe_wasm.cpp`)**: Uses `Vibe` directly and therefore inherits `B_REFIT`; requires Emscripten (`em++`) on CI/local Web builds (not installed locally in this environment).

## 4. Audio Equivalence Validation (`G_studio_b_refit` vs Production M5.2)

- **Reference Capture Before Core Edits**: 69 stereo binary renders were captured from unmodified `main` (`78d7594`) under condition `G_studio_b_refit` into gitignored `build/m5-2/baseline/g_studio_b_refit_ref.bin`.
- **Desktop Harness Equivalence (`production_b_refit_equivalence_test`)** — [docs/regression/m5-2/audio-equivalence.csv](regression/m5-2/audio-equivalence.csv):
  - **78/78 deterministic test cases PASSED** (`worst_max_abs_err = 0.0`, `rms_residual = 0.0`, `relative_null_db = -240.0 dB`, `lufs_diff = 0.0`, `rms_diff = 0.0`, `peak_diff = 0.0`, zero volume normalization):
    - 6 control groups (`classic_pulse`, `slow_deep`, `medium_pulse`, `fast_rotary`, `vibrato`, `clean_shallow`) × 7 signals (`impulse`, `sine_440hz`, `sine_1khz`, `broadband_noise`, `multitone`, `transient_decay`, `silence_reactivation`) @ 44.1 kHz (`42/42` bit-exact, `0` error vs both live `exp` and pre-edit `ref.bin`).
    - 6 sample rates (`44100`, `48000`, `88200`, `96000`, `176400`, `192000 Hz`) on `classic_pulse` & `vibrato` × `sine_440hz` & `multitone` (`24/24` bit-exact, `0` error vs live & `ref.bin`).
    - 3 quality modes (`Eco`, `Standard`, `High`) on `classic_pulse` transient decay @ 48 kHz (`3/3` bit-exact, `0` error vs live & `ref.bin`).
    - 9 block-size patterns (`1`, `16`, `32`, `64`, `128`, `256`, `512`, `1024`, and irregular `{5, 1, 17, 31, 2, 9, 23, 127}`) @ 48 kHz High (`9/9` bit-exact, `0` error vs live).
- **JUCE VST3 Wrapper Equivalence (`production_calibration_test`)**:
  - Verified bit-exact `maxErr = 0.0` audio equivalence between real `Pico2VibeAudioProcessor::processBlock()` (running `DspState` smoothing, `VibeOutputConditioner`, and production default `B_REFIT`) and independent experimental `G_studio_b_refit` reference across the 6 control groups at `44100 Hz` and block size `127` (reading post-APVTS quantized float parameters for factory presets), plus `B_REFIT` calibration fingerprint persistence (`a13b23431654e7ab`) across `prepareToPlay()` (`44100..192000 Hz`, block sizes `{1, 16, 32, 64, 127, 256, 512, 1024}`), dual-`Vibe` voicing transitions and mid-fade reversal, preset switches, quality/bypass/silence/state-restore persistence, and stereo editor audio invariance.

## 5. Spectral & Musical Characterization (`M4.1` vs `B_REFIT`)

Full 66-row measurements (separated strictly from perceptual interpretation) are recorded in [docs/regression/m5-2/spectral-comparison.csv](regression/m5-2/spectral-comparison.csv) and [docs/regression/m5-2/preset-validation.csv](regression/m5-2/preset-validation.csv). Key measured observations (where `studio_b_refit_exp` and `studio_m52_prod` are identical across every column):

- **Optical excursion & notch trajectories (44.1 kHz)**:
  - `classic_pulse`: Upper swept notch shifts from `111.6–1323.4 Hz` (`geom = 322.8 Hz`, `3.57 oct`) in M4.1 to `160.2–2094.4 Hz` (`geom = 525.7 Hz`, `3.71 oct`) in M5.2 (`B_REFIT`). Optical `b` moves from `[0.1726, 0.6723]` (excursion `0.4996`) to `[0.2845, 0.7406]` (excursion `0.4561`); `R1` range drops from `138.3k–1848.6k Ω` to `87.0k–1192.4k Ω`. Rise/fall asymmetry (`1.2069`) is preserved identically.
  - `slow_deep`: Upper notch shifts from `93.7–4327.1 Hz` (`geom = 381.4 Hz`, `5.53 oct`) to `110.5–4989.5 Hz` (`geom = 537.3 Hz`, `5.50 oct`).
  - `medium_pulse`: Upper notch shifts from `111.3–1501.5 Hz` (`geom = 345.2 Hz`) to `160.8–2337.6 Hz` (`geom = 561.8 Hz`).
  - `fast_rotary`: Upper notch shifts from `161.6–305.5 Hz` (`geom = 225.5 Hz`, `0.92 oct`) to `271.8–537.7 Hz` (`geom = 389.7 Hz`, `0.98 oct`); rise/fall asymmetry moves from `1.3704` to `1.4304`.
- **Band energy distribution (Pink Noise @ 44.1 kHz — measured values, NOT uniform across bands)**:
  - On `classic_pulse` pink noise, shifting the notch center upward into `~526 Hz` actually **decreases** energy in `500 Hz–1 kHz` (`-29.49 dB -> -31.79 dB`) and `1–2 kHz` (`-27.68 dB -> -28.59 dB`) while increasing energy in `40–120 Hz` (`-28.85 -> -28.12 dB`), `120–250 Hz` (`-32.95 -> -31.82 dB`), and `4–8 kHz` (`-31.90 -> -31.44 dB`), with AM depth moving from `0.2985` to `0.2757`.
  - Conversely, on `slow_deep` pink noise, `500 Hz–1 kHz` increases (`-31.40 dB -> -29.56 dB`) while `1–2 kHz` decreases (`-28.36 dB -> -31.38 dB`).
  - High-rate sample rates (`48 kHz`, `96 kHz`) preserve the notch trajectory shape accurately (`classic_pulse` `geom`: `525.3 Hz` at 48 kHz, `523.7 Hz` at 96 kHz).
- **12 Factory Presets (`44.1 / 48 kHz`, `Standard / High`)**:
  - `0` clipping events across all `48` preset renders (`m52_vs_exp_max_abs_err = 0.0`), DC offset well within `±5e-4`, stereo correlation preserved in `[0.5746, 0.9998]`, mono fold-down delta `[-1.209, -0.00056] dB`, and LUFS shifts relative to M4.1 spanning `-0.71 LU` (`Deja Lead`) to `+1.69 LU` (`Rotary Fast`), reflecting reduced low-mid notch dwell at fast/shallow settings vs centered mid notch placement at classic pulse settings.

## 6. Real-Time Safety, Stability & Performance

- **Zero RT violations**: `realtime_allocation_test` (0 heap allocations in audio callback), `bypass_transition_test`, `preset_transition_test`, `state_restore_stress_test`, `mono_layout_test`, and `host_sync_*` tests all pass. `AutomationStressTest` (`sweep_min_max_order_convergence`) required aligning `warm` block advancement (`2` blocks in both order branches) in the test harness because the pre-existing `1.0e-4` RMS threshold had masked a `256`-sample (`5.33 ms`) LFO phase offset under M4.1's lower-drive curve (`8.92e-5` vs `2.24e-4` under `B_REFIT`).
- **pluginval (v1.0.3+, strictness level 8, `--skip-gui-tests`, seed `0x7f78bbf`)**: Passed all checks (`SUCCESS`) on `pico2vibe.vst3`.
- **CPU & Footprint ([docs/regression/m5-2/performance-comparison.csv](regression/m5-2/performance-comparison.csv))**:
  - Standalone `-O3` DSP core @ 48 kHz: Eco `375.78 -> 370.62 ns/sample` (`-1.37%`), Standard `407.56 -> 397.68 ns/sample` (`-2.43%`), High `632.16 -> 613.67 ns/sample` (`-2.93%`).
  - JUCE VST3 `m4_benchmark`: comparable or slightly faster across steady/automation/transition/sync scenarios (`~365–383 ns` Quality 0, `~398–417 ns` Quality 1, `~612–638 ns` Quality 2, single jittered outlier on `q2 sr48000 bs32`), `sizeof(Pico2VibeAudioProcessor) = 1256 B` (`+0 B`), `sizeof(DspState) = 13496 B` (`+0 B`).
  - RP2350 Release ARM firmware: `.text = 98568 -> 99360 B` (`+792 B`), `.data = 0 B`, `.bss = 11436 B` (`+0 B`).

## 7. Impact on Prior Sessions, Limitations & Pending Checks

- **Prior DAW Sessions**: Previously saved plugin states reload without error (all 20 APVTS IDs, ranges, defaults, VST3 class IDs `P2vb`/`P2vc`, and factory preset order are unchanged), but now render through `B_REFIT` rather than M4.1 defaults. No user-facing "Legacy" calibration toggle is exposed in Beta 1.
- **Environmental / Local Tooling Limitations**:
  - **Emscripten (`em++` / `emcc`)**: Not installed on this Windows workstation; WebAssembly build (`web/wasm/build_web.sh`) is unexecuted locally and relies on CI (`.github/workflows/web-pages.yml`).
  - **`gh` CLI**: Not installed locally; branch push succeeded, while PR creation/viewing uses the GitHub web URL (no auto-merge).
  - **VST3 `validator` external binary**: `pluginval` skipped `vst3 validator` step because standalone Steinberg `validator` path is unset (`pluginval` native strictness 8 VST3 checks executed and passed).
  - **`pluginval --skip-gui-tests`**: Headless Windows run skipped GUI tests; UI-1 owns future editor construction/telemetry validation.

## 8. Reproduction Procedure & Golden Reference Policy

```powershell
# Desktop analysis & regression tests (configure against desktop_tools/)
cmake -B build/m5-2/desktop -S desktop_tools -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/m5-2/desktop -j 4
ctest --test-dir build/m5-2/desktop --output-on-failure

# Strict runtime bounds verification build (_GLIBCXX_ASSERTIONS on GCC/Clang)
cmake -B build/m5-2/desktop_bounds -S desktop_tools -G Ninja -DCMAKE_BUILD_TYPE=Release -DPICO2VIBE_ENABLE_BOUNDS_CHECK=ON
cmake --build build/m5-2/desktop_bounds -j 4
ctest --test-dir build/m5-2/desktop_bounds --output-on-failure

# Verify M5.2 equivalence against frozen manifest and write CSV to scratch (do NOT overwrite docs/regression/m5-2/)
# To also verify against the pre-edit binary baseline from Section 4, check out origin revision 78d7594
# in a separate worktree, capture the 69 G_studio_b_refit renders into build/m5-2/baseline/g_studio_b_refit_ref.bin
# (format: "M51BRF1\0" header + length-prefixed key/n/left/right float32 records), and pass --verify-baseline-bin.
New-Item -ItemType Directory -Path build/m5-2/scratch -Force | Out-Null
.\build\m5-2\desktop\production_b_refit_equivalence_test.exe `
  --manifest docs/regression/m5-2/golden-reference-manifest.json `
  --verify-baseline-bin build/m5-2/baseline/g_studio_b_refit_ref.bin `
  --export-csv build/m5-2/scratch/audio-equivalence-check.csv
Compare-Object (Get-Content docs/regression/m5-2/audio-equivalence.csv) `
               (Get-Content build/m5-2/scratch/audio-equivalence-check.csv)

# JUCE VST3 build & CTest + pluginval (single-config Ninja Release)
cmake -B build/m5-2/vst -S . -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DPICO2VIBE_BUILD_FIRMWARE=OFF `
  -DPICO2VIBE_BUILD_JUCE_PLUGIN=ON `
  -DBUILD_TESTING=ON `
  -DPICO2VIBE_JUCE_DIR="C:/progs/vst/te2350/build/te2350-vst-ninja-net/_deps/juce-src"
cmake --build build/m5-2/vst -j 4
ctest --test-dir build/m5-2/vst --output-on-failure
.\build\m3-1\pluginval\pluginval.exe --validate-in-process --validate build/m5-2/vst/plugin/juce/Pico2VibePlugin_artefacts/Release/VST3/pico2vibe.vst3 --strictness-level 8 --timeout-ms 120000 --skip-gui-tests --random-seed 0x7f78bbf

# RP2350 Release Firmware (requires $env:PICO_SDK_PATH)
cmake -B build/m5-2/firmware -S . -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DPICO2VIBE_BUILD_FIRMWARE=ON `
  -DPICO2VIBE_BUILD_JUCE_PLUGIN=OFF
cmake --build build/m5-2/firmware -j 4
```

**Freeze Policy for Beta 1**:
- Golden references in [docs/regression/m5-2/](regression/m5-2/) (`production-calibration.json`, `production-fingerprint.txt`, `audio-equivalence.csv`, `spectral-comparison.csv`, `preset-validation.csv`, `performance-comparison.csv`, `golden-reference-manifest.json`) **must never be regenerated to silence a failing test**.
- Pure UI milestones (`UI-1`, `UI-2`, `UI-3`) must pass CTest desktop and VST suites with zero changes to [`src/dsp/`](../src/dsp/), presets, APVTS parameters, or golden reference artifacts (see [AGENTS.md](../AGENTS.md)).
