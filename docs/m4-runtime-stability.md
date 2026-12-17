# M4 — VST3 Runtime Stability, Thread Safety, and Automation Reliability

Reference commit on `main`: `4b79c00893a43f90ecc76fc24e66a96324d70e8e`
Development branch: `codex/m4-vst-runtime-stability`

## 1. Executive Summary

Milestone M4 hardens the runtime behavior of Pico2Vibe for real-world DAW hosting while preserving the frozen M3.1 sonic identity, optical model, grey-box phase network, nonlinear transfers, antialiasing algorithms, factory presets, and APVTS parameter manifest.

Key verified outcomes:
- **M4.1 Audio-thread DSP ownership**: `Pico2VibeAudioProcessor::DspState` is exclusively mutated on the audio thread during active processing (`processBlock()`), initialized in `prepareToPlay()` / constructor, and never touched by `applyFactoryPreset()`, `setCurrentProgram()`, `selectComparisonSlot()`, or `setStateInformation()`. All 24 APVTS raw parameter atomics are cached once in the constructor and published atomically across preset/state batches via `pico2vibe::runtime::CoherentParamSync`.
- **M4.2 Quality-transition history fix**: `Vibe::set_quality_mode()` resets the six `VibeOversampleState` midpoint buffers cleanly when entering or leaving `VibeQualityMode::High` and short-circuits same-mode calls as exact no-ops. The `-29.95 dBFS` (`0.0317882`) stale-audio burst after 3 seconds of silence dropped below **`-120 dBFS`** (measured `6.684e-43`, clamped at `-300.000 dBFS`), with zero reset of optical brightness or LFO phase across 320 transition matrix tests.
- **M4.3 Host synchronization invariance**: Separating continuous `double` host base phase from a bounded leaky zero-mean `drift_phase_offset`, extending `tempo_synced_lfo_rate_hz()` to **`20.0 Hz`** (`kSyncedLfoRateMaxHz`) when `tempo_sync` is active (keeping manual `LfoRateHz` at `0.02..12.0 Hz`), and replacing per-block phase slams with a 2-tier continuity/tracking policy reduced block-size divergence (`64` vs `2048` and irregular partitions, `44.1..192 kHz`, up to `300 BPM / 0.25 beats = 20 Hz`) from `-16.29 dB` / `-53.89 dB` down to **`-300.000 dB`** across all 37 invariance scenarios.
- **M4.4 Click-free voicing transitions**: Preallocated dual `Vibe` slots inside the JUCE wrapper crossfade over **`32 ms`** using a constant-sum raised-cosine window (`0.5 - 0.5*cos(pi*t)`), preserving LFO/host phase and avoiding steady-state dual processing or heap allocation. Sustained-sine switch discontinuities dropped from `0.219839` to **`0.008207`** (`Hendrix Deep -> Modern Hi-Fi`) and from `0.093299` to **`0.004795`** (`Psychedelic Slow -> Rotary Fast`), with zero firmware or WASM RAM overhead.
- **M4.5 Mono consistency**: Evaluated Options A (left-lane), B (`0.5*(L+R)` fold-down), and C (`SingleLampReference`) across all 12 presets; retained Option A for session preservation and to avoid up to `-0.978 dB` stereo fold loss on wide presets while mirroring `outputMeterRight = outputMeterLeft` in mono and clearing extra channels.
- **M4.6 Automation & real-time safety**: Fixed sequential `SweepMin`/`SweepMax` destructive clamping in `sanitize_user_params()`, stressed all 24 parameters continuously and randomly, and verified **`0` heap allocations inside `processBlock()`** (`realtime_allocation_test`).
- **M4.7 Bypass & tail reporting**: Replaced asymptotic exponential bypass smoothing with a `20 ms` linear ramp reaching exact `0.0f`/`1.0f` dry pass-through, clearing DSP audio history once on settled bypass (`0.139545` leaked peak eliminated to **`0.0`**), and updated `getTailLengthSeconds()` from `0.05 s` to **`3.0 s`** based on measured noise-free worst-case decay (`1.9481 s` in VST `48 kHz` and `2.8579 s` in core `192 kHz`).
- **Sound & build preservation**: `vst_param_manifest` is byte-identical (`1074` bytes), all `192` static factory WAV renders (`Standard` and `High`) are **bit-identical** (`0` changed metrics across `5,181 + 5,217 = 10,398` values, `0` changed SHA256 hashes), steady-state VST3 CPU improved (`-2.08%` median `ns/frame`, max `+2.36% < +5%`), desktop CTest (`15/15`), JUCE CTest (`9/9`), `pluginval` strictness level 8 (`SUCCESS`), WASM (`em++`), and RP2350 ARM32 firmware (`-DPICO_ON_DEVICE=1`, zero `-Wdouble-promotion` warnings, `univibe` unchanged at `6156` bytes) all pass.

---

## 2. Root-Cause Analysis for Each Confirmed Problem

