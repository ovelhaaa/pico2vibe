#pragma once

#include "dsp/optical_model.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace pico2vibe_cal {

inline constexpr const char* kOpticalModelVersion = "optical_model_v2_dafx19_lut65";

struct OpticalCalibrationRecord {
    std::string candidate_id;
    std::string description;
    std::string source_milestone;
    std::string model_version;
    OpticalCalibration cal{};
    uint32_t default_seed = 1u;
    std::string seed_policy;
    float fitting_sweep_min = 0.58f;
    float fitting_sweep_max = 0.98f;
    std::string fitting_grid;
    std::string fitting_weighting;
    uint32_t fitting_sample_rate_hz = 44100u;
    std::string provenance;
    std::string precision_note;
};

namespace detail {

inline uint64_t fnv1a_bytes(uint64_t h, const void* ptr, size_t len) {
    const auto* bytes = static_cast<const uint8_t*>(ptr);
    for (size_t i = 0; i < len; ++i) {
        h ^= static_cast<uint64_t>(bytes[i]);
        h *= 1099511628211ull;
    }
    return h;
}

inline uint64_t fnv1a_f32(uint64_t h, float v) {
    const float canonical = (v == 0.0f) ? 0.0f : v;
    uint32_t bits = 0u;
    static_assert(sizeof(bits) == sizeof(canonical), "float must be 32-bit IEEE");
    std::memcpy(&bits, &canonical, sizeof(bits));
    uint8_t le[4] = {
        static_cast<uint8_t>(bits & 0xFFu),
        static_cast<uint8_t>((bits >> 8) & 0xFFu),
        static_cast<uint8_t>((bits >> 16) & 0xFFu),
        static_cast<uint8_t>((bits >> 24) & 0xFFu),
    };
    return fnv1a_bytes(h, le, sizeof(le));
}

inline uint64_t fnv1a_str(uint64_t h, const std::string& s) {
    h = fnv1a_bytes(h, s.data(), s.size());
    const uint8_t sep = 0xFFu;
    return fnv1a_bytes(h, &sep, 1);
}

inline std::string json_escape(const std::string& s) {
    std::ostringstream oss;
    for (char ch : s) {
        if (ch == '\\') oss << "\\\\";
        else if (ch == '"') oss << "\\\"";
        else if (ch == '\n') oss << "\\n";
        else if (static_cast<unsigned char>(ch) < 32)
            oss << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << static_cast<unsigned>(ch);
        else oss << ch;
    }
    return oss.str();
}

inline std::string csv_escape(const std::string& s) {
    if (s.find_first_of(",\"\n\r") == std::string::npos) return s;
    std::string out = "\"";
    for (char ch : s) {
        if (ch == '"') out += "\"\"";
        else out += ch;
    }
    out += '"';
    return out;
}

inline void ensure_parent_dir(const std::filesystem::path& p) {
    if (!p.parent_path().empty()) {
        std::filesystem::create_directories(p.parent_path());
    }
}

}  // namespace detail

inline std::string optical_calibration_fingerprint(const OpticalCalibration& cal,
                                                 const std::string& model_version = kOpticalModelVersion) {
    uint64_t h = 14695981039346656037ull;
    h = detail::fnv1a_str(h, model_version);
    h = detail::fnv1a_f32(h, cal.lampAttack);
    h = detail::fnv1a_f32(h, cal.lampRelease);
    h = detail::fnv1a_f32(h, cal.lampGamma);
    h = detail::fnv1a_f32(h, cal.lampBias);
    h = detail::fnv1a_f32(h, cal.intensityBias);
    h = detail::fnv1a_f32(h, cal.lampDrive);
    h = detail::fnv1a_f32(h, cal.ldrAttack);
    h = detail::fnv1a_f32(h, cal.ldrRelease);
    h = detail::fnv1a_f32(h, cal.ldrCurve);
    for (int i = 0; i < 4; ++i) {
        h = detail::fnv1a_f32(h, cal.cells[i].measuredMeanResistance);
        h = detail::fnv1a_f32(h, cal.cells[i].measuredMinResistance);
        h = detail::fnv1a_f32(h, cal.cells[i].measuredMaxResistance);
        h = detail::fnv1a_f32(h, cal.cells[i].sensitivity);
        h = detail::fnv1a_f32(h, cal.cells[i].responseScale);
    }
    h = detail::fnv1a_f32(h, cal.regionPower);
    h = detail::fnv1a_f32(h, cal.tolerance);

    std::ostringstream oss;
    oss << std::hex << std::nouppercase << std::setfill('0') << std::setw(16) << h;
    return oss.str();
}

