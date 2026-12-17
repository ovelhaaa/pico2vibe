# M4 Runtime Architecture Before Modification

Baseline reference commit: `4b79c00893a43f90ecc76fc24e66a96324d70e8e` (`main` / `origin/main`).
All file references, symbol names, and baseline reproduction figures below were directly observed on the unmodified `4b79c00893a43f90ecc76fc24e66a96324d70e8e` codebase prior to M4 changes.

## 1. Current DSP State Ownership

In `plugin/juce/PluginProcessor.h` and `plugin/juce/PluginProcessor.cpp`, mutable DSP state resides inside `Pico2VibeAudioProcessor::dsp` (`std::unique_ptr<DspState>`) plus non-atomic processor member fields:

- `dsp->vibe`: holds `VibeParams` (`user`, `tuning`, `musical`, `profile`, `lfo_shape`, `feedback_profile`, `legacy_saturation`, `voicing`), `quality`, `EffectLFO`, `OpticalModel` (`reference_lamp`, `studio_lamp`), `PhaseStage[8]`, `GreyBoxStage[8]`, feedback (`fbl`, `fbr`, `fb_mid_l/r`, `fb_env_l/r`), input/wet/tone/noise states, six `VibeOversampleState` midpoint histories, and 11 `ParamRamp` smoothers.
- `dsp->outputConditioner`: `VibeOutputConditioner` (DC blocker `dc_l`/`dc_r`, adaptive headroom `env`/`trim`, cubic rational soft limiter).
- `dsp->inL`, `dsp->inR`, `dsp->outL`, `dsp->outR`: `PERIOD` (`32`) sample scratch arrays.
- Non-atomic scalar state directly on `Pico2VibeAudioProcessor`:
  - `int currentVoicing = -1;`
  - `int currentQuality = -1;`
  - `float bypassEffectLevel = 1.0f;`
  - `float bypassSmoothCoeff = 1.0f;`

Because `syncParametersToDsp()` directly reads and mutates `currentVoicing`, `currentQuality`, and `dsp->vibe`, **the audio thread is not the exclusive owner of active DSP state while processing is running**.

## 2. Parameter Update Paths

- **Audio callback (`processBlock()`)**:
  - Calls `syncParametersToDsp(transport.bpm)` on every callback (line 212 of `PluginProcessor.cpp`).
  - Inside `syncParametersToDsp()` and `processBlock()` / `syncLfoPhaseToHost()`, `getFloatParam()`, `getBoolParam()`, and `getChoiceParam()` perform ~26 string-keyed lookups into `parameters.getRawParameterValue(const char* id)` per block rather than reading cached `std::atomic<float>*` pointers.
  - Iterates `vibe_param_count()` (20 parameters), fetching `vibe_param_metadata(id).stable_name` and calling `dsp->vibe.set_param(id, ...)`.
- **Sequential `SweepMin` / `SweepMax` clamping defect (`src/dsp/vibe_core.hpp`)**:
  - `sanitize_user_params()` (lines 570–571) enforces `params->sweep_max = clampf(params->sweep_max, params->sweep_min, 1.0f)`.
  - If a host or automation lane updates `SweepMax` downward before lowering `SweepMin` (for example, starting from `(0.80, 0.90)` and setting `SweepMax = 0.50` then `SweepMin = 0.20`), the first `set_param(SweepMax, 0.50f)` immediately clamps `sweep_max` to `0.80f`. The subsequent `set_param(SweepMin, 0.20f)` leaves `params.user` at `(0.20, 0.80)` instead of `(0.20, 0.50)`. Baseline probe verified: `expected=(0.20, 0.50) actual=(0.2, 0.8)`.
- **Program tracking listener**:
  - `parameterChanged()` runs on whichever thread mutates a tracked APVTS parameter and flips `currentProgram` to `customProgramIndex()` unless `suppressProgramTracking` (`std::atomic<bool>`) is `true`.

## 3. Preset Recall Paths

- Entry points: `setCurrentProgram(int index)` (called by the host) and `selectProgramFromEditor(int index)` (called from the GUI message thread via `presetBox.onChange`). Both invoke `applyFactoryPreset(int index)`.
- `applyFactoryPreset()`:
  1. Sets `suppressProgramTracking.store(true, std::memory_order_release)`.
  2. Performs **39 sequential host-notifying parameter writes** (`setParamValue` -> `beginChangeGesture` / `setValueNotifyingHost` / `endChangeGesture`):
     - Writes `voicing` and `phase_lock`.
     - Loops over all 20 `VibeParamId` parameters writing `pluginDefaultFor(id)` (lines 574–577).
     - Overwrites 17 preset values (`depth`, `feedback`, `mix`, `lfo_rate_hz`, `input_drive`, `stereo_width`, `tone_tilt`, `noise_amount`, `output_gain`, `sweep_min`, `sweep_max`, `drift_amount`, `drift_rate_hz`, `pre_hpf_hz`, `sat_asymmetry`, `sat_out_trim`, `lamp_lag`).
  3. Updates `currentProgram` and clears `suppressProgramTracking`.
  4. **Directly calls `syncParametersToDsp()`** on the caller thread (line 597).