| ID | Bug / Risk | Confirmed Root Cause on `4b79c00` | Impact |
| :--- | :--- | :--- | :--- |
| **M4.1** | Cross-thread DSP race & torn presets | `syncParametersToDsp()` directly mutated `dsp->vibe`, `currentVoicing`, and `currentQuality` from GUI/host threads (`applyFactoryPreset()`, `restoreSoundState()`, `selectComparisonSlot()`) concurrently with `processBlock()`. `applyFactoryPreset()` also executed 39 unguarded APVTS writes (first defaults, then preset values) while `processBlock()` polled APVTS string keys (`getRawParameterValue`) without batch framing. | Concurrent `init_vibes()` / `reset_audio_state()` during `Vibe::out()`, torn preset hybrids, non-RT overhead on every audio block. |
| **M4.2** | Stale High-quality audio reappearing after silence | `Vibe::bjt_shape_midpoint()` and `Vibe::soft_clip_cubic_midpoint()` update the six `VibeOversampleState` instances (`input/output/feedback_sat_os_l/r`) only in `High`. Switching to `Standard`/`Eco` froze `x1`, `y1`, `lp`, and `primed=true`. Returning to `High` even after 3 s of digital silence evaluated `0.25*y1 + 0.5*y_mid + 0.25*y_cur` against frozen history. | Reproducible `-29.95 dBFS` (`0.0317882`) impulse/tone transient on return to `High` over silence. |
| **M4.3** | Buffer-size-dependent host sync & 12 Hz ceiling mismatch | `tempo_synced_lfo_rate_hz()` clamped synced rate to `kLfoRateMaxHz = 12.0f` while `300 BPM / 0.25 beats` requests `20.0 Hz`. `syncLfoPhaseToHost()` overwrote `set_lfo_phase(ppq / division)` at callback boundaries only, discarding accumulated `Drift` at buffer edges and fighting internal 12 Hz increment at >12 Hz. `EffectLFO::setPhase()` cast `phase * 4294967296.0f` near `1.0f`, invoking float-to-`uint32_t` UB. | Severe buffer-size divergence (`64` vs `2048`): `-16.29 dB` at 240 BPM / 0.25 beats (`Drift=0`) and `-53.89 dB` at 120 BPM with `Drift=0.014`. |
| **M4.4** | Audible clicks on voicing switches | `Vibe::set_voicing()` overwrote `smoothed_user`, recomputed time constants, re-initialized allpass filters (`init_vibes()`), and zeroed phase/feedback state (`reset_audio_state(false)`) instantaneously inside active audio. | Sample-to-sample jumps of `0.219839` (`Hendrix Deep -> Modern Hi-Fi`) and `0.093299` (`Psychedelic Slow -> Rotary Fast`). |
| **M4.5** | Mono meter asymmetry | `processBlock()` duplicated channel 0 into both DSP lanes and wrote only `mixedL` to `dstL`, yet stored un-mirrored right-lane peak into `outputMeterRight`. | On mono tracks, `Hendrix Deep` reported `meterL=0.212047` vs `meterR=0.089680`. |
| **M4.6** | `SweepMin` / `SweepMax` sequential clamp divergence | `sanitize_user_params()` clamped `sweep_max` against current `sweep_min`. Decreasing `SweepMax` before `SweepMin` (e.g., `(0.80, 0.90) -> (0.20, 0.50)`) clamped `sweep_max` to `0.80` on the first write and retained `(0.20, 0.80)` after the second write. | Parameter divergence depending on automation update order. |
| **M4.7** | Bypass stale audio leak & underestimated tail | Exponential bypass coefficient never reached exact `0.0f` in bounded callbacks, kept feeding live audio into `dsp->vibe`, and cleared nothing upon settling (`0.139545` leaked peak on un-bypass over silence). `getTailLengthSeconds()` hardcoded `0.05 s` whereas even default `Classic Uni-Vibe` decays over `~0.16 s` (`-96 dBFS`) and worst-case feedback reaches `~1.95 s` (VST `48 kHz`) to `2.86 s` (core `192 kHz`). | Host premature tail truncation & leaked buffered signal on un-bypass. |

Pre-modification details are preserved verbatim in [m4-runtime-architecture-before.md](m4-runtime-architecture-before.md).

---

## 3. Before and After Measurements