inline bool validate_optical_calibration(const OpticalCalibration& cal, std::string& reason) {
    auto check_finite = [&](float v, const char* name, float lo, float hi) -> bool {
        if (!std::isfinite(v) || v < lo || v > hi) {
            std::ostringstream oss;
            oss << name << "=" << v << " out of valid range [" << lo << ", " << hi << "]";
            reason = oss.str();
            return false;
        }
        return true;
    };

    if (!check_finite(cal.lampAttack, "lampAttack", 0.0005f, 1.0f)) return false;
    if (!check_finite(cal.lampRelease, "lampRelease", 0.0005f, 1.0f)) return false;
    if (!check_finite(cal.lampGamma, "lampGamma", 0.5f, 4.0f)) return false;
    if (!check_finite(cal.lampBias, "lampBias", 0.0f, 1.0f)) return false;
    if (!check_finite(cal.intensityBias, "intensityBias", -0.2f, 0.2f)) return false;
    if (!check_finite(cal.lampDrive, "lampDrive", 0.0f, 1.0f)) return false;
    if (!check_finite(cal.ldrAttack, "ldrAttack", 0.0005f, 1.0f)) return false;
    if (!check_finite(cal.ldrRelease, "ldrRelease", 0.0005f, 1.0f)) return false;
    if (!check_finite(cal.ldrCurve, "ldrCurve", 0.3f, 4.0f)) return false;
    if (!check_finite(cal.regionPower, "regionPower", 1.0f, 6.0f)) return false;
    if (!check_finite(cal.tolerance, "tolerance", 0.0f, 0.025f)) return false;

    for (int i = 0; i < 4; ++i) {
        const auto& cell = cal.cells[i];
        if (!check_finite(cell.measuredMinResistance, "cell.minR", 100.0f, 1.0e6f)) return false;
        if (!check_finite(cell.measuredMaxResistance, "cell.maxR", cell.measuredMinResistance * 1.05f, 5.0e6f)) return false;
        if (!check_finite(cell.measuredMeanResistance, "cell.meanR",
                          cell.measuredMinResistance * 1.01f, cell.measuredMaxResistance / 1.01f)) {
            return false;
        }
        if (!check_finite(cell.sensitivity, "cell.sensitivity", 0.1f, 4.0f)) return false;
        if (!check_finite(cell.responseScale, "cell.responseScale", 0.5f, 2.0f)) return false;
    }
    return true;
}

inline OpticalCalibration make_cand_a_m41_calibration() {
    OpticalCalibration c;
    c.lampAttack = 0.02880f;
    c.lampRelease = 0.08680f;
    c.lampGamma = 1.50000f;
    c.lampBias = 0.42000f;
    c.intensityBias = 0.04000f;
    c.lampDrive = 1.00000f;
    c.ldrAttack = 0.00300f;
    c.ldrRelease = 0.01200f;
    c.ldrCurve = 1.20000f;
    c.regionPower = 3.50000f;
    c.tolerance = 0.01200f;
    return c;
}

inline OpticalCalibration make_cand_b_m5_calibration() {
    OpticalCalibration c = make_cand_a_m41_calibration();
    c.lampAttack = 0.02400f;
    c.lampRelease = 0.07000f;
    c.lampBias = 0.42370f;
    c.intensityBias = 0.05370f;
    c.lampDrive = 0.97250f;
    c.regionPower = 2.62800f;
    return c;
}

