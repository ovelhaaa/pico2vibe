# pico2vibe JUCE/VST3 wrapper

This folder contains the 0.9.0 pre-release host-plugin wrapper around the shared DSP core in `src/dsp/vibe_core.hpp`.

The wrapper is intentionally optional so firmware, desktop tools, and WASM builds do not require JUCE.

```powershell
cmake -S . -B build/vst -G Ninja ^
  -DPICO2VIBE_BUILD_FIRMWARE=OFF ^
  -DPICO2VIBE_BUILD_JUCE_PLUGIN=ON ^
  -DPICO2VIBE_JUCE_DIR=C:/path/to/JUCE
cmake --build build/vst -j
```

If JUCE is installed as a CMake package, omit `PICO2VIBE_JUCE_DIR`.

## GitHub Actions

The `Build VST3` workflow builds the Windows x64 Release bundle on pushes to
`main`, pull requests that affect the plugin or shared DSP core, and manual
runs. Download the `pico2vibe-vst3-windows-x64` artifact from the workflow run.
The job also validates the bundle headlessly with pluginval 1.0.4 at strictness
level 8 and publishes the validation log as `pico2vibe-pluginval-windows-x64`.

When Tempo Sync is enabled, the plugin reads BPM from the host transport without
writing over the automatable BPM parameter (supporting synced rates up to `20 Hz` at
`300 BPM / 0.25 beats` while keeping manual `Rate` at `0.02–12 Hz`). The BPM control
remains the fallback for hosts that do not expose tempo, while Tempo Division selects
beats per LFO cycle. Rate remains the active control when sync is disabled.

Transport Phase Lock maintains a continuous sample-accurate host phase trajectory
across contiguous playback once an offset passes the snap guards and is admitted to
correction: sample-continuous exponential convergence ($\tau = 20\text{ ms}$, rate-limited to
$\pm 50\%$ frequency deviation) converges monotonically without overshoot or self-induced resets
across arbitrary block sizes (`1..8192`), while the snap decision itself (`forwardTol` and
boundary `phaseErr`) can depend on the preceding block size. `Drift` is separated cleanly as
a zero-mean offset. Zero-length callbacks do not advance phase or perturb PPQ history, while an
explicit stopped transport on a zero-length callback unlocks tracking so the next playing
block reacquires host phase. Resuming playback, backward PPQ wraps/loops, forward seeks, or
large phase jumps snap the LFO directly to the host phase, while disabling Phase Lock or
providing stopped/invalid transport continues free-running phase smoothly.

With `BUILD_TESTING=ON`, CTest runs 10 JUCE suites covering the smoke test (BPM/PPQ reads,
loop/seek wrapping, stopped/missing transport fallbacks, versioned/legacy state restore,
corrupt-state rejection, mono/stereo layouts) plus dedicated M4/M4.1 tests for host sync
invariance across block sizes `1..4096`, host phase convergence across `1..8192` and
tempo ramps, transport discontinuities, click-free `32 ms` voicing transitions, mono meter
parity, `20 ms` exact-dry bypass and `3.0 s` tail decay, 24-parameter automation
(`SweepMin`/`SweepMax` order independence), concurrent state restoration, and zero
audio-callback heap allocations (`pluginval` strictness 8 passes cleanly).

Editing a sound parameter selects the host-visible `Custom` program. Factory
program changes reset every sound parameter deterministically, and the editor's
preset selector follows program changes made by the DAW.

The A/B buttons keep two independent sound snapshots for fast comparison. Both
slots and the active selection are stored in the project state, while bypass and Quality are
treated as global controls and remains unchanged when switching sides.

## Editor

The native JUCE editor implements the **LumniVibe** vintage-industrial rack foundation at `1000 x 480` logical pixels (matching [`design/current-interface.svg`](design/current-interface.svg); legacy M0 testbench preserved at [`design/legacy-m0-interface.svg`](design/legacy-m0-interface.svg)). Resize proportionally up to `2000 x 960` (`200%`) using the bottom-right grip or the host. The layout separates styling (`ui/LumniVibeTheme.h`, `ui/LumniVibeLookAndFeel.*`), rack modules (`ui/RackPanelComponent.*`), reusable rotary controls (`ui/RotaryControlComponent.*`), the central optical chamber (`ui/OpticalChamberComponent.*`, static procedural placeholder in UI-1 prepared for UI-2 layered raster assets and UI-3 observational state), and segmented amber/orange stereo output peak meters (`ui/StereoMeterComponent.*`).

For Beta 1 host/session/CI compatibility, the VST3 target name (`Pico2VibePlugin`), bundle name (`pico2vibe.vst3`), plugin IDs (`P2vb` / `P2vc`), `getName() == "pico2vibe"`, APVTS parameter IDs, and factory preset bank remain unchanged.

Tab navigates all 19 interactive controls in reading order, arrow keys adjust knobs, and pill value readouts accept direct typed input. Double-click a knob to restore its parameter default. Tooltips explain tempo dependencies and the non-interactive `OPTICAL LAB · COMING SOON` footer placeholder, and controls expose names and values to accessibility clients, including output peak dBFS descriptions.

All eleven knobs, voicing, quality, sync, phase lock and bypass use APVTS attachments. Presets and A/B retain the processor's existing state operations. Disabled controls and their labels use `38%` opacity. Host BPM never overwrites the fallback parameter, and bypass leaves sound controls editable.

The smoke test exercises editor dimensions (`1000 x 480`), `optical_chamber` presence, attachments in both directions, keyboard editing, preset/A-B recall, tempo-dependent enablement, reopening and resizing. Pass an absolute output directory to `Pico2VibePluginTests` to render PNG previews across default, synced, bypassed, and scaled (`125%`, `150%`, `200%`) states for visual inspection.

The factory bank keeps the original six program indices and adds six production
voices. Classic Uni-Vibe, Shin-ei Dark and Deja Lead cover the vintage/lead range;
Voodoo Wide and Modern Hi-Fi provide controlled stereo options; Classic Vibrato,
Hendrix Deep and Psychedelic Slow emphasize pitch and deep optical movement;
Gentle Clean, Rotary Fast, Bass Anchor and Lamp Drift cover utility and texture.
Each program defines the complete sound state, including sweep range, lamp lag,
drift, saturation trim, pre-HPF and output gain.

Factory recall preserves bypass and Quality; project restore restores both.
Quality edits do not select Custom. Switching to or from `High` resets midpoint
antialiasing history without resetting optical motion, LFO phase, or feedback.
Factory sound values are shared with desktop analysis in `src/dsp/factory_presets.hpp`;
plugin IDs and program order are stable. Mono instances duplicate channel 0 through the
existing left-lane optical path with synchronized L/R output metering. Active DSP state
is owned exclusively by the audio thread via lock-free snapshot publication; see
[M4 runtime stability report](../docs/m4-runtime-stability.md) and
[M4.1 host phase convergence report](../docs/m4-1-phase-convergence.md) for architecture,
verification, and benchmarks.