| Metric | M3.1 Baseline (`4b79c00`) | M4 Verified After | Source |
| :--- | :--- | :--- | :--- |
| **M4.2 Stale High -> Standard -> 3s Silence -> High Peak** | `0.0317882` (`-29.95 dBFS`) | `6.684e-43` (`-300.000 dBFS`) | [quality-silence-history.csv](regression/m4/quality-silence-history.csv) |
| **M4.3 Scenario A (120 BPM, div 0.25, Drift 0, 64 vs 2048)** | `-121.012 dB` | `-300.000 dB` | [host-sync-invariance.csv](regression/m4/host-sync-invariance.csv) |
| **M4.3 Scenario B (120 BPM, div 0.25, Drift 0.014, 64 vs 2048)** | `-53.891 dB` | `-300.000 dB` | [host-sync-invariance.csv](regression/m4/host-sync-invariance.csv) |
| **M4.3 Scenario C (240 BPM, div 0.25, Drift 0, 64 vs 2048)** | `-16.286 dB` | `-300.000 dB` | [host-sync-invariance.csv](regression/m4/host-sync-invariance.csv) |
| **M4.3 Scenario D (240 BPM, div 0.25, Drift 0.014, 64 vs 2048)** | `-16.397 dB` | `-300.000 dB` | [host-sync-invariance.csv](regression/m4/host-sync-invariance.csv) |
| **M4.4 Switch Delta: Classic Uni-Vibe -> Voodoo Wide** | `0.019256` (pre `0.007863`) | `0.010843` (ctrl `0.009682`) | [preset-transitions.csv](regression/m4/preset-transitions.csv) |
| **M4.4 Switch Delta: Hendrix Deep -> Modern Hi-Fi** | `0.219839` (pre `0.011585`) | `0.008207` (pre `0.011810`) | [preset-transitions.csv](regression/m4/preset-transitions.csv) |
| **M4.4 Switch Delta: Psychedelic Slow -> Rotary Fast** | `0.093299` (pre `0.004153`) | `0.004795` (ctrl `0.004795`) | [preset-transitions.csv](regression/m4/preset-transitions.csv) |
| **M4.5 Mono Meter Mismatch (`|meterL - meterR|`)** | `0.122367` (`0.212047` vs `0.089680`, Hendrix Deep) | `0.000000` (all 12 presets, 44.1/48/96 kHz) | [mono-layout.csv](regression/m4/mono-layout.csv) |
| **M4.6 `SweepMin`/`SweepMax` Order Convergence** | `(0.20, 0.80)` on target `(0.20, 0.50)` | Converges identically (`8.92e-5` audio delta) | [automation-stress.csv](regression/m4/automation-stress.csv) |
| **M4.7 Un-bypass Over Silence Leaked Peak** | `0.139545` | `0.000000e+00` (`44.1/48/96 kHz`) | [bypass-transitions.csv](regression/m4/bypass-transitions.csv) |
| **M4.7 Bypass Settled Dry Convergence Error** | Exponential asymptotic (`> 0`) | `0.000000e+00` (`44.1/48/96 kHz`) | [bypass-transitions.csv](regression/m4/bypass-transitions.csv) |
| **M4.7 Reported `getTailLengthSeconds()`** | `0.05` | `3.0000` (covers `1.9481 s` VST / `2.8579 s` core worst case) | [tail-measurements.csv](regression/m4/tail-measurements.csv) |
| **M3.1 vs M4 Factory Renders (Standard & High)** | Frozen baseline (`192` WAVs) | `0` changed metrics, `0` changed WAVs (`bit_identical=1`) | [factory-regression.csv](regression/m4/factory-regression.csv) |
| **Steady-State CPU `ns/frame` Median Delta** | Baseline (`0.00%`) | `-2.08%` (`min -13.03%`, `max +2.36%`) | [cpu-summary.csv](regression/m4/cpu-summary.csv) |
| **Audio Callback Heap Allocations** | Uninstrumented | `0` allocations observed | `realtime_allocation_test` |

---

## 4. Thread Ownership Model

Mutable DSP processing state lives in `Pico2VibeAudioProcessor::DspState`, declared via pimpl in `plugin/juce/PluginProcessor.h` and defined in `plugin/juce/PluginProcessor.cpp`:

1. **Exclusive audio-thread ownership during processing**: Only `processBlock()` touches `dsp->vibes[0..1]`, `dsp->outputConditioner`, `dsp->inL/inR/zeroBuf/outL/outR`, `dsp->activeSlot`, crossfade counters, `dsp->bypassEffectLevel`, or transport continuity state (`dsp->transportLocked`, `dsp->prevPpq`, `dsp->prevBpm`, `dsp->expectedNextPpq`).
2. **Lifecycle synchronization (JUCE guarantees)**: Constructor initializes `dsp` and `paramSync`; `prepareToPlay()` configures both `Vibe` slots, precalculates crossfade/bypass step sizes, clears `hasProcessedAudioAfterPrepare = false`, and resets `outputConditioner` before processing begins; `releaseResources()` clears transient runtime flags without deallocating preallocated DSP memory.
3. **Non-RT serialization**: GUI message-thread handlers and host state callbacks (`applyFactoryPreset()`, `setCurrentProgram()`, `selectComparisonSlot()`, `getStateInformation()`, `setStateInformation()`, `createSoundState()`, `restoreSoundState()`) coordinate exclusively via `stateControlLock` (`juce::CriticalSection`) and APVTS state trees. `stateControlLock` is **never acquired by `processBlock()` or `parameterChanged()`**, eliminating priority inversion and deadlock risk.
4. **Re-entrant program suppression**: Replaced raw `std::atomic<bool>` with RAII `ScopedProgramTrackingSuppress` over `std::atomic<int> suppressProgramTrackingCount`, preventing overlapping or nested restore/preset calls from prematurely clearing suppression.
5. **Cached raw pointers**: Constructor caches `voicingParamPtr`, `qualityParamPtr`, `bypassParamPtr`, `phaseLockParamPtr`, and `vibeParamPtrs[20]` (`std::atomic<float>*`), eliminating all string lookups from `processBlock()`. Telemetry flows one way (`processBlock()` -> atomics -> GUI).

---

## 5. Parameter Publication Mechanism

Implemented in [`plugin/juce/RuntimeSync.h`](../plugin/juce/RuntimeSync.h) as `pico2vibe::runtime::CoherentParamSync` (zero JUCE dependencies, header-only, bounded fixed storage):

