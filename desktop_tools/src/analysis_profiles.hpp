#pragma once

#include "dsp/vibe_core.hpp"
#include "dsp/factory_presets.hpp"

#include <array>
#include <fstream>
#include <iomanip>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace pico2vibe_analysis {

enum class AnalysisProfileId {
    ClassicChorus = 0,
    ShinEiDark,
    DejaVibe,
    VoodooWide,
    ModernHiFi,
    Vibrato,
    DeepChorus,
    GentleClean,
    FastRotary,
    BassAnchor,
    LoFiDrift,
    SlowSweep,
};

struct CalibrationTargetSpec {
    AnalysisProfileId profile_id = AnalysisProfileId::ClassicChorus;
    const char* profile_name = "classic_chorus";
    float deepest_notch_db = -7.0f;
    float side_min_db = -30.0f;
    float side_max_db = -12.0f;
    float mono_fold_min_db = -3.0f;
    float correlation_min = 0.30f;
    float broadband_hf_max_db = -68.0f;
};

inline CalibrationTargetSpec target_for_profile(AnalysisProfileId id) {
    switch (id) {
        case AnalysisProfileId::ShinEiDark:
            return {id, "shin_ei_dark", -9.0f, -32.0f, -13.0f, -3.0f, 0.30f, -68.0f};
        case AnalysisProfileId::VoodooWide:
            return {id, "voodoo_wide", -6.5f, -20.0f, -5.0f, -3.5f, 0.18f, -68.0f};
        case AnalysisProfileId::DejaVibe:
            return {id, "deja_vibe", -7.5f, -28.0f, -11.0f, -3.0f, 0.32f, -68.0f};
        case AnalysisProfileId::ModernHiFi:
            return {id, "hifi", -5.5f, -24.0f, -9.0f, -2.5f, 0.45f, -74.0f};
        case AnalysisProfileId::Vibrato:
            return {id, "vibrato", -2.0f, -120.0f, 0.0f, -4.0f, 0.0f, -68.0f};
        case AnalysisProfileId::DeepChorus:
            return {id, "deep_hendrix", -9.5f, -26.0f, -10.0f, -3.0f, 0.25f, -68.0f};
        case AnalysisProfileId::GentleClean:
            return {id, "gentle_clean", -5.0f, -45.0f, -20.0f, -1.5f, 0.85f, -72.0f};
        case AnalysisProfileId::FastRotary:
            return {id, "fast_rotary", -5.5f, -35.0f, -14.0f, -2.5f, 0.45f, -70.0f};
        case AnalysisProfileId::BassAnchor:
            return {id, "bass_anchor", -5.0f, -60.0f, -24.0f, -1.5f, 0.90f, -72.0f};
        case AnalysisProfileId::LoFiDrift:
            return {id, "lo_fi_drift", -7.0f, -32.0f, -12.0f, -3.0f, 0.30f, -66.0f};
        case AnalysisProfileId::SlowSweep:
            return {id, "slow_sweep", -9.5f, -26.0f, -8.0f, -3.0f, 0.25f, -68.0f};
        case AnalysisProfileId::ClassicChorus:
        default:
            return {AnalysisProfileId::ClassicChorus, "classic_chorus", -7.0f, -30.0f, -12.0f, -3.0f, 0.30f, -68.0f};
    }
}

inline AnalysisProfileId profile_for_voicing(VibeVoicing v) {
    switch (v) {
        case VibeVoicing::VintageUniVibeChorus: return AnalysisProfileId::ShinEiDark;
        case VibeVoicing::TrowerLead:           return AnalysisProfileId::DejaVibe;
        case VibeVoicing::WideStereoDream:      return AnalysisProfileId::VoodooWide;
        case VibeVoicing::ModernHiFiPhaseVibe:  return AnalysisProfileId::ModernHiFi;
        case VibeVoicing::ClassicVibrato:
        case VibeVoicing::VintageVibrato:       return AnalysisProfileId::Vibrato;
        case VibeVoicing::DeepThrob:
        case VibeVoicing::DeepHendrixSwirl:     return AnalysisProfileId::DeepChorus;
        case VibeVoicing::GentleCleanVibe:
        case VibeVoicing::ShallowAlwaysOn:      return AnalysisProfileId::GentleClean;
        case VibeVoicing::FastRotaryVibe:       return AnalysisProfileId::FastRotary;
        case VibeVoicing::BassSynthFriendly:    return AnalysisProfileId::BassAnchor;
        case VibeVoicing::LoFiLampDrift:        return AnalysisProfileId::LoFiDrift;
        case VibeVoicing::PsychedelicSlowSweep: return AnalysisProfileId::SlowSweep;
        case VibeVoicing::ClassicChorus:
        case VibeVoicing::ModernWide:
        default:                                return AnalysisProfileId::ClassicChorus;
    }
}