- **Intermediate exposure & discontinuity**:
  - An audio callback arriving during step 2 reads a torn hybrid of the new voicing, default parameter values, and partial preset parameters.
  - Because `syncParametersToDsp()` calls `dsp->vibe.set_voicing()` directly on voicing changes, `Vibe::set_voicing()` overwrites `smoothed_user`, recomputes `update_time_constants()`, re-initializes `init_vibes()`, and executes `reset_audio_state(false)`, zeroing all phase filters and feedback states abruptly.
  - Baseline sustained-sine discontinuity measurements (`48 kHz`, `128`-sample blocks, High quality):
    - `Classic Uni-Vibe -> Voodoo Wide`: pre-switch max delta `0.007863`, switch max delta `0.019256`.
    - `Hendrix Deep -> Modern Hi-Fi`: pre-switch max delta `0.011585`, switch max delta `0.219839` (~19x step jump).
    - `Psychedelic Slow -> Rotary Fast`: pre-switch max delta `0.004153`, switch max delta `0.093299` (~22x step jump).

## 4. A/B Recall Paths

- Triggered from GUI buttons (`comparisonAButton` / `comparisonBButton` on the message thread) via `selectComparisonSlot(int slot)`:
  1. Calls `serializeSoundState()` (allocates/clones APVTS `ValueTree`, removes A/B properties and global `bypass`/`quality`, serializes XML to `MemoryBlock`).
  2. Acquires `comparisonStateLock` to save `comparisonStates[previousSlot]` and read `comparisonStates[selectedSlot]`.
  3. Parses XML into a `ValueTree` and calls `restoreSoundState(..., true)` (lines 473–475).
  4. Calls `updateHostDisplay(...)`.
- `restoreSoundState()` calls `parameters.replaceState()`, `forceParameterValuesFromState()`, resets `currentVoicing = -1; currentQuality = -1;`, and **calls `syncParametersToDsp()` directly** on the message thread, forcing an immediate `set_voicing()` + `reset_audio_state(false)` concurrently with `processBlock()`.

## 5. DAW Project Restoration Paths

- `getStateInformation()` reads `createSoundState()` (`parameters.copyState()`), acquires `comparisonStateLock`, updates the active comparison slot, attaches `comparison_slot` / `comparison_state_a` / `comparison_state_b`, and serializes XML to binary.
- `setStateInformation()` parses XML into `ValueTree`, decodes and validates A/B slot blobs (`decodeComparisonState`), strips slot properties, and calls `restoreSoundState(restoredState, false)` on the host caller thread:
  1. Migrates missing parameters from defaults and sanitizes non-finite/out-of-range values via `addMissingParameterDefaults()`.
  2. Replaces APVTS state (`parameters.replaceState(restoredState)`) and pushes values (`forceParameterValuesFromState()`).
  3. Sets `currentVoicing = -1; currentQuality = -1;` and **calls `syncParametersToDsp()` directly** without synchronizing against `processBlock()`.
  4. Updates `comparisonStates` under `comparisonStateLock`.

## 6. Quality-Mode State Behavior

- `Vibe::set_quality_mode(VibeQualityMode mode)` (`src/dsp/vibe_core.hpp` lines 1746–1757) updates `quality` and returns without clearing the six midpoint antialiasing history buffers (`input_sat_os_l`, `input_sat_os_r`, `output_sat_os_l`, `output_sat_os_r`, `feedback_sat_os_l`, `feedback_sat_os_r`).
- In `Vibe::bjt_shape_midpoint()` and `Vibe::soft_clip_cubic_midpoint()`, midpoint filtering runs only when `quality == VibeQualityMode::High` (outside analysis overrides).
- Switching `High -> Standard` or `High -> Eco` bypasses midpoint processing and freezes `x1`, `y1`, `lp`, and `primed = true` at the last processed sample values. Returning to `High` even after prolonged digital silence immediately computes `0.25 * state.y1 + 0.5 * y_mid + 0.25 * y_cur` and `state.lp` using those stale histories.
- **Confirmed M4.2 baseline reproduction** (`48 kHz`, `220 Hz` cosine amp `0.25`, Classic Chorus, feedback `0`, noise `0`, seed `1`, output conditioner enabled, `32`-sample blocks):
  - Prior High run (`1s High -> Standard + 3s silence -> High + 500ms silence`): pre-switch silence peak `6.68419e-43` (`-240 dBFS`); first block returning to High reached **`0.0317882001` (`-29.95 dBFS`)**.
  - Control run without prior High: remained at `6.68419e-43` (`-240 dBFS`).

## 7. Host Transport Synchronization

