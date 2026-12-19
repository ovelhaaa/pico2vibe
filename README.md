# LumniVibe

### Optical phase chorus & vibrato

**A virtual lamp. Four light-dependent phase stages. One unmistakable pulse.**

LumniVibe (originally **Pico2Vibe**) is a circuit-inspired digital optical modulation project that explores the organic movement of classic Uni-Vibe-style effects: the asymmetric swell of an incandescent lamp, the response of individual light-dependent resistors (LDRs), and the shifting cancellations of a four-stage phase network.

Originally developed for the RP2350, the project has evolved into a shared C++ DSP engine for embedded hardware, a native VST3 effect, browser-based sound design and reproducible desktop analysis.

[**Try the WASM studio in your browser**](https://ovelhaaa.github.io/pico2vibe/) · [**Windows VST3 builds**](https://github.com/ovelhaaa/pico2vibe/actions/workflows/vst.yml) · [**Technical documentation**](#technical-documentation)

`C++17` · `RP2350` · `JUCE / VST3` · `WebAssembly` · `Beta 1 development`

![LumniVibe VST3 editor with vintage rack controls, photorealistic optical chamber and amber output meters](docs/screenshots/ui-2/editor-lamp-75.png)

*The native JUCE editor at the UI-2 milestone, captured at a diagnostic lamp brightness of 75%.*

## Sound & character

LumniVibe is designed around optical movement rather than a uniformly swept phaser. Lamp inertia and asymmetric LDR response create an evolving phase trajectory; stage mismatch, transistor-inspired nonlinear coloration and optional drift add character without relying on a fixed chorus delay.

- **Optical chorus and vibrato** — classic dry/wet phase cancellation or fully wet movement.
- **Four modulated phase stages per channel** — unequal stage characteristics, calibrated optical resistance curves and smooth temperature-inspired lamp dynamics.
- **Vintage to modern stereo** — focused, mono-friendly classic voices through wider stereo motion for keys, pads and production.
- **Character controls** — drive, tone, feedback, width and optional noise, with deeper optical parameters retained for automation and preset-based tuning.
- **Flexible modulation** — slow swirls, pronounced throb and fast rotary-like movement, manual Rate from 0.02 to 12 Hz, tempo sync and host transport phase lock in the VST3.
- **Three processing quality modes** — Eco, Standard and High, including a lightweight nonlinear antialiasing path in High.
- **16 voicings and 12 VST3 factory presets** — from gentle always-on movement to dark vintage pulse, lead-focused swirl, stereo textures and wet vibrato.

### Inside the optical chamber

The native editor combines an off-white chassis, dark modular panels, tactile controls and amber/orange accents with a photorealistic view of the virtual lamp and four LDRs. The two embedded chamber images are composited without an external asset dependency.

| | |
| :---: | :--- |
| ![Diagnostic optical chamber brightness cycle](docs/screenshots/ui-2/optical-chamber-cycle.gif) | **The optical chamber in motion**<br><br>This recorded diagnostic sweep demonstrates the UI-2 image composition from dark to illuminated and back. Live, read-only DSP telemetry is the next integration milestone (UI-3); the animation is not a recording of live audio-driven modulation in UI-2. |

The editor supports proportional resizing from 1000 × 480 to 2000 × 960 pixels, numeric value entry, keyboard navigation, A/B comparison, preset recall and stereo output meters.

## One engine, four environments

```mermaid
flowchart TD
    DSP["Shared C++ DSP core<br/>Optical model · Phase network · Nonlinear processing"]
    DSP --> VST["JUCE / VST3<br/>Native DAW plugin"]
    DSP --> WEB["WebAssembly<br/>Browser studio"]
    DSP --> MCU["RP2350<br/>PIO / DMA I2S firmware"]
    DSP --> LAB["Desktop tools<br/>CLI · Measurements · Regression tests"]
```

| Target | Purpose | Entry point |
| --- | --- | --- |
| VST3 | Real-time DAW processing, mono/stereo layouts, presets, automation and host sync | [plugin/juce/](plugin/juce/) |
| WebAssembly | Load audio, audition voicings, compare A/B and render using the compiled C++ engine | [Web studio](https://ovelhaaa.github.io/pico2vibe/) |
| RP2350 | Embedded optical modulation with PIO/DMA audio I/O | [Firmware source](univibe_rp2350_dma.cpp) |
| Desktop tools | Offline processing, optical/spectral analysis, controlled comparisons and regression tests | [desktop_tools/](desktop_tools/) |

The shared core lives in [`src/dsp/`](src/dsp/), independently of JUCE, browser APIs and the Pico SDK. The targets share the production optical calibration; their host integration, sample rate, audio I/O and runtime controls can differ.

## Beta 1: the B_REFIT engine

Following controlled comparison and critical listening during M5.1, **B_REFIT** (`cand_b_refit`) was selected as the production optical calibration and frozen in milestone M5.2.

| Production contract | Value |
| --- | --- |
| DSP revision | M5.2 |
| Freeze ID | `LUMNIVIBE_BETA1_BREFIT_V1` |
| Calibration | `B_REFIT` / `cand_b_refit` |
| Processing variant | Studio |
| Calibration fingerprint (varied, seed 1) | `a13b23431654e7ab` |

Compared with the preceding M4.1 calibration, B_REFIT changes the lamp/LDR operating region while retaining the underlying asymmetric timing. In the documented 44.1 kHz classic-pulse probe, the geometric mean of the tracked upper notch moves from approximately 323 Hz to 526 Hz. This is a measured change in the phasing trajectory, not a blanket EQ boost or a claim of exact equivalence to a vintage hardware unit.

The internal **Reference** architecture remains available to C++ and desktop analysis tools for single-lamp, four-cell grey-box experiments. It is deliberately not a public VST3 mode or calibration selector.

See the [production freeze report](docs/m5-2-b-refit-production-freeze.md), [calibration source](src/dsp/production_optical_calibration.hpp) and [engineering policy](AGENTS.md).

## Validation & development status

LumniVibe is a pre-release project, not a finished commercial release. Its technical progress is documented alongside the musical evaluations.

| Evidence | Documented result |
| --- | --- |
| M5.2 production calibration equivalence | 78/78 deterministic cases, bit-exact versus the selected experimental B_REFIT reference |
| UI-2 desktop DSP regression | 35/35 suites passed |
| UI-2 native JUCE regression | 11/11 suites passed |
| UI-2 pluginval | Strictness level 8, headless and GUI checks passed |
| Audio-thread safety | No audio-callback heap allocations in the dedicated test |
| RP2350 | M5.2 firmware compiled; on-device performance and listening remain separate validation tasks |

These are the results recorded in the [M5.2 DSP report](docs/m5-2-b-refit-production-freeze.md) and [UI-2 verification report](docs/UI-2_PHOTOREALISTIC_OPTICAL_CHAMBER.md), not a guarantee for every host or hardware configuration.

The VST3 wrapper preserves coherent parameter snapshots, smoothed 32 ms voicing transitions, 20 ms exact-dry bypass, sample-continuous host phase convergence and global quality/bypass preferences across A/B and factory recall. All 24 APVTS parameter IDs and the 12 factory program indices remain stable through the Beta 1 freeze.

**Compatibility note:** LumniVibe is the visual product identity. For Beta 1 the build version is still `0.9.0`, the technical plugin name and VST3 bundle remain `pico2vibe` / `pico2vibe.vst3`, and IDs `P2vb` / `P2vc` are preserved. Earlier DAW states are compatible with the preserved parameter schema, but may sound different because production now uses B_REFIT.

### Road to Beta 1

- [x] M5.2 — B_REFIT adoption and production DSP freeze.
- [x] UI-1 — LumniVibe visual identity and modular rack interface.
- [x] UI-2 — Photorealistic optical chamber, visual refinement and diagnostics.
- [ ] UI-3 — Read-only, real-time optical telemetry and hardening ([PR #42](https://github.com/ovelhaaa/pico2vibe/pull/42)).
- [ ] Optical Lab and deeper optical editing (planned; current footer is non-interactive).
- [ ] Wider DAW, instrument and hardware listening feedback.

## Get started

### VST3 — Windows x64

Open the [Build VST3 workflow](https://github.com/ovelhaaa/pico2vibe/actions/workflows/vst.yml), choose a successful run and download the `pico2vibe-vst3-windows-x64` artifact if it is still available. Extract and install the complete `pico2vibe.vst3` bundle in your DAW's VST3 location. The host will identify it as **pico2vibe** during the Beta 1 transition.

To build locally, install a C++17 compiler, CMake, Ninja and JUCE (CI uses JUCE 7.0.12):

```bash
cmake -S . -B build/vst -G Ninja -DCMAKE_BUILD_TYPE=Release -DPICO2VIBE_BUILD_FIRMWARE=OFF -DPICO2VIBE_BUILD_JUCE_PLUGIN=ON -DBUILD_TESTING=ON -DPICO2VIBE_JUCE_DIR=/path/to/JUCE
cmake --build build/vst --parallel
ctest --test-dir build/vst --output-on-failure
```

If JUCE is installed as a CMake package, omit `PICO2VIBE_JUCE_DIR`. See the [plugin build and runtime documentation](plugin/README.md) for details. The automated VST3 workflow currently targets Windows x64.

### WebAssembly studio

[Open the live browser studio](https://ovelhaaa.github.io/pico2vibe/) to load audio and experiment without installing a plugin. This separate interface renders audio with the same shared C++ core rather than a JavaScript approximation.

For a local build with Emscripten (`em++` in PATH):

```bash
bash web/wasm/build_web.sh
python3 -m http.server --directory web/dist 8080
```

Open `http://localhost:8080`. The static assets are generated in `web/dist/` and deployed through the [Pages workflow](.github/workflows/web-pages.yml).

### RP2350 firmware

Prerequisites: Pico SDK 2.x, ARM GCC, Ninja, a CMake version supporting preset schema 6, and `PICO_SDK_PATH` configured.

```bash
cmake --preset rp2350-zero
cmake --build --preset rp2350-zero --parallel
```

UF2 output: `build/rp2350-zero/univibe_rp2350_dma.uf2`.

The firmware uses PIO and DMA for bidirectional I2S. Review the pin definitions and board configuration in [the firmware source](univibe_rp2350_dma.cpp) before wiring external audio hardware.

### Desktop tools and reproducible analysis

```bash
cmake -S desktop_tools -B build/desktop_tools -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/desktop_tools --parallel
ctest --test-dir build/desktop_tools --output-on-failure
```

The desktop suite provides offline audio processing, optical trajectories, notch tracking, nonlinear and aliasing analysis, level-matched comparisons, listening packs and golden-reference regression checks. See the [desktop tools guide](desktop_tools/README.md) for command examples.

## Technical documentation

| Topic | Documentation |
| --- | --- |
| Optical model and topology | [M2 optical architecture](docs/m2-optical-reference.md) · [M2.1 calibration](docs/m2-1-optical-calibration.md) |
| Nonlinear processing and antialiasing | [M3 nonlinear characterization](docs/m3-nonlinear-fidelity.md) · [M3.1 low-latency candidates](docs/m3-1-low-latency-antialiasing.md) |
| VST3 real-time architecture | [M4 runtime stability](docs/m4-runtime-stability.md) · [M4.1 host phase convergence](docs/m4-1-phase-convergence.md) |
| Scientific reference architecture | [M5 summary](docs/m5-scientific-summary.md) · [M5.1 ablation and validation](docs/m5-1-calibration-ablation.md) |
| Frozen production engine | [M5.2 B_REFIT adoption](docs/m5-2-b-refit-production-freeze.md) · [Golden reference evidence](docs/regression/m5-2/) · [Freeze policy](AGENTS.md) |
| Native interface | [UI-1 foundation](docs/UI-1_LUMNIVIBE_INTERFACE_FOUNDATION.md) · [UI-2 optical chamber](docs/UI-2_PHOTOREALISTIC_OPTICAL_CHAMBER.md) |
| Earlier validation | [M0/M1 readiness report](docs/m0-m1-readiness.md) |

## Project philosophy

The aim is not to reduce an optical effect to a generic modulation curve, nor to claim a perfect clone of a specific analog unit. LumniVibe is an ongoing exploration of how measured behavior, circuit-inspired modelling, critical listening and efficient real-time DSP can inform a musical instrument effect that works across hardware and software.

Developed by **Alexandre Lunelli da Silva** — [@ovelhaaa](https://github.com/ovelhaaa).