inline OpticalCalibration make_cand_b_region_calibration() {
    OpticalCalibration c = make_cand_a_m41_calibration();
    c.lampBias = 0.42370f;
    c.intensityBias = 0.05370f;
    c.lampDrive = 0.97250f;
    c.regionPower = 2.62800f;
    return c;
}

inline OpticalCalibration make_cand_b_thermal_calibration() {
    OpticalCalibration c = make_cand_a_m41_calibration();
    c.lampAttack = 0.02400f;
    c.lampRelease = 0.07000f;
    return c;
}

inline OpticalCalibration make_cand_b_power_calibration() {
    OpticalCalibration c = make_cand_a_m41_calibration();
    c.regionPower = 2.62800f;
    return c;
}

inline OpticalCalibration make_cand_b_refit_calibration() {
    OpticalCalibration c = make_cand_a_m41_calibration();
    c.lampBias = 0.4214146236122678f;
    c.intensityBias = 0.053932325649448006f;
    c.lampDrive = 0.9713332182202683f;
    c.regionPower = 2.5428810396024337f;
    return c;
}

inline const std::vector<OpticalCalibrationRecord>& calibration_registry() {
    static const std::vector<OpticalCalibrationRecord> kRegistry = {
        {
            "cand_a_m41",
            "Original A (M4.1 Studio ClassicChorus effective optical calibration)",
            "M4.1",
            kOpticalModelVersion,
            make_cand_a_m41_calibration(),
            1u,
            "deterministic_seed_1_or_nominal_zero_tolerance",
            0.58f,
            0.98f,
            "M2.1_6x5_and_M4_1_studio",
            "none_frozen_production",
            44100u,
            "Frozen M4.1 ClassicChorus effective calibration (VibeTuningParams 0.010*2.4*1.2=0.0288, 0.040*1.75*1.24=0.0868)",
            "Exact IEEE-754 float32 literals matching M4.1 production Studio ClassicChorus"
        },
        {
            "cand_b_m5",
            "Candidate B (M5 optimized operating region + 24/70 ms thermal constants)",
            "M5",
            kOpticalModelVersion,
            make_cand_b_m5_calibration(),
            1u,
            "deterministic_seed_1_or_nominal_zero_tolerance",
            0.58f,
            0.98f,
            "extended_14x10_nonzero_depth",
            "equal_trajectory_weight_4cell_log_arith_mean",
            44100u,
            "M5 least_squares operating-region fit from m5_optical_id.py verified at 44100 Hz",
            "Stored at 4-decimal precision from M5 docs/regression/m5/calibration-candidates.csv (original optimizer searched at 4410->8000 Hz clamped rate)"
        },
        {
            "cand_b_region",
            "B_REGION factorial arm (Candidate B operating region + Original A thermal constants)",
            "M5.1",
            kOpticalModelVersion,
            make_cand_b_region_calibration(),
            1u,
            "deterministic_seed_1_or_nominal_zero_tolerance",
            0.58f,
            0.98f,
            "factorial_ablation_arm",
            "unfitted_factorial_combination",
            44100u,
            "Controlled M5.1G factorial arm isolating Cand B lampBias/intensityBias/lampDrive/regionPower with Cand A 28.8/86.8 ms thermal",
            "Combines Cand B 4-decimal operating-region values with exact Cand A thermal timing"
        },
        {
            "cand_b_thermal",
            "B_THERMAL factorial arm (Candidate B 24/70 ms thermal + Original A operating region)",
            "M5.1",
            kOpticalModelVersion,
            make_cand_b_thermal_calibration(),
            1u,
            "deterministic_seed_1_or_nominal_zero_tolerance",
            0.58f,
            0.98f,
            "factorial_ablation_arm",
            "unfitted_factorial_combination",
            44100u,
            "Controlled M5.1G factorial arm isolating Cand B 24/70 ms thermal constants with Cand A operating region",
            "Exact IEEE-754 float32 literals"
        },
        {
            "cand_b_power",
            "B_POWER single-factor arm (Candidate B regionPower=2.6280 + remaining Original A)",
            "M5.1",
            kOpticalModelVersion,
            make_cand_b_power_calibration(),
            1u,
            "deterministic_seed_1_or_nominal_zero_tolerance",
            0.58f,
            0.98f,
            "factorial_ablation_arm",
            "unfitted_single_parameter_perturbation",
            44100u,
            "Controlled M5.1G arm isolating regionPower=2.6280 while holding lampBias/intensityBias/lampDrive/thermal at Cand A",
            "Exact 4-decimal regionPower from M5 Candidate B"
        },
        {
            "cand_b_refit",
            "B_REFIT constrained refit (Original A 28.8/86.8 ms thermal + refit operating region @ 11025 Hz)",
            "M5.1",
            kOpticalModelVersion,
            make_cand_b_refit_calibration(),
            1u,
            "deterministic_seed_1_or_nominal_zero_tolerance",
            0.58f,
            0.98f,
            "extended_14x10_nonzero_depth",
            "equal_trajectory_weight_4cell_log_arith_mean",
            11025u,
            "M5.1G constrained bounded refit via m5_optical_id.py searching at valid 11025 Hz and verified at 44100 Hz",
            "Full double-to-float32 precision directly from scipy.optimize.least_squares output"
        },
    };
    return kRegistry;
}