- In `processBlock()`, `queryHostTransport()` reads `getPlayHead()->getPosition()` (`bpm`, `ppq`, `isPlaying`).
- `syncParametersToDsp(transport.bpm)` passes host BPM into `VibeParamId::TempoBpm` when `tempo_sync` is enabled and `transport.bpm > 0`.
- `tempo_synced_lfo_rate_hz()` (`src/dsp/vibe_core.hpp` lines 115–122) clamps the resulting frequency to `[kLfoRateMinHz, kLfoRateMaxHz]` (`[0.02, 12.0] Hz`), even though `300 BPM` at `0.25 beats/cycle` requests `300 / (60 * 0.25) = 20.0 Hz`.
- `syncLfoPhaseToHost()` (`PluginProcessor.cpp` lines 534–547) overwrites `dsp->vibe.set_lfo_phase(normalizedPhase)` at the start of every audio callback when `tempo_sync && phase_lock && transport.bpm > 0 && transport.hasPpq && transport.isPlaying`:
  - At callback boundaries, the accumulated effect of `Drift` on oscillator phase is snapped back to raw `ppq / division`, making Drift modulation depend on host buffer size.
  - Above 12 Hz (e.g., `240 BPM / 0.25 beats = 16 Hz`), the internal LFO advances at 12 Hz during each callback while `syncLfoPhaseToHost()` snaps phase to a 16 Hz trajectory at each callback boundary, creating severe buffer-size-dependent sawtooth phase jumps.
  - In `EffectLFO::setPhase(float)`, `phase` very close to `1.0f` multiplied by `4294967296.0f` can cast `4294967296.0f` to `uint32_t` (undefined behavior in C++).
- **Confirmed M4.3 baseline reproduction** (`48 kHz`, `220 Hz` sine amp `0.1`, `4s` ignoring first `1s`, Phase Lock ON, Tempo Sync ON, Division `0.25`, buffer `64` vs `2048`):
  - A (`120 BPM, Drift=0`): `-121.012 dB` relative RMS difference.
  - B (`120 BPM, Drift=0.014`): `-53.891 dB` relative RMS difference.
  - C (`240 BPM, Drift=0`): `-16.286 dB` relative RMS difference.
  - D (`240 BPM, Drift=0.014`): `-16.397 dB` relative RMS difference.

## 8. Known Thread-Safety Risks

1. **Data race on `dsp->vibe` and `currentVoicing`/`currentQuality`**: `syncParametersToDsp()` mutates `dsp->vibe`, `currentVoicing`, and `currentQuality` simultaneously from `processBlock()` (audio thread) and `applyFactoryPreset()`, `setStateInformation()`, `selectComparisonSlot()` (message/host threads) with zero synchronization.
2. **Concurrent `init_vibes()` / `reset_audio_state()` during `out()`**: A voicing change from GUI (`setCurrentProgram`, `selectComparisonSlot`, or `restoreSoundState` setting `currentVoicing = -1`) reinitializes `stage[8]`, `greybox_stage[8]`, `optical_frames`, and `smoothed_user` mid-execution of `Vibe::out()`.
3. **Torn multi-parameter preset updates**: `applyFactoryPreset()` executes 39 non-atomic APVTS writes (first setting defaults, then preset overrides) without an atomic snapshot boundary.
4. **Non-counter `suppressProgramTracking`**: A single `bool` is vulnerable if overlapping callers restore state and select presets or trigger host callbacks.
5. **Non-atomic `bypassEffectLevel` / `bypassSmoothCoeff`**: Shared between `prepareToPlay()` and `processBlock()` without encapsulation inside audio-owned `DspState`.

## 9. Existing Real-Time, Mono, Bypass, and Tail Assumptions

- **Audio callback allocations / lookups**: `Vibe::out()` and `VibeOutputConditioner::process_frame()` use fixed preallocated storage (`sizeof(Vibe) = 6168`, `sizeof(OpticalModel) = 1816`, `sizeof(VibeOutputConditioner) = 36`, `sizeof(Pico2VibeAudioProcessor) = 704`). However, `processBlock()` performs ~26 APVTS `getRawParameterValue(const char*)` lookups per callback and lacks an automated zero-allocation test around `processBlock()`.
- **Mono layout**: `processBlock()` duplicates mono input into `dsp->inL` and `dsp->inR` (`srcR = srcL`), runs both stereo DSP lanes, writes only `mixedL` to `dstL`, and still stores `blockPeakR` into `outputMeterRight`. Baseline check on preset 6 (`Hendrix Deep`, mono layout) measured `meterL = 0.212047` vs `meterR = 0.089680`.
- **Bypass**: `bypassEffectLevel` uses an asymptotic exponential smoother (`1 - exp(-1/(0.020 * sr))`) that never reaches exact `0.0f`/`1.0f` in finite callbacks, and `dsp->vibe.out()` continues processing live input into `dsp->vibe` and `outputConditioner` while bypassed. Baseline check (1 kHz audio during bypass, then un-bypass on silence) leaked peak **`0.139545`**.
- **Tail length**: `getTailLengthSeconds()` returns a fixed `0.05` (`50 ms`). Measured baseline tail decay (noise disabled) exceeds `50 ms` on every factory preset (`48 kHz` t80 / t96: `Classic Uni-Vibe` `0.1220s` / `0.1583s`, `Psychedelic Slow` `0.2290s` / `0.3000s`, worst-case `feedback=0.65, pre_hpf=8 Hz` `1.6578s` / `1.7111s`, and `2.8210s` / `2.8579s` at `192 kHz`).