- **Triple-buffered latest-wins mailbox + epoch bracket**:
  - Single-parameter host/GUI automation flows directly into APVTS `std::atomic<float>*` slots.
  - Multi-parameter state changes (`applyFactoryPreset()` and `restoreSoundState()`) execute under `stateControlLock`, compute the entire target `AudioParamSnapshot` (24 controls plus `preserveLiveGlobals`) up front, write it into a spare slot of the 3-slot mailbox, flip the atomic `middle` index with `kDirtyMask (0x04)`, and increment `batchEpoch` to an **odd** value with `std::memory_order_seq_cst`.
  - When `preserveGlobalControls` applies (factory preset recall and A/B slot switch), `preserveLiveGlobals = true` tells `readCoherentSnapshot()` to overlay live `qualityParamPtr` and `bypassParamPtr` atomics onto any mailbox snapshot so host automation on global `bypass` / `quality` stays authoritative throughout the batch window without exposing partial sound writes. Full session restore (`setStateInformation()`) keeps `preserveLiveGlobals = false`.
  - Only **after** calling `beginBatchPublish(snap)` do non-RT callers update individual APVTS parameters (`applyFactoryPreset()` computes all 20 defaults + 17 preset overrides into `snap` first and writes each parameter once, removing the M3.1 double-write). On completion, `endBatchPublish()` increments `batchEpoch` to the next **even** value (`seq_cst`).
- **Wait-free audio-thread read (`readCoherent`)**:
  1. Load `batchEpoch` (`acquire`) + `seq_cst` fence. If odd (non-RT batch currently writing APVTS), immediately call `consumeMailbox()` (bounded `middle.exchange` if dirty, zero retries, zero waits) to obtain the complete pre-committed snapshot.
  2. Otherwise read the 24 cached APVTS `std::atomic<float>*` pointers directly via `buildRawSnapshot()`.
  3. Issue a `seq_cst` fence and re-read `batchEpoch`. If it changed during step 2, discard the partial raw read and call `consumeMailbox()`.
- **Overflow / high-rate behavior**: Strictly wait-free (`O(1)`, zero retry loops). Rapid consecutive batch requests safely overwrite unused slots in the latest-wins triple buffer; the audio thread always observes a complete, coherent `AudioParamSnapshot`.

---

## 6. Quality Transition Strategy