inline const OpticalCalibrationRecord& get_calibration_record(const std::string& candidate_id) {
    for (const auto& rec : calibration_registry()) {
        if (rec.candidate_id == candidate_id) return rec;
    }
    throw std::runtime_error("Unknown optical calibration candidate_id: " + candidate_id);
}

inline OpticalCalibration get_optical_calibration(const std::string& candidate_id, bool nominal = false) {
    OpticalCalibration c = get_calibration_record(candidate_id).cal;
    return nominal ? OpticalModel::make_nominal(c) : c;
}

inline OpticalCalibrationRecord parse_bias_region_override(const std::string& spec,
                                                           const std::string& base_id = "cand_b_m5",
                                                           const std::string& override_id = "custom_override") {
    std::istringstream iss(spec);
    double lb = 0.0, ib = 0.0, ld = 0.0, rp = 0.0;
    if (!(iss >> lb >> ib >> ld >> rp)) {
        throw std::runtime_error("Malformed --cand-bias-region (expected 4 numbers): '" + spec + "'");
    }
    std::string trailing;
    if (iss >> trailing) {
        throw std::runtime_error("Unexpected trailing token '" + trailing + "' in --cand-bias-region: '" + spec + "'");
    }
    OpticalCalibrationRecord rec = get_calibration_record(base_id);
    rec.candidate_id = override_id;
    rec.description = "User CLI --cand-bias-region override (" + spec + ")";
    rec.source_milestone = "CLI_override";
    rec.provenance = "Explicit --cand-bias-region override from base " + base_id;
    rec.precision_note = "User-supplied ASCII values";
    rec.cal.lampBias = static_cast<float>(lb);
    rec.cal.intensityBias = static_cast<float>(ib);
    rec.cal.lampDrive = static_cast<float>(ld);
    rec.cal.regionPower = static_cast<float>(rp);

    std::string reason;
    if (!validate_optical_calibration(rec.cal, reason)) {
        throw std::runtime_error("Invalid optical calibration override (" + reason + ")");
    }
    return rec;
}

