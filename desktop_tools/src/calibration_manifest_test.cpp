#include "optical_calibrations.hpp"
#include "dsp/vibe_core.hpp"

#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <regex>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

double extract_json_number_after(const std::string& block, const std::string& key) {
    const std::string pat = "\"" + key + "\":\\s*([-+0-9.eE]+)";
    std::smatch m;
    const std::regex re(pat);
    if (!std::regex_search(block, m, re)) {
        throw std::runtime_error("Missing JSON numeric key: " + key);
    }
    return std::stod(m[1].str());
}

std::string extract_json_string_after(const std::string& block, const std::string& key) {
    const std::string pat = "\"" + key + "\":\\s*\"([^\"]+)\"";
    std::smatch m;
    const std::regex re(pat);
    if (!std::regex_search(block, m, re)) {
        throw std::runtime_error("Missing JSON string key: " + key);
    }
    return m[1].str();
}

}  // namespace

int main(int argc, char** argv) {
    fs::path manifest_path = "desktop_tools/calibrations/optical_calibrations.json";
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--manifest" && i + 1 < argc) {
            manifest_path = argv[++i];
        } else {
            std::cerr << "Unknown arg: " << argv[i] << '\n';
            return 2;
        }
    }

    if (!fs::exists(manifest_path)) {
        std::cerr << "[FAIL] Calibration manifest not found: " << manifest_path << '\n';
        return 1;
    }

    std::ifstream in(manifest_path);
    const std::string json_text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto& reg = pico2vibe_cal::calibration_registry();
    if (reg.size() != 6) {
        std::cerr << "[FAIL] Expected 6 calibration candidates in registry, got " << reg.size() << '\n';
        return 1;
    }

    // 1. Verify JSON manifest parity for all 6 candidates (including fingerprints & parameters)
    for (size_t i = 0; i < reg.size(); ++i) {
        const auto& rec = reg[i];
        std::string reason;
        if (!pico2vibe_cal::validate_optical_calibration(rec.cal, reason)) {
            std::cerr << "[FAIL] Candidate invalid: " << rec.candidate_id << ": " << reason << '\n';
            return 1;
        }
        const std::string marker = "\"candidate_id\": \"" + rec.candidate_id + "\"";
        const size_t pos = json_text.find(marker);
        if (pos == std::string::npos) {
            std::cerr << "[FAIL] Manifest JSON missing candidate_id: " << rec.candidate_id << '\n';
            return 1;
        }
        const size_t next_pos = (i + 1 < reg.size())
            ? json_text.find("\"candidate_id\": \"" + reg[i + 1].candidate_id + "\"")
            : json_text.size();
        const std::string block = json_text.substr(pos, next_pos - pos);

        const std::string fp_var = extract_json_string_after(block, "fingerprint_varied");
        const std::string fp_nom = extract_json_string_after(block, "fingerprint_nominal");
        if (fp_var != pico2vibe_cal::optical_calibration_fingerprint(rec.cal, rec.model_version) ||
            fp_nom != pico2vibe_cal::optical_calibration_fingerprint(OpticalModel::make_nominal(rec.cal), rec.model_version)) {
            std::cerr << "[FAIL] Fingerprint mismatch in JSON for " << rec.candidate_id << '\n';
            return 1;
        }
        auto near_f = [&](const char* k, float val) {
            const double d = extract_json_number_after(block, k);
            return std::abs(d - static_cast<double>(val)) <= 1e-6;
        };
        if (!near_f("lampAttack", rec.cal.lampAttack) ||
            !near_f("lampRelease", rec.cal.lampRelease) ||
            !near_f("lampGamma", rec.cal.lampGamma) ||
            !near_f("lampBias", rec.cal.lampBias) ||
            !near_f("intensityBias", rec.cal.intensityBias) ||
            !near_f("lampDrive", rec.cal.lampDrive) ||
            !near_f("ldrAttack", rec.cal.ldrAttack) ||
            !near_f("ldrRelease", rec.cal.ldrRelease) ||
            !near_f("ldrCurve", rec.cal.ldrCurve) ||
            !near_f("regionPower", rec.cal.regionPower)) {
            std::cerr << "[FAIL] Parameter mismatch in JSON for " << rec.candidate_id << '\n';
            return 1;
        }
    }

    // 2. Verify Candidate B default differs strictly from Candidate A
    const auto rec_a = pico2vibe_cal::get_calibration_record("cand_a_m41");
    const auto rec_b = pico2vibe_cal::get_calibration_record("cand_b_m5");
    if (pico2vibe_cal::optical_calibration_fingerprint(rec_a.cal) ==
        pico2vibe_cal::optical_calibration_fingerprint(rec_b.cal)) {
        std::cerr << "[FAIL] Candidate A and Candidate B have identical fingerprints\n";
        return 1;
    }

    // 3. Reject malformed/out-of-range overrides and preserve distinct override provenance/fingerprint
    for (const char* bad : {"0.42 0.05 0.97", "0.42 0.05 0.97 2.6 extra", "2.5 0.05 0.97 2.6", "nan 0.05 0.97 2.6"}) {
        bool threw = false;
        try {
            (void)pico2vibe_cal::parse_bias_region_override(bad);
        } catch (const std::exception&) {
            threw = true;
        }
        if (!threw) {
            std::cerr << "[FAIL] Malformed override accepted: " << bad << '\n';
            return 1;
        }
    }
    const auto custom = pico2vibe_cal::parse_bias_region_override("0.45 0.06 0.95 2.4");
    if (custom.candidate_id != "custom_override" ||
        pico2vibe_cal::optical_calibration_fingerprint(custom.cal) ==
            pico2vibe_cal::optical_calibration_fingerprint(rec_b.cal)) {
        std::cerr << "[FAIL] Override record ID/fingerprint collision\n";
        return 1;
    }

    // 4. Verify identical optical trajectories between OpticalModel and Vibe Reference path
    for (const char* cid : {"cand_b_m5", "cand_b_refit"}) {
        const auto nom = pico2vibe_cal::get_optical_calibration(cid, true);
        std::array<float, PERIOD> ol{}, orr{}, z{};
        Vibe v(ol.data(), orr.data());
        v.prepare(44100.0f);
        v.set_voicing(VibeVoicing::ClassicChorus);
        v.set_quality_mode(VibeQualityMode::High);
        v.set_nominal_components(true);
        v.set_processing_variant(ProcessingVariant::Reference);
        v.set_optical_calibration(nom);
        v.set_param(VibeParamId::LfoRateHz, 1.0f);
        v.set_param(VibeParamId::Depth, 0.85f);
        v.set_param(VibeParamId::SweepMin, 0.58f);
        v.set_param(VibeParamId::SweepMax, 0.98f);
        v.set_param(VibeParamId::Mix, 0.50f);
        v.set_param(VibeParamId::DriftAmount, 0.0f);
        v.set_param(VibeParamId::StereoWidth, 0.0f);
        v.reseed(1u);
        v.snap_smoothed_params();

        OpticalModel om;
        om.prepare(44100.0f);
        om.configure(nom, 1u);
        om.reset();
        EffectLFO lfo;
        lfo.reseed(1u);
        VibeUserParams up;
        up.depth = 0.85f;
        up.lfo_rate_hz = 1.0f;
        up.sweep_min = 0.58f;
        up.sweep_max = 0.98f;
        up.lamp_lag = 1.0f;
        up.stereo_width = 0.0f;
        up.drift_amount = 0.0f;
        const VibeTuningParams tp;
        double max_br_diff = 0.0;
        double max_r_diff = 0.0;
        for (int n = 0; n < 44100; ++n) {
            v.out(z.data(), z.data(), 1);
            float lfol = 0.0f, lfor = 0.0f;
            lfo.processSample(&lfol, &lfor, up, tp, LfoShape::Sine, VibeProfile::Classic, 0.0f, 1.0f, 1.0f / 44100.0f, true);
            const auto of = om.process_sample(lfo.phase_left(), lfol, 0.85f, 0.58f, 0.98f);
            const auto vf = v.optical_frame(0);
            max_br_diff = std::max(max_br_diff, static_cast<double>(std::abs(of.brightness - vf.brightness)));
            for (int c = 0; c < 4; ++c) {
                max_r_diff = std::max(max_r_diff, static_cast<double>(std::abs(of.resistance[c] - vf.resistance[c])));
            }
        }
        if (max_br_diff > 1e-5 || max_r_diff > 1e-2) {
            std::cerr << "[FAIL] OpticalModel vs Vibe parity failed for " << cid
                      << " br_diff=" << max_br_diff << " r_diff=" << max_r_diff << '\n';
            return 1;
        }
    }

    std::cout << "[PASS] calibration_manifest_test (6 candidates validated + OpticalModel/Vibe parity)\n";
    return 0;
}
