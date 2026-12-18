# pico2vibe 0.9.0 - pre-release optical vibe

This repository now uses a **single shared DSP core** in `src/dsp/vibe_core.hpp` for:
- RP2350 firmware build
- desktop tooling
- browser WASM preview
- JUCE VST3 plugin

## Embedded (RP2350) build

Prerequisites:
- Pico SDK 2.x
- `cmake` 3.13+
- `ninja`
- ARM GCC toolchain
- `PICO_SDK_PATH` set

Build:
```bash
cmake --preset rp2350-zero
cmake --build --preset rp2350-zero -j
```

UF2 output:
`build/rp2350-zero/univibe_rp2350_dma.uf2`

## Web preview (WASM)

Prerequisites:
- Emscripten (`em++` available in PATH)

Build static web assets:
```bash
web/wasm/build_web.sh
```

Output is generated in `web/dist/`:
- `index.html`
- `app.js`
- `styles.css`
- `vibe_wasm.js`
- `vibe_wasm.wasm`
- `.nojekyll`

Serve locally with any static server, e.g.:
```bash
python3 -m http.server --directory web/dist 8080
```

## GitHub Pages deployment

Workflow: `.github/workflows/web-pages.yml`

- builds on PRs and pushes touching `src/**` or `web/**`
- compiles WASM with Emscripten
- uploads `web/dist` as Pages artifact
- deploys on pushes to `main`

The browser app loads the same C++ DSP core used by firmware via the exported C ABI in `web/wasm/vibe_wasm.cpp`.

## VST3 pre-release

The repository now includes an optional JUCE wrapper in `plugin/juce`. Firmware remains the default build; the plugin can be configured without Pico SDK:

```powershell
cmake -S . -B build/vst -G Ninja ^
  -DPICO2VIBE_BUILD_FIRMWARE=OFF ^
  -DPICO2VIBE_BUILD_JUCE_PLUGIN=ON ^
  -DPICO2VIBE_JUCE_DIR=C:/path/to/JUCE
cmake --build build/vst -j
```

If JUCE is installed as a CMake package, omit `PICO2VIBE_JUCE_DIR`. The plugin exposes the shared DSP parameters, voicing, quality mode, factory presets, smoothed bypass and output metering for host-readiness testing.

The `.github/workflows/vst.yml` workflow builds the Windows x64 VST3 on relevant pushes and pull requests, or on demand. It runs the JUCE smoke tests and pluginval at strictness level 8 before publishing the complete plugin bundle as the `pico2vibe-vst3-windows-x64` artifact.

## Sound design

pico2vibe is a digital optical vibe inspired by classic Uni-Vibe circuits. It uses a four-stage phase network per channel, lamp/LDR-style inertia, component mismatch, nonlinear transistor-style drive and chorus/vibrato modes.

The Classic voicings now favor a more mono-compatible, vintage center image with less automatic wet-level correction, so the optical pulse can breathe. Modern Wide keeps a cleaner, wider and more controlled stereo presentation for hi-fi preview and production use.

The `BulbAsym` LFO shape models an asymmetric bulb-like sweep: the rise is slightly quicker, the decay relaxes more slowly, and both edges remain smooth to avoid audible phase discontinuities during slow modulation.

### Voicings

- Classic Chorus: vintage mono-ish chew, moderate feedback.
- Classic Vibrato: 100% wet pitch/phase wobble.
- Deep Throb: slower, darker, stronger low-mid pulse.
- Modern Wide: cleaner, wider stereo image with brighter feedback.
- Vintage Uni-Vibe Chorus: warm liquid chorus with softened highs and classic feedback.
- Deep Hendrix Swirl: deep, vocal swirl with slower lamp inertia and safe chew.
- Trower Lead: mid-forward lead voice that keeps attack with drive/fuzz.
- Gentle Clean Vibe: slow, subtle clean chord movement.
- Wide Stereo Dream: wide complementary L/R sweep for pads and production.
- Vintage Vibrato: wet vintage wobble without dominant dry.
- Shallow Always-On: low-mix movement for an always-on signal lift.
- Psychedelic Slow Sweep: very slow deep sweep for sustained textures.
- Fast Rotary-ish Vibe: fast vibe shimmer with moderate depth.
- Bass/Synth Friendly Vibe: low-feedback voicing that preserves fundamentals.
- Lo-Fi Lamp Drift: organic asymmetry and lamp drift with mild saturation.
- Modern Hi-Fi Phase Vibe: clean, stable, controlled modern phase-vibe.

### Recommended settings

Guitar clean: Classic Chorus, speed 0.8–1.3 Hz, depth 0.7–0.9.
Lead guitar: Deep Throb, feedback 0.4–0.5.
Keys/pads: Modern Wide, mix 0.55–0.65.

## Model, musical presets and runtime preferences