inline void write_calibration_manifest_json(const std::filesystem::path& out_path) {
    detail::ensure_parent_dir(out_path);
    std::ofstream out(out_path);
    if (!out) {
        throw std::runtime_error("Failed to open JSON calibration manifest for writing: " + out_path.string());
    }
    out << std::setprecision(9);
    out << "{\n"
        << "  \"schema_version\": \"pico2vibe.optical_calibration_manifest.v1\",\n"
        << "  \"model_version\": \"" << kOpticalModelVersion << "\",\n"
        << "  \"default_candidate_b_id\": \"cand_b_m5\",\n"
        << "  \"candidates\": [\n";
    const auto& reg = calibration_registry();
    for (size_t i = 0; i < reg.size(); ++i) {
        const auto& r = reg[i];
        const auto& c = r.cal;
        const std::string fp = optical_calibration_fingerprint(c, r.model_version);
        const std::string fp_nom = optical_calibration_fingerprint(OpticalModel::make_nominal(c), r.model_version);
        out << "    {\n"
            << "      \"candidate_id\": \"" << detail::json_escape(r.candidate_id) << "\",\n"
            << "      \"description\": \"" << detail::json_escape(r.description) << "\",\n"
            << "      \"source_milestone\": \"" << detail::json_escape(r.source_milestone) << "\",\n"
            << "      \"model_version\": \"" << detail::json_escape(r.model_version) << "\",\n"
            << "      \"fingerprint_varied\": \"" << fp << "\",\n"
            << "      \"fingerprint_nominal\": \"" << fp_nom << "\",\n"
            << "      \"default_seed\": " << r.default_seed << ",\n"
            << "      \"seed_policy\": \"" << detail::json_escape(r.seed_policy) << "\",\n"
            << "      \"fitting_domain\": {\n"
            << "        \"sweep_min\": " << r.fitting_sweep_min << ",\n"
            << "        \"sweep_max\": " << r.fitting_sweep_max << ",\n"
            << "        \"grid\": \"" << detail::json_escape(r.fitting_grid) << "\",\n"
            << "        \"weighting\": \"" << detail::json_escape(r.fitting_weighting) << "\",\n"
            << "        \"sample_rate_hz\": " << r.fitting_sample_rate_hz << "\n"
            << "      },\n"
            << "      \"provenance\": \"" << detail::json_escape(r.provenance) << "\",\n"
            << "      \"precision_note\": \"" << detail::json_escape(r.precision_note) << "\",\n"
            << "      \"parameters\": {\n"
            << "        \"lampAttack\": " << c.lampAttack << ",\n"
            << "        \"lampRelease\": " << c.lampRelease << ",\n"
            << "        \"lampGamma\": " << c.lampGamma << ",\n"
            << "        \"lampBias\": " << c.lampBias << ",\n"
            << "        \"intensityBias\": " << c.intensityBias << ",\n"
            << "        \"lampDrive\": " << c.lampDrive << ",\n"
            << "        \"ldrAttack\": " << c.ldrAttack << ",\n"
            << "        \"ldrRelease\": " << c.ldrRelease << ",\n"
            << "        \"ldrCurve\": " << c.ldrCurve << ",\n"
            << "        \"regionPower\": " << c.regionPower << ",\n"
            << "        \"tolerance\": " << c.tolerance << "\n"
            << "      },\n"
            << "      \"cells\": [\n";
        for (int k = 0; k < 4; ++k) {
            out << "        {\"cell\": " << (k + 1)
                << ", \"mean_ohms\": " << c.cells[k].measuredMeanResistance
                << ", \"min_ohms\": " << c.cells[k].measuredMinResistance
                << ", \"max_ohms\": " << c.cells[k].measuredMaxResistance
                << ", \"sensitivity\": " << c.cells[k].sensitivity
                << ", \"responseScale\": " << c.cells[k].responseScale << "}"
                << (k < 3 ? "," : "") << "\n";
        }
        out << "      ]\n"
            << "    }" << (i + 1 < reg.size() ? "," : "") << "\n";
    }
    out << "  ]\n}\n";
    out.flush();
    if (!out) {
        throw std::runtime_error("Failed while writing JSON calibration manifest: " + out_path.string());
    }
}