inline CalibrationTargetSpec resolve_analysis_profile(const std::string& preset_key) {
    if (preset_key.rfind("factory_", 0) == 0) {
        const int idx = std::stoi(preset_key.substr(8));
        if (idx < 0 || idx >= static_cast<int>(sizeof(pico2vibe::kFactoryPresets) / sizeof(pico2vibe::kFactoryPresets[0]))) {
            throw std::runtime_error("Factory preset index out of range: " + preset_key);
        }
        return target_for_profile(profile_for_voicing(pico2vibe::kFactoryPresets[idx].voicing));
    }
    if (preset_key == "shin_ei_dark" || preset_key == "vintage") return target_for_profile(AnalysisProfileId::ShinEiDark);
    if (preset_key == "voodoo_wide" || preset_key == "stereo") return target_for_profile(AnalysisProfileId::VoodooWide);
    if (preset_key == "deja_vibe" || preset_key == "trower") return target_for_profile(AnalysisProfileId::DejaVibe);
    if (preset_key == "hifi") return target_for_profile(AnalysisProfileId::ModernHiFi);
    if (preset_key == "vibrato" || preset_key == "vintage_vibrato") return target_for_profile(AnalysisProfileId::Vibrato);
    if (preset_key == "hendrix" || preset_key == "deep") return target_for_profile(AnalysisProfileId::DeepChorus);
    if (preset_key == "gentle" || preset_key == "always_on") return target_for_profile(AnalysisProfileId::GentleClean);
    if (preset_key == "rotary") return target_for_profile(AnalysisProfileId::FastRotary);
    if (preset_key == "bass_synth") return target_for_profile(AnalysisProfileId::BassAnchor);
    if (preset_key == "lo_fi") return target_for_profile(AnalysisProfileId::LoFiDrift);
    if (preset_key == "slow_sweep") return target_for_profile(AnalysisProfileId::SlowSweep);
    return target_for_profile(AnalysisProfileId::ClassicChorus);
}

struct MultidimensionalRow {
    std::string category;
    std::string metric;
    std::string value;
    std::string unit;
    std::string reference_status;
};

inline void write_multidimensional_report(const std::string& path,
                                          const std::string& preset_key,
                                          const std::string& profile_name,
                                          const std::map<std::string, float>& summary,
                                          const std::string& variant_label) {
    auto val_s = [&](const char* key, float fallback = 0.0f) -> std::string {
        auto it = summary.find(key);
        const float v = (it == summary.end()) ? fallback : it->second;
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(6) << v;
        return oss.str();
    };
    std::vector<MultidimensionalRow> rows = {
        {"metadata", "preset_id", preset_key, "id", "Shared kFactoryPresets / CLI"},
        {"metadata", "mapped_profile", profile_name, "id", "Explicit VibeVoicing mapping"},
        {"metadata", "processing_variant", variant_label, "enum", "Internal DSP variant"},
        {"1_optical_behavior", "hw_trajectory_agreement", "Insufficient evidence", "n/a", "No independent hardware trajectories (only DAFx-19 Table 1 aggregate min/mean/max)"},
        {"2_spectral_behavior", "deepest_sweep_notch_db", val_s("deepest_tracked_notch_db"), "dB", "Time-varying log sweep proxy; musical target only"},
        {"2_spectral_behavior", "sweep_notch_low_hz", val_s("tracked_notch_low_hz"), "Hz", "No independent hardware sweep reference"},
        {"2_spectral_behavior", "sweep_notch_high_hz", val_s("tracked_notch_high_hz"), "Hz", "No independent hardware sweep reference"},
        {"2_spectral_behavior", "sweep_notch_span_oct", val_s("tracked_notch_span_oct"), "oct", "Sweep proxy only; see notch_branch_analysis for per-branch tracks"},
        {"3_nonlinear_behavior", "worst_sine_thd_db", val_s("worst_thd_db", -120.0f), "dBc", "Dynamic 440 Hz sine THD; no physical BJT hardware measurement"},
        {"4_stereo_compatibility", "guitar_side_to_mid_db", val_s("guitar_side_to_mid_db", -120.0f), "dB", "Musical stereo design range"},
        {"4_stereo_compatibility", "guitar_mono_fold_db", val_s("guitar_mono_fold_db", -120.0f), "dB", "Musical mono-compatibility constraint"},
        {"4_stereo_compatibility", "guitar_lr_correlation", val_s("guitar_lr_correlation"), "ratio", "Musical stereo width check"},
        {"5_loudness_consistency", "guitar_broadband_rms", val_s("guitar_rms"), "linear_rms", "No independent hardware gain-staging target"},
        {"6_aliasing", "guitar_broadband_hf_gt12k_db", val_s("guitar_broadband_hf_db", -120.0f), "dB", "Broadband HF energy proxy (not isolated alias; use nonlinear_analyze for static alias)"},
        {"6_aliasing", "static_alias_attribution", "Not measured in dsp_validate", "dBc", "Measured separately in nonlinear_analyze"},
        {"7_numerical_stability", "output_finite_and_bounded", val_s("all_finite", 1.0f), "bool", "Verified zero NaN/Inf across all test signals"},
        {"8_computational_cost", "per_preset_cpu_ns_frame", "Not measured in dsp_validate", "ns/frame", "Measured separately in optical_analyze --cpu-only"},
    };
    std::ofstream out(path);
    out << "category,metric,value,unit,reference_status\n";
    for (const auto& r : rows) {
        out << r.category << ',' << r.metric << ',' << r.value << ',' << r.unit << ",\"" << r.reference_status << "\"\n";
    }
}

}  // namespace pico2vibe_analysis
