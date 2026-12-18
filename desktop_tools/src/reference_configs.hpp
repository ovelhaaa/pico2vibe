#pragma once

#include "processor.hpp"

// Internal scientific Reference test configurations (separate from the 12 Studio
// factory presets in src/dsp/factory_presets.hpp).
namespace pico2vibe_ref {

struct ReferenceTestConfig {
    const char* id;
    const char* description;
    UnivibeParams params;
};

inline UnivibeParams make_reference_base(bool chorus, float rate_hz, float depth,
                                         float sweep_min = 0.0f, float sweep_max = 1.0f,
                                         float lamp_lag = 1.0f, bool nominal = true) {
    UnivibeParams p;
    p.reference_variant = true;
    p.nominal_components = nominal;
    p.single_lamp_reference = true;
    p.legacy_optical = false;
    p.preset = UnivibeParams::Preset::classic_chorus;
    p.quality_mode = UnivibeParams::QualityMode::high;
    p.mode_chorus = chorus;
    p.rate_hz = rate_hz;
    p.depth = depth;
    p.feedback = 0.0f;
    p.mix = chorus ? 0.50f : 1.00f;
    p.input_drive = 1.0f;
    p.output_gain = 1.0f;
    p.stereo_width = 0.0f;
    p.override_stereo_width = true;
    p.override_sweep = true;
    p.sweep_min = sweep_min;
    p.sweep_max = sweep_max;
    p.lamp_lag = lamp_lag;
    p.pre_hpf_hz = 22.0f;
    p.tone_tilt = 0.0f;
    p.sat_asymmetry = 0.0f;
    p.sat_out_trim = 1.0f;
    p.output_conditioning = false;
    p.seed = 1u;
    return p;
}

inline std::vector<ReferenceTestConfig> standard_reference_configs() {
    return {
        {"ref_chorus_nominal_1hz", "Reference Chorus nominal components, 1 Hz, depth 0.85, full optical span",
         make_reference_base(true, 1.0f, 0.85f, 0.0f, 1.0f, 1.0f, true)},
        {"ref_chorus_nominal_slow", "Reference Chorus nominal components, 0.25 Hz, depth 0.90, full optical span",
         make_reference_base(true, 0.25f, 0.90f, 0.0f, 1.0f, 1.0f, true)},
        {"ref_vibrato_nominal_2hz", "Reference Vibrato nominal components, 2.0 Hz, depth 0.80, full optical span",
         make_reference_base(false, 2.0f, 0.80f, 0.0f, 1.0f, 1.0f, true)},
        {"ref_chorus_studio_window", "Reference Chorus with Studio sweep window (0.58..0.98) to isolate mix/tone differences",
         make_reference_base(true, 0.85f, 0.78f, 0.58f, 0.98f, 1.0f, true)},
        {"ref_chorus_varied_components", "Reference Chorus with deterministic component tolerances enabled",
         make_reference_base(true, 1.0f, 0.85f, 0.0f, 1.0f, 1.0f, false)},
    };
}

}  // namespace pico2vibe_ref