inline void write_calibration_manifest_csv(const std::filesystem::path& out_path) {
    detail::ensure_parent_dir(out_path);
    std::ofstream out(out_path);
    if (!out) {
        throw std::runtime_error("Failed to open calibration manifest CSV: " + out_path.string());
    }
    out << std::setprecision(9);
    out << "candidate_id,description,source_milestone,model_version,fingerprint_varied,fingerprint_nominal,"
        << "lampAttack,lampRelease,lampGamma,lampBias,intensityBias,lampDrive,"
        << "ldrAttack,ldrRelease,ldrCurve,regionPower,tolerance,default_seed,seed_policy,"
        << "fitting_sweep_min,fitting_sweep_max,fitting_grid,fitting_weighting,fitting_sample_rate_hz,"
        << "cell1_mean_min_max_sens_resp,cell2_mean_min_max_sens_resp,cell3_mean_min_max_sens_resp,cell4_mean_min_max_sens_resp,"
        << "provenance,precision_note\n";
    for (const auto& r : calibration_registry()) {
        const auto& c = r.cal;
        out << detail::csv_escape(r.candidate_id) << ','
            << detail::csv_escape(r.description) << ','
            << detail::csv_escape(r.source_milestone) << ','
            << detail::csv_escape(r.model_version) << ','
            << optical_calibration_fingerprint(c, r.model_version) << ','
            << optical_calibration_fingerprint(OpticalModel::make_nominal(c), r.model_version) << ','
            << c.lampAttack << ',' << c.lampRelease << ',' << c.lampGamma << ','
            << c.lampBias << ',' << c.intensityBias << ',' << c.lampDrive << ','
            << c.ldrAttack << ',' << c.ldrRelease << ',' << c.ldrCurve << ','
            << c.regionPower << ',' << c.tolerance << ','
            << r.default_seed << ',' << detail::csv_escape(r.seed_policy) << ','
            << r.fitting_sweep_min << ',' << r.fitting_sweep_max << ','
            << detail::csv_escape(r.fitting_grid) << ','
            << detail::csv_escape(r.fitting_weighting) << ','
            << r.fitting_sample_rate_hz;
        for (int k = 0; k < 4; ++k) {
            std::ostringstream cs;
            cs << std::setprecision(8)
               << c.cells[k].measuredMeanResistance << ';'
               << c.cells[k].measuredMinResistance << ';'
               << c.cells[k].measuredMaxResistance << ';'
               << c.cells[k].sensitivity << ';'
               << c.cells[k].responseScale;
            out << ',' << detail::csv_escape(cs.str());
        }
        out << ',' << detail::csv_escape(r.provenance)
            << ',' << detail::csv_escape(r.precision_note) << '\n';
    }
    out.flush();
    if (!out) {
        throw std::runtime_error("Failed writing calibration manifest CSV: " + out_path.string());
    }
}

inline void write_calibration_fingerprints_csv(const std::filesystem::path& out_path) {
    detail::ensure_parent_dir(out_path);
    std::ofstream out(out_path);
    if (!out) {
        throw std::runtime_error("Failed to open calibration fingerprints CSV: " + out_path.string());
    }
    out << "candidate_id,nominal,tolerance,fingerprint,model_version\n";
    for (const auto& r : calibration_registry()) {
        out << r.candidate_id << ",0," << r.cal.tolerance << ','
            << optical_calibration_fingerprint(r.cal, r.model_version) << ',' << r.model_version << '\n';
        const auto nom = OpticalModel::make_nominal(r.cal);
        out << r.candidate_id << ",1," << nom.tolerance << ','
            << optical_calibration_fingerprint(nom, r.model_version) << ',' << r.model_version << '\n';
    }
    out.flush();
    if (!out) {
        throw std::runtime_error("Failed writing calibration fingerprints CSV: " + out_path.string());
    }
}

}  // namespace pico2vibe_cal
