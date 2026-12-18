# M5.6 — Controlled A/B Audio Comparison & Listening Protocol

> [!NOTE]
> **M5.1 Update**: Sample-rate propagation (`8..384 kHz`), bounded zero-padded FFT handling, single-manifest Candidate B defaults, true frozen-modulation impulse responses, sideband-separated distortion metrics, ITU-R BS.1770-4 loudness + RMS-fallback matching, `desktop_tools/user_audio/` support, and the offline Web Audio A/B UI (`desktop_tools/listening/index.html`) are documented in [m5-1-listening-guide.md](m5-1-listening-guide.md) and [m5-1-validation-hardening.md](m5-1-validation-hardening.md).

> [!NOTE]
> Automated objective rendering and listening-pack generation were completed and verified, **but no human listening audition was performed in this session**. No perceptual superiority claim is made.

## 1. Test Material & Asset Hygiene

The offline harness ([m5_audio_compare.cpp](../desktop_tools/src/m5_audio_compare.cpp)) renders 12 deterministic, clearly labeled **synthetic** probes at `44.1 kHz` (`seed = 1`):

- `synthetic_sine_440hz` (440 Hz pure tone, `-6 dBFS`, 2 s — harmonic distortion probe)
- `synthetic_multitone` (110 + 330 + 1320 + 4180 Hz, 2 s — broadband spectral tilt/centroid probe)
- `synthetic_imd_twotone` (600 + 700 Hz equal tone pair, 2 s — intermodulation probe)
- `synthetic_log_sweep` (20 Hz..12 kHz log chirp, 4 s — time-varying sweep profile)
- `synthetic_frozen_impulse` (1 s impulse under initial modulation)
- `synthetic_white_noise` (2 s uniform LCG)
- `synthetic_pink_noise` (2 s 3-pole Kellet pinking filter)
- `synthetic_guitar` (110 Hz harmonic pluck envelope with mild vibrato, 3 s)
- `synthetic_chord` (6-string strummed E-major chord envelope, 3 s)
- `synthetic_bass` (55/110/165 Hz sustained bass pluck, 3 s)
- `synthetic_rhodes` (220 Hz triads with fast 7x tine harmonic transient, 3 s)
- `synthetic_pad` (A-major detuned pad sustain, 4 s)

### Asset Validation

Inspection of `desktop_tools/test_audio/chords.wav` confirmed the file is **2 bytes** (`0x0D 0x0A`) and lacks a valid RIFF/WAVE header. `m5_audio_compare` validates file sizes (`> 44 bytes`) and RIFF/WAVE headers explicitly, logs invalid files (`Skipped invalid audio fixture ...`), and excludes them from processing. Optional user-supplied dry DI WAV recordings can be placed in ignored `/local_di_audio/` and passed via `--user-di-dir local_di_audio`.

## 2. Compared Conditions (A–E)

| Condition | Path | Calibration | Purpose |
| --- | --- | --- | --- |
| **A_dry** | Bypass / unchanged input | — | Clean baseline reference |
| **B_studio_m41** | `ProcessingVariant::Studio` (`factory_0`, High, conditioned) | M4.1 Studio default | Production sound baseline |
| **C_ref_m41** | `ProcessingVariant::Reference` (nominal, `mix=0.50`, unconditioned raw) | Cand A (M4.1) | Physical Reference with frozen calibration |
| **D_ref_cand_b** | `ProcessingVariant::Reference` (nominal, `mix=0.50`, unconditioned raw) | Cand B (`bias=0.4237, intBias=0.0537, drive=0.9725, regionPow=2.628`) | Physical Reference with Table 1 operating-region fit |
| **E_studio_cand_b** | `ProcessingVariant::Studio` (`factory_0`, High, conditioned, analysis-only) | Cand B | Isolates optical operating-region effect inside Studio |

Both **raw** levels and **offline RMS-matched** levels (matched linearly to `A_dry` RMS using scalar gain `clamp(dry_rms/out_rms, 0.25..4.0)`) are exported separately. No production preset gains were modified.

## 3. Summary of Objective Measurements

Full per-signal metrics are preserved in [audio-comparison.csv](regression/m5/audio-comparison.csv). Key patterns on `synthetic_guitar`:

- **Mono fold & stereo correlation**: `C_ref_m41` and `D_ref_cand_b` achieve exact `1.0000` correlation and `0.000 dB` mono fold-down loss (single virtual lamp, nominal channels), while `B_studio_m41` has `0.967` correlation and `-0.077 dB` fold loss due to `StudioStereo` optical phase dispersion.
- **Harmonic / IMD behavior**: On `synthetic_sine_440hz`, `B_studio_m41` exhibits `-23.46 dBc` THD and `-22.27 dBc` two-tone IMD (intentional BJT curves + global feedback). Linear `C_ref_m41` / `D_ref_cand_b` exhibit `-65.86` / `-67.62 dBc` THD and `-50.59` / `-49.93 dBc` IMD (arising solely from time-varying grey-box coefficient modulation).
- **Difference energy caution**: Phase rotation in an all-pass / phase-splitter network decorrelates dry and wet signals; `diff_rms_matched_db` near `0 dB` reflects phase shift, **not** distortion or poor audio quality.

## 4. Generating an Offline Blind Listening Pack

```powershell
python desktop_tools/scripts/generate_listening_pack.py `
  --exe build/m5/desktop_after/m5_audio_compare.exe `
  --out-dir build/m5/listening_pack `
  --blind --seed 42 `
  --cand-bias-region "0.4237 0.0537 0.9725 2.6280"
```

This creates:
- `raw/<signal>/{A_dry,B_studio_m41,C_ref_m41,D_ref_cand_b,E_studio_cand_b}.wav`
- `loudness_matched/<signal>/*.wav`
- `blind_ab/<signal>/{00_dry_reference,candidate_1..4}.wav` + `blind_key.json`
- `listening_evaluation_sheet.md` (11 criteria: Low-frequency pulse, Perceived swirl, Throb, Clarity, Motion smoothness, Treble harshness, Bass preservation, Attack preservation, Vintage character, Stereo depth, Musical preference rank).

To evaluate real guitar/chord DI stems locally, copy WAVs into `local_di_audio/` and append `--user-di-dir local_di_audio`.
