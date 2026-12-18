# Repository Engineering Guidelines — Beta 1 DSP Freeze Policy

## LumniVibe Beta 1 Frozen DSP Contract (`UI-1`, `UI-2`, `UI-3`)

As of milestone **M5.2** (`LUMNIVIBE_BETA1_BREFIT_V1`), the audio engine and optical voicing are formally **FROZEN** for Beta 1:

- **DSP Revision**: `M5.2`
- **Official Production Optical Calibration**: `B_REFIT` (`cand_b_refit`, varied fingerprint `a13b23431654e7ab`) defined in `src/dsp/production_optical_calibration.hpp`
- **Processing Variant**: `ProcessingVariant::Studio` (`StudioStereo`, `ReferenceOptical`)
- **Freeze Spec & Regression Artifacts**: `docs/m5-2-b-refit-production-freeze.md` and `docs/regression/m5-2/`

### Mandatory Rules for Upcoming UI Milestones (`UI-1`, `UI-2`, `UI-3`)

1. **Frozen DSP Core**: `src/dsp/` (`vibe_core.hpp`, `optical_model.hpp`, `production_optical_calibration.hpp`, and DSP conditioning/filter stages) is frozen. Visual, layout, and branding PRs must not alter audio processing, gain staging, modulation rates, optical coefficients, saturation, or smoothing behavior.
2. **Calibration Preserved**: `B_REFIT` (`cand_b_refit`) remains the sole production optical calibration. Do not introduce UI calibration selectors, hidden "Legacy" toggles, or `ProcessingVariant::Reference` switching in the plugin.
3. **Presets & APVTS Parameters Immutable**: Preserve all 20 DSP parameters (`VibeParamId`) and all 24 total APVTS parameters (including `voicing`, `quality`, `bypass`, and `phase_lock`)—their IDs, ordering, ranges, defaults, and normalizations—along with VST3 class IDs (`P2vb`, `P2vc`) and the 12 factory presets.
4. **Golden References Locked**: Files under `docs/regression/m5-2/` must **not** be updated in UI PRs. All existing desktop and JUCE/VST3 regression tests (`production_b_refit_equivalence_test`, `production_calibration_test`, `studio_compatibility_test`, etc.) must pass unchanged.
5. **Strictly Observational Telemetry**: Any future virtual-lamp or modulation telemetry exported for visual rendering (`VibeUi` / processor-to-editor snapshots) must be strictly read-only/observational.
6. **Editor Audio Independence**: Constructing, opening, closing, resizing, repainting, and editor interactions that do not alter a sound setting must have zero effect on rendered audio samples or DSP state. Deliberate preset, voicing, and parameter changes must continue to flow exclusively through the existing processor, parameter, and preset paths.
7. **No UI-Driven Optical Evolution**: The UI/message thread must never drive, reset, throttle, or modulate the temporal evolution of the virtual lamp, LDR state, or LFO phase.
8. **DSP Bug Fixes Require Separate Authorization**: Proven DSP bugs discovered during UI integration must be handled in independent, explicitly authorized tasks—never bundled silently into UI PRs.
