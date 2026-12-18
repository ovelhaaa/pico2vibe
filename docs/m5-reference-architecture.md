# M5.1 — Reference and Studio Architecture

## 1. Design Goal and Orthogonal Model Axes

M5 establishes an explicit internal distinction between the musical shipping sound (**`ProcessingVariant::Studio`**) and a scientifically defensible analog-oriented circuit baseline (**`ProcessingVariant::Reference`**) inside the shared C++ core ([vibe_core.hpp](../src/dsp/vibe_core.hpp), [optical_model.hpp](../src/dsp/optical_model.hpp)).

Rather than conflating unrelated modeling decisions or duplicating `Vibe::out()`, the internal architecture keeps six model axes orthogonal:

| Axis | Internal Type / API | Production Default | Purpose |
| --- | --- | --- | --- |
| 1. Processing Variant | `ProcessingVariant::{Studio, Reference}` | `Studio` | Separates musical post-processing/sweetening from circuit-oriented Reference path |
| 2. Optical Model | `OpticalMode::{LegacyOptical, ReferenceOptical}` | `ReferenceOptical` | Retains M0/M1 `LegacyOptical` curve for historical regression |
| 3. Optical Topology | `OpticalTopology::{SingleLampReference, StudioStereo}` | `StudioStereo` | Single shared incandescent lamp vs stereo phase-offset second lamp lane |
| 4. Component Calibration | `OpticalModel::configure()` + `nominal_components` | M4.1 calibration + seeded tolerance | Allows exact nominal components (`tolerance = 0`, zero cap/slew jitter) vs physical spread |
| 5. Musical Voicing | `VibeVoicing` (`ClassicChorus` ... `ModernHiFiPhaseVibe`) | `ClassicChorus` | Musical profile and factory preset starting curves (bypassed structurally in Reference) |
| 6. Numerical Quality | `VibeQualityMode::{Eco, Standard, High}` | `Standard` (host/DAW default) | Controls stage coefficient update cadence (8/4/1 samples) and midpoint AA |

VST3, RP2350 firmware, and WASM builds retain **`ProcessingVariant::Studio`** with **no public Reference/Studio parameter** added to the host parameter manifest.

## 2. Studio Preservation

When `processing_variant == ProcessingVariant::Studio` (default) and `nominal_components == false` and `custom_optical_calibration == false`:

- `init_vibes()` executes the exact M4.1 initialization and RNG sequence.
- `modulate_allpass()` and `Vibe::out()` execute the exact M4.1 operation ordering, arithmetic, `StudioStereo` second lamp, `BulbAsym` LFO, adaptive BJT transfer, global feedback, tone tilt, high-feedback clarity, 5.4/7.2 kHz wet low-pass, `studio_process_wet()`, dry/wet `sqrt` power-normalized mix with notch emphasis, optional colored hiss, and `studio_output_gain()`.
- Automated comparison against the frozen M4.1 `desktop_before` binary confirms 100% bit-identical renders across all 12 factory presets in Standard and High quality ([factory-regression.csv](regression/m5/factory-regression.csv)).

## 3. Reference Path Specification (`ProcessingVariant::Reference`)

Selecting `vibe.set_processing_variant(ProcessingVariant::Reference)` configures the minimal physically motivated signal chain grounded in circuit evidence:

1. **Single Virtual Lamp & Shared Optical Excitation**: Forces `OpticalMode::ReferenceOptical` and `OpticalTopology::SingleLampReference` (`optical_frames[0]`), ignoring `StereoWidth` and `DriftAmount`. Both L and R channels share the same incandescent lamp state and four photocell resistances (`kDafxCells[0..3]`).
2. **Sine Excitation & Physical Optical Dynamics**: Uses pure `LfoShape::Sine` electrical drive (`(1 - cos(2*pi*phase))/2`), thermal lamp heating/cooling (`lampAttack`/`lampRelease`), `T^lampGamma`, and per-cell CdS recovery memory (`ldrAttack`/`ldrRelease`).
3. **Asymmetric Four-Stage Grey-Box Network (`model_amount = 1.0`)**: Uses exact DAFx-19 emitter gains `{1.01, 0.98, 0.97, 0.95}`, collector gains `{1.11, 1.09, 1.10, 1.09}`, series `4.7 kOhm + R_ldr[cell]`, asymmetric caps `{15 nF, 220 nF, 470 pF, 4.7 nF}`, and `1 uF` blocking capacitor (`kDcBlockCap`) regardless of `VibeProfile`.
4. **Feedback Circuit Evidence**: Per R.G. Keen's schematic analysis (*The Technology of the Univibe*, GeoFex), the original Shin-ei Uni-Vibe uses local preamp feedback in the transistor phase-splitter driver, **not a global feedback path from stage 4 back to stage 1**. Therefore, `ProcessingVariant::Reference` disables the global feedback loop (`fbl = fbr = 0.0f`) even if a host/test sets `Feedback > 0`. Local transistor stage nonlinearities remain omitted pending physical transistor bias/operating-point measurements (see [m3-nonlinear-fidelity.md](m3-nonlinear-fidelity.md)).
5. **Isolated Creative Additions**: Disabled in Reference:
   - Stereo lamp lane and phase offset
   - Creative random/sinusoidal `Drift`
   - Adaptive BJT input/output overdrive (`bjt_shape_midpoint`) and makeup gain
   - `tone_tilt_process()`, `clarity_boost`, and `wet_antialias_process()` LP
   - `studio_process_wet()` (M/S width boost, mono guard, wet RMS energy comp, vibrato makeup)
   - `studio_output_gain()` adaptive auto-level trim
   - Optional colored analog hiss (`noise = 0`)
   - Nonlinear `sqrt(mix)` + notch-depth gain boost
6. **Circuit-Oriented Chorus/Vibrato Routing**:
   - **Vibrato** (`!mode_chorus`): `100%` wet (`mixed = wet`).
   - **Chorus** (`mode_chorus`): linear resistive sum `mixed = (1 - mix) * dry_raw + mix * wet` (exact `0.5 * dry + 0.5 * wet` at `mix = 0.50`), multiplied only by static `output_gain * panning`.
7. **Deterministic Nominal Components (`set_nominal_components(true)`)**: Disables seeded `cap_tolerance`, `channel_lamp_slew_l/r`, and `OpticalCalibration::tolerance` simultaneously so tolerances are never double-applied. On duplicated mono input (`L == R`) with nominal components, Reference guarantees bit-identical L/R outputs (`max |L - R| == 0`).
8. **Output Safety Separation**: `VibeOutputConditioner` remains external to `Vibe`, enabling callers to inspect:
   - **Raw Reference output** (`conditioner = OFF`),
   - **Safety-conditioned Reference output** (`conditioner = ON`),
   - **Studio-processed output** (`ProcessingVariant::Studio`, `conditioner = ON`).

## 4. Internal Reference API & Test Configurations

Internal C++ entry points on `Vibe` (no public VST parameter exposure):

```cpp
vibe.set_processing_variant(ProcessingVariant::Reference);
vibe.set_nominal_components(true);
vibe.set_optical_calibration(cal); // Optional bounded calibration study
```

Desktop test configurations in [reference_configs.hpp](../desktop_tools/src/reference_configs.hpp) define dedicated Reference scenarios (`ref_chorus_nominal_1hz`, `ref_chorus_nominal_slow`, `ref_vibrato_nominal_2hz`, `ref_chorus_studio_window`, `ref_chorus_varied_components`) independently of the 12 production Studio factory presets.