Modified `Vibe::set_quality_mode(VibeQualityMode)` in [`src/dsp/vibe_core.hpp`](../src/dsp/vibe_core.hpp#L1800-L1824):

1. Validate enum input (`Eco`, `Standard`, `High`, defaulting unknown values to `Standard`).
2. **Exact no-op when unchanged**: If `next == quality`, return immediately without resetting any state.
3. **Scoped midpoint invalidation**: When `quality == High || next == High`, call `.reset()` on the six `VibeOversampleState` midpoint history structs (`input_sat_os_l/r`, `output_sat_os_l/r`, `feedback_sat_os_l/r`), clearing stale `x1`, `y1`, `lp`, and `primed` flags.
4. **Full preservation of musical state**: `OpticalModel`, `EffectLFO`, `PhaseStage[8]`, `GreyBoxStage[8]`, feedback memory (`fbl/fbr/fb_mid/fb_env`), tone filters, and `VibeOutputConditioner` remain completely intact. Continuous static `Eco`, `Standard`, and `High` runs are unaltered (`max_abs_diff = 0.0` across all 192 factory renders).

---

## 7. Host Synchronization Policy

Implemented across [`src/dsp/vibe_core.hpp`](../src/dsp/vibe_core.hpp#L56-L132) (`EffectLFO` lines 1102–1192) and [`plugin/juce/PluginProcessor.cpp`](../plugin/juce/PluginProcessor.cpp#L490-L541):

- **Frequency ceiling separation**:
  - Manual `LfoRateHz` keeps its existing `0.02..12.0 Hz` public parameter range (`kLfoRateMaxHz = 12.0f`).
  - Synced mode (`TempoSync >= 0.5f`) in `tempo_synced_lfo_rate_hz()` uses `kSyncedLfoRateMaxHz = 20.0f` so the full DAW matrix up to `300 BPM / 0.25 beats = 20.0 Hz` matches the transport trajectory coherently.
- **Guard for embedded firmware**: All double-precision host phase-lock state in `EffectLFO` / `Vibe` is compiled under `#if VIBE_ENABLE_HOST_PHASE_LOCK` (`0` when `PICO_ON_DEVICE`, `1` otherwise), preserving zero `double` usage and zero `-Wdouble-promotion` warnings on RP2350.
- **UB fix in `EffectLFO::setPhase(float)`**: Clamped near-unity values `(phase >= 0.99999994f) -> 0.0f` in pure `float` before casting `clamped * 4294967296.0f` to `uint32_t`.
- **Separated phase + leaky drift**: While host phase lock is active, `EffectLFO::processSample()` advances `double host_base_phase` by `host_phase_inc` per sample and applies creative `Drift` as a bounded (`±0.10` cycle), zero-mean leaky-integrated `drift_phase_offset` (`drift_phase_offset += (freq * drift_mod - 2.0f * drift_phase_offset) * inv_sr`), so Drift never induces callback-boundary snaps.
- **2-tier host transport tracking in `processBlock()`**:
  - **Tier 1 (Hard snap)**: Applied on transition into locked playback, missing prior lock, backward PPQ wrap/loop (`ppq < prevPpq - 1e-6`), large forward seek (`|ppq - expectedNextPpq| > max(0.01, 0.5 * prevBlockBeats)`), or phase drift `> 0.02` cycles.
  - **Tier 2 (Sample-exact / smooth chase)**: On ordinary contiguous callbacks, `host_base_phase` runs uninterrupted without snapping (giving `-300.000 dB` block-size invariance); small fractional phase discrepancies (`> 1e-6` cycles, e.g. from host rounding or tempo ramps) gently slew `effectiveInc` over `20 ms` clamped to `[0.5 * baseInc, 1.5 * baseInc]`.
  - **Unlock**: Stopped playback, invalid/NaN/Inf playhead fields, missing PPQ/BPM, or disabling `phase_lock` / `tempo_sync` smoothly release `host_phase_locked = false`, continuing free-running from the last effective phase without jumping.

---

## 8. Preset and Voicing Transition Strategy

Implemented exclusively inside the VST3 wrapper (`DspState` in `plugin/juce/PluginProcessor.cpp`):

1. **Preallocated dual slots**: `DspState` holds two `Vibe` instances (`vibes[0]`, `vibes[1]`) and outputs (`outL[2]`, `outR[2]`). Only `vibes[activeSlot]` runs in steady state (`0%` permanent CPU doubling, `0` temporary heap allocations). Firmware (`static Vibe univibe`) and WASM (`VibeHandle` single `Vibe engine`) are completely untouched.
2. **`32 ms` constant-sum raised-cosine crossfade**: When `snap.voicing` changes during active audio (`hasProcessedAudioAfterPrepare && !settledBypass`), the processor configures the idle slot `1 - activeSlot` with the new voicing, snaps its parameter smoothers (`snap_smoothed_params()`) so old filter/knob targets don't slew in late, copies LFO phase and host phase-lock/drift state from the active slot, and crossfades over `round(0.032 * sampleRate)` samples using `wIn = 0.5 - 0.5*cos(pi * t)`, `wOut = 1 - wIn` (avoiding `+3 dB` equal-power boost on correlated signals).
3. **Zero-click session startup and same-voicing updates**: Changes arriving before `hasProcessedAudioAfterPrepare` (e.g., DAW project load prior to playback) or during settled bypass apply directly to `activeSlot` without triggering a crossfade. Same-voicing preset/automation edits smooth normally via `Vibe` parameter ramps without invoking `set_voicing()` or activating the second instance.
4. **Bounded rapid-switch policy**:
   - Reverting back to the outgoing voicing mid-fade swaps `activeSlot` cleanly and mirrors `crossfadePos = crossfadeLength - crossfadePos`.
   - A 3rd distinct voicing requested before an active fade finishes waits deterministically until completion and is picked up on the next block (bounded to 1 active fade at a time, zero unbounded queuing).
   - Shared single `VibeOutputConditioner` processes post-crossfade wet audio smoothly.

---

## 9. Mono Behavior

Evaluated three mono options across all 12 factory presets at 48 kHz using the standalone baseline mono probe:

| Option | Design | Measured Behavior Across 12 Presets | Verdict |
| :--- | :--- | :--- | :--- |
| **A. Left-Lane (M3.1/M4)** | Duplicate mono ch 0 into `inL`/`inR`, run stereo DSP, return `mixedL`, mirror `outputMeterRight = outputMeterLeft` | `Classic Uni-Vibe rms=0.06961`, `Voodoo Wide rms=0.06741`, exact continuity with M3.1 stereo left channel (`mono_vs_stereo_l_diff = 0.0`) | **Selected (with meter fix)** |
| **B. Stereo Fold-Down** | Run stereo DSP, return `0.5 * (L + R)` | Comb attenuation on wide presets: `Voodoo Wide -0.978 dB`, `Psychedelic Slow -0.611 dB`, `Hendrix Deep -0.461 dB` | Rejected (unintended cancellation on wide presets) |
| **C. Single-Lamp Reference** | Force `single_lamp_reference = true` when mono | Changes voicing gain/character away from Studio mono sessions (`Hendrix Deep rms=0.08329` vs `0.07343`) | Rejected (alters existing mono sound & `VibeVoicing` tonal character) |

**Changes made in `processBlock()`**: Retained Option A audio lane parity, added zero-frame/zero-channel early return, cleared any host channels `>= 2`, and fixed mono output metering by setting `blockPeakR = blockPeakL` when `channels == 1` (`meter_diff = 0.0` verified in [mono-layout.csv](regression/m4/mono-layout.csv)).

---

## 10. Bypass and Tail Behavior

- **Linear bypass transition (`20 ms`)**: `bypassEffectLevel` ramps linearly between `1.0f` and `0.0f` in fixed per-sample increments `1.0f / round(0.020 * sampleRate)`, reaching **exact** `0.0f` (exact dry pass-through `dry_converge_err = 0.0`) and `1.0f` (zero gain coloring) across `44.1`, `48`, and `96 kHz` ([bypass-transitions.csv](regression/m4/bypass-transitions.csv)).
- **Obsolete-audio elimination**: When bypass settles (`bypassEffectLevel <= 0.0f && snap.bypass`), both pre-loop, per-chunk, and post-loop guards invoke `clearBypassAudioHistory()` once: finishing any pending crossfade slot swap, calling `Vibe::clear_audio_history_keep_modulation()` (clears phase cells, feedback, envelope, tone, pre-HPF, and midpoint states while retaining optical modulation/LFO continuity), resetting `outputConditioner`, and feeding preallocated `dsp->zeroBuf` to `Vibe::out()`. Result after 1 kHz loud excitation + un-bypass onto silence: **`0.000000e+00`** vs `0.139545` baseline.
- **Global controls**: Bypass and Quality stay top-level global across A/B switches and factory preset recalls (`BypassTransitionTest` verified). Musical parameter changes made while bypassed take effect immediately upon un-bypass (`param_edit_respected = 1`).
- **Tail length (`getTailLengthSeconds()`)**: Measured with noise disabled (`noise_amount = 0.0`) across all 12 factory presets plus worst-case high-feedback + 8 Hz HPF (`fb = 0.65`, `mix = 1.0`, `pre_hpf_hz = 8.0`):
  - Standard factory presets (`44.1..192 kHz`): longest `-96 dBFS` decay is `Psychedelic Slow` at **`0.3056 s`** (`44.1 kHz`).
  - VST worst-case (`Psychedelic Slow + fb=0.65 + HPF 8 Hz`, 0.5 s excitation): `t96 = 1.9334 s` (`44.1 kHz`), `1.9481 s` (`48 kHz`), `0.3460 s` (`96 kHz`), `0.3344 s` (`192 kHz`).
  - Core worst-case (`Classic Chorus + fb=0.65 + HPF 8 Hz`, 2.0 s 100 Hz burst): reached `t96 = 2.8579 s` at `192 kHz`.
  - Updated `getTailLengthSeconds()` conservatively to **`3.0`** seconds (exact `3` reported by `pluginval`). Intentional analog noise (`noise_amount > 0`) is documented as continuous self-noise rather than input decay, without artificial gating.

---

## 11. Automation Validation

- **`SweepMin` / `SweepMax` order independence**: Removed cross-clamping between `sweep_min` and `sweep_max` inside `sanitize_user_params()` in [`src/dsp/vibe_core.hpp`](../src/dsp/vibe_core.hpp#L573-L600); both parameters now clamp independently to `[0.0f, 1.0f]`, while modulation targets sort `min(a, b)` / `max(a, b)` coherently at evaluation time. Sequential automation order `(0.80, 0.90) -> (0.20, 0.50)` converges identically regardless of parameter order (`8.9183e-5` residual transient difference in [automation-stress.csv](regression/m4/automation-stress.csv)).
- **24-parameter stress matrix**: Exercised continuous 300-block sweeps across all 24 APVTS parameters, 240 alternating min/max jumps, 400 blocks of concurrent random automation + `setStateInformation()` restores, `prepareToPlay()` / `releaseResources()` cycles (`44.1..192 kHz`), and zero-length callbacks (`nan_count = 0` across all scenarios).
- **Zero callback allocations**: [`RealtimeAllocationTest.cpp`](../plugin/juce/tests/RealtimeAllocationTest.cpp) overrides global `operator new` / `new[]` with an audio-thread guard around `processBlock()` across active processing, quality switching, voicing crossfades, parameter automation, bypass toggling, and zero-length blocks — **verified `0` heap allocations inside `processBlock()`**.

---

## 12. CPU and Memory Comparison

### CPU Summary (3x Alternating M3.1 Baseline vs M4, Release `-O3 -DNDEBUG`)

Full 60-cell matrix (`3 qualities × 3 sample rates × 6 block sizes + transition stress cases`) recorded in [cpu-summary.csv](regression/m4/cpu-summary.csv):

| Scenario | Sample Rate | Block Size | M3.1 Median `ns/frame` | M4 Median `ns/frame` | Delta % | M3.1 Worst `us` | M4 Worst `us` |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| `steady` (all 54 cells) | `44.1/48/96k` | `32..1024` | `925.448..1750.804` | `906.901..1586.213` | **median `-2.08%`** (`-13.03%..+2.36%`) | — | — |
| `steady` Standard (`q=1`) | `48000` | `64` | `1121.335` | `1019.194` | `-9.11%` | `594.4` | `775.5` |
| `steady` Standard (`q=1`) | `48000` | `256` | `1033.803` | `1013.565` | `-1.96%` | `1802.8` | `915.9` |
| `steady` High (`q=2`) | `48000` | `64` | `1715.746` | `1529.852` | `-10.83%` | `2740.5` | `947.8` |
| `steady` High (`q=2`) | `48000` | `256` | `1590.460` | `1586.213` | `-0.27%` | `3009.9` | `2755.0` |
| `automation` (`q=2`) | `48000` | `64` | `1625.790` | `1528.540` | `-5.98%` | `3212.3` | `837.1` |
| `automation` (`q=2`) | `48000` | `256` | `1530.703` | `1521.463` | `-0.60%` | `1211.9` | `2965.9` |
| `quality_transition` (`q=2`) | `48000` | `64` | `1234.135` | `1197.867` | `-2.94%` | `8615.2` | `4448.5` |
| `quality_transition` (`q=2`) | `48000` | `256` | `1172.706` | `1148.379` | `-2.07%` | `1641.4` | `3480.2` |
| `voicing_transition` (every 8 blks, `q=2`) | `48000` | `64` | `1728.494` | `3193.873` | `+84.78%` | `3097.5` | `3547.7` |
| `voicing_transition` (every 8 blks, `q=2`) | `48000` | `256` | `1562.333` | `2712.552` | `+73.62%` | `2887.2` | `5487.3` |

Note: Steady-state and automation blocks are faster in M4 because cached `std::atomic<float>*` pointers replace ~26 per-block APVTS string lookups. During an active `32 ms` voicing crossfade, both `Vibe` instances execute transiently (`+73.6%..+84.8%` in a continuous switch loop), returning immediately to single-instance steady-state cost upon completion.

### Memory Summary

Recorded in [memory-summary.csv](regression/m4/memory-summary.csv):

| Component | M3.1 Bytes | M4 Bytes | Delta | Notes |
| :--- | :---: | :---: | :---: | :--- |
| `Vibe` (desktop / VST3 x64) | `6168` | `6208` | `+40 B` | Double host phase-lock fields + alignment in `EffectLFO` (`32 -> 64 B`) |
| `Vibe` (`PICO_ON_DEVICE=1` x64) | `6168` | `6168` | `+0 B` | Host phase lock compiled out |
| `univibe` (`Vibe`, RP2350 ELF, ARM32) | `6156` | `6156` | `+0 B` | Total firmware `.bss = 11428 B` unchanged (`.text: 94480 -> 94664 B`) |
| `OpticalModel` / `VibeOutputConditioner` | `1816` / `36` | `1816` / `36` | `+0 B` | Unchanged |
| `Pico2VibeAudioProcessor` (x64) | `704` | `1232` | `+528 B` | Cached parameter pointers + `CoherentParamSync` 3-slot mailbox + telemetry |
| `DspState` (VST3 wrapper x64) | `6720` | `13440` | `+6720 B` | Preallocated dual `Vibe` slots + `zeroBuf` + transition/bypass/transport state |
| Total persistent VST3 (`Processor + DspState`) | `7424` | `14672` | `+7248 B` | ~7.1 KiB per plugin instance; `0` temporary transition heap allocations |

---

## 13. Compatibility Analysis

- **Parameter manifest**: `vst_param_manifest.exe` matches `docs/regression/m4/parameter-manifest.csv` and M3.1 baseline byte-for-byte (`1074` bytes, 24 parameters, identical IDs, ranges, defaults, and units).
- **Static sonic identity**: `dsp_validate` renders across all 12 factory presets (`factory_0..factory_11`, 8 signals each) match the M3.1 baseline **bit-for-bit** in both `Standard` (`5,181` metrics, `96` WAVs, `0` changes) and `High` (`5,217` metrics, `96` WAVs, `0` changes) — see [factory-regression.csv](regression/m4/factory-regression.csv).
- **Project & A/B state**: Existing version 1 XML state blobs and pre-versioned/partial states restore deterministically with missing parameters populated from declared defaults and invalid/NaN values sanitized. Global `bypass` and `quality` remain preserved across A/B switches and factory presets and stored at top level in session state.
- **Standalone / WASM / RP2350**: Core `Vibe` single-instance memory layout and DSP behavior remain intact for WebAssembly (`build/m4/wasm/vibe_wasm.{js,wasm}`) and RP2350 firmware (`build/m4/firmware/univibe_rp2350_dma.elf`), with zero `-Wdouble-promotion` warnings and `+0 B` static RAM increase.

---

## 14. Remaining Limitations

1. **ThreadSanitizer availability on Windows MinGW**: Local host builds (`x86_64-w64-windows-gnu`, g++ 14.2.0 / clang++ 19.1.1) lack `-fsanitize=thread` runtime support, and no WSL distro is installed locally. Multi-threaded correctness was stress-tested locally using `coherent_param_sync_test` (`100,000` concurrent producer batches, `314,567` consumer reads, `0` torn snapshots) and `state_restore_stress_test` (`471` audio blocks concurrently with `800` preset/A/B/quality/state-restore operations) without relying on stress tests alone as proof of race freedom; a dedicated Linux GCC `-fsanitize=thread` job step was added to [`.github/workflows/main.yml`](../.github/workflows/main.yml) to execute TSan in CI.
2. **Host tempo ramps**: Under extreme tempo automation ramps (`90 BPM/s`), the host updates transport BPM discretely at callback boundaries, producing `-60.2665 dB` relative RMS difference between `64` and `2048`-biased partitions (`64` vs `512` samples) rather than `-300 dB`, since exact sub-block tempo trajectory inside future blocks is unknown to VST3 callbacks.
3. **RP2350 hardware runtime**: Firmware compilation, linking, zero `-Wdouble-promotion` warnings, and static ELF symbol/RAM footprint (`univibe` = `6156` B, `.bss` = `11428` B) were verified locally; on-device RP2350 cycle profiling was not measured on hardware during M4.
4. **Deferred M5–M7 work**: Optical recalibration, Reference/Studio switch, factory loudness normalization (`ratio = 1.61744` observed in smoke test), new nonlinear/oversampling models, new controls, and UI redesign remain out of scope for M4.

---

## 15. Exact Reproduction Commands

```powershell
# 1. Configure & build desktop tools and run all 15 tests (CTest + CSVs)
cmake -S desktop_tools -B build/m4/desktop_after -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/m4/desktop_after --parallel 4
ctest --test-dir build/m4/desktop_after --output-on-failure
build/m4/desktop_after/quality_silence_history_test.exe --csv docs/regression/m4/quality-silence-history.csv
build/m4/desktop_after/quality_transition_test.exe --csv docs/regression/m4/quality-transition.csv
build/m4/desktop_after/coherent_param_sync_test.exe

# 2. Build frozen M3.1 baseline (4b79c00893a43f90ecc76fc24e66a96324d70e8e), render Standard & High baselines, and compare bit-identical M4 renders
git worktree add build/m4/baseline_src 4b79c00893a43f90ecc76fc24e66a96324d70e8e
cmake -S build/m4/baseline_src/desktop_tools -B build/m4/desktop_before -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/m4/desktop_before --parallel 4
build/m4/desktop_before/dsp_validate.exe --out-dir build/m4/baseline/standard --quality standard --preset factory_0 --preset factory_1 --preset factory_2 --preset factory_3 --preset factory_4 --preset factory_5 --preset factory_6 --preset factory_7 --preset factory_8 --preset factory_9 --preset factory_10 --preset factory_11
build/m4/desktop_before/dsp_validate.exe --out-dir build/m4/baseline/high --quality high --preset factory_0 --preset factory_1 --preset factory_2 --preset factory_3 --preset factory_4 --preset factory_5 --preset factory_6 --preset factory_7 --preset factory_8 --preset factory_9 --preset factory_10 --preset factory_11
git worktree remove build/m4/baseline_src

build/m4/desktop_after/dsp_validate.exe --out-dir build/m4/after/standard --quality standard --preset factory_0 --preset factory_1 --preset factory_2 --preset factory_3 --preset factory_4 --preset factory_5 --preset factory_6 --preset factory_7 --preset factory_8 --preset factory_9 --preset factory_10 --preset factory_11
build/m4/desktop_after/dsp_validate.exe --out-dir build/m4/after/high --quality high --preset factory_0 --preset factory_1 --preset factory_2 --preset factory_3 --preset factory_4 --preset factory_5 --preset factory_6 --preset factory_7 --preset factory_8 --preset factory_9 --preset factory_10 --preset factory_11
python desktop_tools/scripts/compare_regression.py build/m4/baseline/standard build/m4/after/standard build/m4/compare_standard
python desktop_tools/scripts/compare_regression.py build/m4/baseline/high build/m4/after/high build/m4/compare_high

# 3. Configure, build & run JUCE VST3 + all 9 CTest runtime suites
cmake -S . -B build/m4/vst_before -G Ninja -DCMAKE_BUILD_TYPE=Release -DPICO2VIBE_BUILD_FIRMWARE=OFF -DPICO2VIBE_BUILD_JUCE_PLUGIN=ON -DBUILD_TESTING=ON -DPICO2VIBE_JUCE_DIR=C:/progs/vst/te2350/build/te2350-vst-ninja-net/_deps/juce-src
cmake --build build/m4/vst_before --parallel 4
ctest --test-dir build/m4/vst_before --output-on-failure

# 4. Run pluginval strictness level 8
build/m3-1/pluginval/pluginval.exe --validate-in-process --validate build/m4/vst_before/plugin/juce/Pico2VibePlugin_artefacts/Release/VST3/pico2vibe.vst3 --strictness-level 8 --timeout-ms 120000 --skip-gui-tests --random-seed 0x7f78bbf

# 5. Build WASM preview module and RP2350 firmware
C:/emsdk/upstream/emscripten/em++.bat web/wasm/vibe_wasm.cpp -Isrc -std=c++17 -O3 -s MODULARIZE=1 -s EXPORT_ES6=1 -s ENVIRONMENT=web -s ALLOW_MEMORY_GROWTH=1 -s 'EXPORTED_FUNCTIONS=["_malloc","_free","_vibe_create","_vibe_destroy","_vibe_get_sample_rate","_vibe_get_engine_sample_rate","_vibe_prepare","_vibe_get_block_size","_vibe_get_param_count","_vibe_get_param_name","_vibe_get_param_min","_vibe_get_param_max","_vibe_get_param_default","_vibe_get_param_label","_vibe_get_param_unit","_vibe_get_param_flags","_vibe_get_param","_vibe_get_param_normalized","_vibe_set_param","_vibe_set_param_normalized","_vibe_get_voicing_count","_vibe_get_voicing_name","_vibe_set_voicing","_vibe_get_quality_mode_count","_vibe_get_quality_mode_name","_vibe_set_quality_mode","_vibe_set_output_conditioning","_vibe_reset","_vibe_process_stereo"]' -s 'EXPORTED_RUNTIME_METHODS=["ccall","cwrap","UTF8ToString","HEAPF32"]' -o build/m4/wasm/vibe_wasm.js
cmake -S . -B build/m4/firmware -G Ninja -DPICO_BOARD=pico2 -DPICO_PLATFORM=rp2350 -DPICO_SDK_PATH=C:/progs/pico/pico2vibe/build/m2/pico-sdk "-DPICO_TOOLCHAIN_PATH=C:/Program Files (x86)/GNU Arm Embedded Toolchain/10 2021.10"
cmake --build build/m4/firmware --parallel 4
```