`VibeVoicing` is the current model/character selector: it chooses Classic/Modern
behavior, optical tuning, feedback profile, LFO shape, chorus/vibrato topology
and circuit-oriented tuning. `set_voicing()` installs that profile and useful
standalone defaults. The plugin then reapplies every APVTS sound parameter, so
APVTS remains the authoritative project state. `currentProgram` is a host/UI
label: musical edits select Custom; it is not a second source of DSP settings.
The public parameter ID `voicing` and all existing program indices are unchanged.

Factory presets are musician-facing parameter sets based on one voicing. The
shared bank in `src/dsp/factory_presets.hpp` supplies both the plugin and desktop
factory analysis. Recalling a preset preserves bypass and Quality. Eco, Standard
and High keep their existing processing behavior; Quality and bypass are global
across A/B slots and stored/restored in the top-level DAW project state. Old A/B
snapshots containing these controls are accepted but cannot override the globals.

## Reference / Studio architecture and status

`src/dsp/vibe_core.hpp` provides an internal `ProcessingVariant` (`Studio` and `Reference`) alongside `OpticalTopology` and `OpticalCalibration`. `Studio` remains the default across the JUCE VST3 plugin, WebAssembly build, RP2350 firmware, and default desktop tool invocations, now frozen at **M5.2 (`LUMNIVIBE_BETA1_BREFIT_V1`)** with production optical calibration **`B_REFIT` (`cand_b_refit`)** defined in [`src/dsp/production_optical_calibration.hpp`](src/dsp/production_optical_calibration.hpp). Historical `cand_a_m41` and ablation candidates remain available via explicit calibration overrides in `desktop_tools`. `Reference` is currently an internal scientific baseline exposed via C++ APIs and `desktop_tools` (`--variant reference`); it uses a single lamp, four asymmetric grey-box cells, nominal component tolerances (selectable), no global feedback, and external `VibeOutputConditioner` conditioning. No public Reference/Studio host parameter is exposed, and raw hardware time-domain trajectories are not yet available to uniquely verify all optical parameters against hardware.

`VibeOutputConditioner` is the final Studio safety chain, ordered DC blocker, auto headroom, soft limiter. `VibeOutputConditionerConfig` permits independent runtime selection at prepare/reset boundaries; compile-time flags supply only defaults. All three remain enabled by default. `ENABLE_TPDF_DITHER` is actually used by the firmware's float-to-PCM24 conversion before quantization. It is never applied by the conditioner or to floating-point VST/WASM output.

See [M0/M1 validation and regression report](docs/m0-m1-readiness.md) for earlier calibration work, [M4 runtime stability, thread safety, and automation reliability](docs/m4-runtime-stability.md) for the M4 VST3 runtime architecture (`docs/regression/m4/`), [M4.1 host phase convergence and final runtime hardening](docs/m4-1-phase-convergence.md) (`docs/regression/m4-1/`), [M5 scientific calibration and reference architecture](docs/m5-scientific-summary.md) (`docs/regression/m5/`, branched from M4.1 commit `8e74c8f`), [M5.1 calibration ablation & validation](docs/m5-1-calibration-ablation.md), [M5.2 B_REFIT production adoption & Beta 1 DSP freeze](docs/m5-2-b-refit-production-freeze.md) (`docs/regression/m5-2/`), and [Beta 1 DSP freeze guidelines](AGENTS.md).

## Runtime stability and host behavior (M4 / M4.1)

- **Audio-thread DSP ownership**: Active `DspState` in the JUCE VST3 wrapper is mutated exclusively on the audio thread. GUI presets, A/B switches, and DAW state restores publish coherent snapshots through `CoherentParamSync` (`plugin/juce/RuntimeSync.h`, hardened in M4.1 for atomic sequence tracking, nested batch parity, and non-clobbering A/B global controls) while `processBlock()` performs zero heap allocations, locks, XML work, or APVTS string lookups.
- **Click-free voicing transitions**: Structural `Voicing` switches crossfade over `32 ms` using two preallocated `Vibe` slots (steady-state processes only one slot; firmware and WASM remain single-instance with `+0 B` static RAM cost).
- **Quality switching & bypass**: Switching to/from `High` clears midpoint antialiasing history without disturbing optical/LFO state. Smoothed bypass ramps linearly over `20 ms` to exact dry pass-through and clears buffered DSP audio history once settled.
- **Host synchronization & tail**: When Tempo Sync + Phase Lock are active, synced LFO rate supports up to `20 Hz` (`300 BPM / 0.25 beats`, while manual `Rate` remains `0.02..12 Hz`) with continuous sample-accurate host phase tracking and sample-continuous exponential phase convergence ($\tau = 20\text{ ms}$) across arbitrary block sizes (`1..8192`) and safe zero-length callback handling. `getTailLengthSeconds()` conservatively reports `3.0 s`.
