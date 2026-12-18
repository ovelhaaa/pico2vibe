#include "dsp/vibe_core.hpp"
#include "dsp/factory_presets.hpp"
#include "dsp/production_optical_calibration.hpp"
#include "audio_analysis.hpp"
#include "loudness.hpp"
#include "optical_calibrations.hpp"
#include "processor.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr double kPi = 3.14159265358979323846;

void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error(msg);
}

// Independent literal construction of the approved M5.1 cand_b_refit calibration.
// Does NOT call pico2vibe::make_production_optical_calibration(), avoiding circularity.
OpticalCalibration make_experimental_b_refit_reference() {
    OpticalCalibration c;
    c.lampAttack = 0.02880f;
    c.lampRelease = 0.08680f;
    c.lampGamma = 1.50000f;
    c.lampBias = 0.4214146236122678f;
    c.intensityBias = 0.053932325649448006f;
    c.lampDrive = 0.9713332182202683f;
    c.ldrAttack = 0.00300f;
    c.ldrRelease = 0.01200f;
    c.ldrCurve = 1.20000f;
    c.regionPower = 2.5428810396024337f;
    c.tolerance = 0.01200f;
    return c;
}

struct GroupSpec {
    std::string name;
    bool chorus;
    float rate_hz;
    float depth;
    float feedback;
    float mix;
    float input_drive;
    float sweep_min;
    float sweep_max;
    float lamp_lag;
    int factory_preset_for_studio;
};

const std::vector<GroupSpec>& control_groups() {
    static const std::vector<GroupSpec> kGroups = {
        {"classic_pulse", true, 0.78f, 0.76f, 0.25f, 0.50f, 1.55f, 0.56f, 0.96f, 1.10f, 0},
        {"slow_deep", true, 0.35f, 0.90f, 0.45f, 0.55f, 1.80f, 0.48f, 1.00f, 1.30f, -1},
        {"medium_pulse", true, 1.10f, 0.80f, 0.30f, 0.50f, 1.55f, 0.56f, 0.96f, 1.00f, -1},
        {"fast_rotary", true, 4.60f, 0.42f, 0.10f, 0.38f, 1.35f, 0.60f, 0.88f, 0.55f, 8},
        {"vibrato", false, 1.05f, 0.64f, 0.14f, 1.00f, 1.35f, 0.58f, 0.92f, 1.12f, 5},
        {"clean_shallow", true, 0.55f, 0.40f, 0.07f, 0.28f, 1.00f, 0.62f, 0.86f, 0.85f, 7},
    };
    return kGroups;
}

UnivibeParams make_studio_params(const GroupSpec& grp,
                                 float sr_hz,
                                 UnivibeParams::QualityMode qm,
                                 const OpticalCalibration* exp_override) {
    UnivibeParams p;
    if (grp.factory_preset_for_studio >= 0) {
        p.factory_preset = grp.factory_preset_for_studio;
    } else {
        p.preset = UnivibeParams::Preset::classic_chorus;
        p.mode_chorus = grp.chorus;
        p.rate_hz = grp.rate_hz;
        p.depth = grp.depth;
        p.feedback = grp.feedback;
        p.mix = grp.mix;
        p.input_drive = grp.input_drive;
        p.override_sweep = true;
        p.sweep_min = grp.sweep_min;
        p.sweep_max = grp.sweep_max;
        p.lamp_lag = grp.lamp_lag;
    }
    p.sample_rate_hz = sr_hz;
    p.quality_mode = qm;
    p.output_conditioning = true;
    p.seed = 1u;
    if (exp_override != nullptr) {
        p.has_optical_calibration = true;
        p.optical_calibration = *exp_override;
    }
    return p;
}

void generate_signal(const std::string& sig_name, uint32_t sr, double sec,
                     std::vector<float>& left, std::vector<float>& right) {
    const size_t n = static_cast<size_t>(std::llround(sec * static_cast<double>(sr)));
    left.assign(n, 0.0f);
    right.assign(n, 0.0f);
    if (sig_name == "impulse") {
        if (!left.empty()) {
            left[0] = 0.8f;
            right[0] = 0.8f;
        }
    } else if (sig_name == "sine_440hz") {
        for (size_t i = 0; i < n; ++i) {
            const float s = static_cast<float>(0.45 * std::sin(2.0 * kPi * 440.0 * i / sr));
            left[i] = right[i] = s;
        }
    } else if (sig_name == "sine_1khz") {
        for (size_t i = 0; i < n; ++i) {
            const float s = static_cast<float>(0.45 * std::sin(2.0 * kPi * 1000.0 * i / sr));
            left[i] = right[i] = s;
        }
    } else if (sig_name == "broadband_noise") {
        uint32_t rng = 0x51A7F00Du;
        for (size_t i = 0; i < n; ++i) {
            rng = rng * 1664525u + 1013904223u;
            const float w = static_cast<float>(
                (static_cast<double>((rng >> 8) & 0x00FFFFFFu) / 16777215.0 * 2.0 - 1.0) * 0.28);
            left[i] = right[i] = w;
        }
    } else if (sig_name == "multitone") {
        const double freqs[4] = {110.0, 330.0, 1320.0, 4180.0};
        for (size_t i = 0; i < n; ++i) {
            const double t = static_cast<double>(i) / sr;
            double s = 0.0;
            for (int k = 0; k < 4; ++k) s += 0.14 * std::sin(2.0 * kPi * freqs[k] * t + 0.37 * k);
            left[i] = right[i] = static_cast<float>(s);
        }
    } else if (sig_name == "transient_decay") {
        const double notes[3] = {146.83, 220.0, 329.63};
        for (size_t i = 0; i < n; ++i) {
            const double t = static_cast<double>(i) / sr;
            const double lt = std::fmod(t, 0.5);
            const double env = (1.0 - std::exp(-140.0 * lt)) * std::exp(-4.5 * lt);
            double s = 0.0;
            for (int k = 0; k < 3; ++k) {
                s += 0.22 * env * (std::sin(2.0 * kPi * notes[k] * lt) + 0.35 * std::sin(2.0 * kPi * 2.0 * notes[k] * lt));
            }
            left[i] = right[i] = static_cast<float>(s);
        }
    } else if (sig_name == "silence_reactivation") {
        const size_t t1 = n / 3;
        const size_t t2 = (2 * n) / 3;
        for (size_t i = 0; i < n; ++i) {
            float s = 0.0f;
            if (i < t1 || i >= t2) {
                s = static_cast<float>(0.35 * std::sin(2.0 * kPi * 330.0 * i / sr));
            }
            left[i] = right[i] = s;
        }
    } else {
        throw std::runtime_error("Unknown signal: " + sig_name);
    }
}

struct EquivMetrics {
    double max_abs_err = 0.0;
    double rms_residual = 0.0;
    double rel_null_db = -240.0;
    double rms_a = 0.0;
    double rms_b = 0.0;
    double rms_diff = 0.0;
    double peak_a = 0.0;
    double peak_b = 0.0;
    double peak_diff = 0.0;
    double lufs_a = -120.0;
    double lufs_b = -120.0;
    double lufs_diff = 0.0;
    double corr_a = 1.0;
    double corr_b = 1.0;
};

EquivMetrics compare_buffers(const StereoBuffer& a, const StereoBuffer& b) {
    require(a.left.size() == b.left.size() && a.right.size() == b.right.size(), "Buffer size mismatch");
    const size_t n = a.left.size();
    EquivMetrics m;
    double err2 = 0.0, ref2 = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double al = a.left[i], ar = a.right[i];
        const double bl = b.left[i], br = b.right[i];
        require(std::isfinite(al) && std::isfinite(ar) && std::isfinite(bl) && std::isfinite(br),
                "Non-finite audio sample in equivalence test");
        const double dl = bl - al;
        const double dr = br - ar;
        m.max_abs_err = std::max(m.max_abs_err, std::max(std::abs(dl), std::abs(dr)));
        err2 += 0.5 * (dl * dl + dr * dr);
        ref2 += 0.5 * (al * al + ar * ar);
    }
    m.rms_residual = std::sqrt(err2 / static_cast<double>(std::max<size_t>(1, n)));
    const double ref_rms = std::sqrt(ref2 / static_cast<double>(std::max<size_t>(1, n)));
    m.rel_null_db = (m.rms_residual <= 0.0) ? -240.0 : 20.0 * std::log10((m.rms_residual + 1e-15) / (ref_rms + 1e-15));

    const auto bm_a = pico2vibe_audio::analyze_basic_audio(a, nullptr, true);
    const auto bm_b = pico2vibe_audio::analyze_basic_audio(b, nullptr, true);
    const auto la = pico2vibe_audio::measure_bs1770_loudness(a);
    const auto lb = pico2vibe_audio::measure_bs1770_loudness(b);

    m.rms_a = bm_a.rms;
    m.rms_b = bm_b.rms;
    m.rms_diff = bm_b.rms - bm_a.rms;
    m.peak_a = bm_a.peak;
    m.peak_b = bm_b.peak;
    m.peak_diff = bm_b.peak - bm_a.peak;
    m.lufs_a = la.lufs;
    m.lufs_b = lb.lufs;
    m.lufs_diff = (la.lufs_valid && lb.lufs_valid) ? (lb.lufs - la.lufs) : 0.0;
    m.corr_a = bm_a.stereo_corr;
    m.corr_b = bm_b.stereo_corr;
    return m;
}

struct CapturedRef {
    std::vector<float> left;
    std::vector<float> right;
};

std::unordered_map<std::string, CapturedRef> load_baseline_bin(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("Cannot open baseline bin: " + path.string());
    char magic[8]{};
    in.read(magic, 8);
    if (!in || std::memcmp(magic, "M51BRF1\0", 8) != 0) {
        throw std::runtime_error("Invalid baseline binary header");
    }
    std::unordered_map<std::string, CapturedRef> out;
    while (true) {
        uint32_t klen = 0;
        if (!in.read(reinterpret_cast<char*>(&klen), sizeof(klen))) break;
        std::string key(klen, '\0');
        in.read(key.data(), klen);
        uint32_t n = 0;
        in.read(reinterpret_cast<char*>(&n), sizeof(n));
        CapturedRef ref;
        ref.left.resize(n);
        ref.right.resize(n);
        in.read(reinterpret_cast<char*>(ref.left.data()), static_cast<std::streamsize>(n * sizeof(float)));
        in.read(reinterpret_cast<char*>(ref.right.data()), static_cast<std::streamsize>(n * sizeof(float)));
        if (!in) throw std::runtime_error("Truncated baseline binary record for " + key);
        out.emplace(key + "|n=" + std::to_string(n), std::move(ref));
    }
    return out;
}

struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool bool_val = false;
    double num_val = 0.0;
    std::string str_val;
    std::vector<JsonValue> arr_val;
    std::unordered_map<std::string, JsonValue> obj_val;
};

class JsonParser {
public:
    explicit JsonParser(const std::string& input) : s_(input) {}

    JsonValue parse() {
        skip_ws();
        JsonValue val = parse_value();
        skip_ws();
        require(pos_ == s_.size(), "Unexpected trailing data in manifest JSON");
        return val;
    }

private:
    const std::string& s_;
    size_t pos_ = 0;

    void skip_ws() {
        while (pos_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[pos_]))) {
            ++pos_;
        }
    }

    char peek() const {
        require(pos_ < s_.size(), "Unexpected end of manifest JSON");
        return s_[pos_];
    }

    void expect(char ch) {
        require(peek() == ch, std::string("Expected '") + ch + "' in manifest JSON");
        ++pos_;
    }

    JsonValue parse_value() {
        skip_ws();
        const char ch = peek();
        if (ch == '{') return parse_object();
        if (ch == '[') return parse_array();
        if (ch == '"') {
            JsonValue v;
            v.type = JsonValue::Type::String;
            v.str_val = parse_string();
            return v;
        }
        if (ch == 't') {
            match_literal("true");
            JsonValue v;
            v.type = JsonValue::Type::Bool;
            v.bool_val = true;
            return v;
        }
        if (ch == 'f') {
            match_literal("false");
            JsonValue v;
            v.type = JsonValue::Type::Bool;
            v.bool_val = false;
            return v;
        }
        if (ch == 'n') {
            match_literal("null");
            return JsonValue{};
        }
        if (ch == '-' || std::isdigit(static_cast<unsigned char>(ch))) {
            return parse_number();
        }
        throw std::runtime_error(std::string("Unexpected character '") + ch + "' in manifest JSON");
    }

    void match_literal(const char* lit) {
        const size_t len = std::strlen(lit);
        require(s_.compare(pos_, len, lit) == 0, std::string("Invalid literal in manifest JSON, expected ") + lit);
        pos_ += len;
    }

    std::string parse_string() {
        expect('"');
        std::string out;
        while (pos_ < s_.size()) {
            const char ch = s_[pos_++];
            if (ch == '"') return out;
            if (ch == '\\') {
                require(pos_ < s_.size(), "Unterminated escape in manifest JSON string");
                const char esc = s_[pos_++];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    default: throw std::runtime_error("Unsupported escape sequence in manifest JSON string");
                }
            } else {
                out.push_back(ch);
            }
        }
        throw std::runtime_error("Unterminated string in manifest JSON");
    }

    JsonValue parse_number() {
        const char* start = s_.c_str() + pos_;
        char* end = nullptr;
        const double val = std::strtod(start, &end);
        require(end != start, "Invalid number in manifest JSON");
        require(std::isfinite(val), "Non-finite number in manifest JSON");
        pos_ = static_cast<size_t>(end - s_.c_str());
        JsonValue v;
        v.type = JsonValue::Type::Number;
        v.num_val = val;
        return v;
    }

    JsonValue parse_array() {
        expect('[');
        JsonValue v;
        v.type = JsonValue::Type::Array;
        skip_ws();
        if (peek() == ']') {
            ++pos_;
            return v;
        }
        while (true) {
            v.arr_val.push_back(parse_value());
            skip_ws();
            const char ch = peek();
            if (ch == ']') {
                ++pos_;
                return v;
            }
            expect(',');
        }
    }

    JsonValue parse_object() {
        expect('{');
        JsonValue v;
        v.type = JsonValue::Type::Object;
        skip_ws();
        if (peek() == '}') {
            ++pos_;
            return v;
        }
        while (true) {
            skip_ws();
            std::string key = parse_string();
            skip_ws();
            expect(':');
            JsonValue val = parse_value();
            auto [it, inserted] = v.obj_val.emplace(std::move(key), std::move(val));
            require(inserted, "Duplicate key in manifest JSON object: " + it->first);
            skip_ws();
            const char ch = peek();
            if (ch == '}') {
                ++pos_;
                return v;
            }
            expect(',');
        }
    }
};

const JsonValue& json_field(const JsonValue& obj, const std::string& key, const std::string& ctx) {
    require(obj.type == JsonValue::Type::Object, "Expected JSON object in " + ctx);
    const auto it = obj.obj_val.find(key);
    require(it != obj.obj_val.end(), "Manifest missing key '" + key + "' in " + ctx);
    return it->second;
}

const std::string& json_string(const JsonValue& obj, const std::string& key, const std::string& ctx) {
    const auto& v = json_field(obj, key, ctx);
    require(v.type == JsonValue::Type::String, "Expected string for '" + key + "' in " + ctx);
    return v.str_val;
}

double json_number(const JsonValue& obj, const std::string& key, const std::string& ctx) {
    const auto& v = json_field(obj, key, ctx);
    require(v.type == JsonValue::Type::Number && std::isfinite(v.num_val),
            "Expected finite number for '" + key + "' in " + ctx);
    return v.num_val;
}

std::array<double, 4> json_probe_array(const JsonValue& obj, const std::string& key, const std::string& ctx) {
    const auto& v = json_field(obj, key, ctx);
    require(v.type == JsonValue::Type::Array && v.arr_val.size() == 4u,
            "Expected 4-element probe array for '" + key + "' in " + ctx);
    std::array<double, 4> out{};
    for (size_t i = 0; i < 4u; ++i) {
        require(v.arr_val[i].type == JsonValue::Type::Number && std::isfinite(v.arr_val[i].num_val),
                "Expected finite probe sample for '" + key + "[" + std::to_string(i) + "]' in " + ctx);
        out[i] = v.arr_val[i].num_val;
    }
    return out;
}

UnivibeParams::QualityMode parse_quality_strict(const std::string& qstr, const std::string& case_id) {
    if (qstr == "eco") return UnivibeParams::QualityMode::eco;
    if (qstr == "standard") return UnivibeParams::QualityMode::standard;
    if (qstr == "high") return UnivibeParams::QualityMode::high;
    throw std::runtime_error("Unknown quality '" + qstr + "' in manifest case " + case_id);
}

void verify_manifest(const fs::path& manifest_path) {
    if (!fs::exists(manifest_path)) {
        throw std::runtime_error("Golden reference manifest not found: " + manifest_path.string());
    }
    std::ifstream in(manifest_path);
    require(in.is_open(), "Cannot open golden reference manifest: " + manifest_path.string());
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    require(!in.bad(), "Error reading golden reference manifest: " + manifest_path.string());

    const JsonValue root = JsonParser(text).parse();
    require(root.type == JsonValue::Type::Object, "Manifest root must be a JSON object");
    require(json_string(root, "freeze_identifier", "root") == pico2vibe::kProductionDspFreezeId,
            "Manifest freeze_identifier mismatch");
    require(json_string(root, "calibration_id", "root") == pico2vibe::kProductionOpticalCalibrationId,
            "Manifest calibration_id mismatch");
    require(json_string(root, "fingerprint_varied", "root") == pico2vibe::kProductionOpticalFingerprintVariedHex,
            "Manifest fingerprint_varied mismatch");
    require(json_string(root, "fingerprint_nominal", "root") == pico2vibe::kProductionOpticalFingerprintNominalHex,
            "Manifest fingerprint_nominal mismatch");

    const auto& cases_val = json_field(root, "cases", "root");
    require(cases_val.type == JsonValue::Type::Array, "Manifest 'cases' must be an array");

    constexpr double kProbeSampleTol = 1.0e-5;
    int matched = 0;
    bool saw_192k = false;
    for (size_t idx = 0; idx < cases_val.arr_val.size(); ++idx) {
        const auto& cobj = cases_val.arr_val[idx];
        const std::string ctx = "cases[" + std::to_string(idx) + "]";
        const std::string case_id = json_string(cobj, "case_id", ctx);
        const std::string grp_name = json_string(cobj, "group", case_id);
        const std::string sig_name = json_string(cobj, "signal", case_id);
        const double sr_num = json_number(cobj, "sample_rate_hz", case_id);
        require(sr_num > 0.0 && std::floor(sr_num) == sr_num && sr_num <= 1000000.0,
                "Invalid sample_rate_hz in manifest case " + case_id);
        const uint32_t sr = static_cast<uint32_t>(sr_num);
        const std::string qstr = json_string(cobj, "quality", case_id);
        const auto qm = parse_quality_strict(qstr, case_id);
        const double exp_rms = json_number(cobj, "rms", case_id);
        const double exp_peak = json_number(cobj, "peak", case_id);
        const double exp_dc = json_number(cobj, "dc_offset", case_id);
        const double exp_corr = json_number(cobj, "stereo_corr", case_id);
        const double exp_lufs = json_number(cobj, "lufs", case_id);
        const auto probe_l = json_probe_array(cobj, "probe_samples_l", case_id);
        const auto probe_r = json_probe_array(cobj, "probe_samples_r", case_id);

        const auto grp_it = std::find_if(control_groups().begin(), control_groups().end(),
            [&](const GroupSpec& g) { return g.name == grp_name; });
        require(grp_it != control_groups().end(), "Unknown group in manifest: " + grp_name);

        StereoBuffer buf;
        buf.sample_rate = sr;
        buf.source_channels = 2;
        generate_signal(sig_name, sr, 1.0, buf.left, buf.right);
        DesktopUnivibeProcessor proc(make_studio_params(*grp_it, static_cast<float>(sr), qm, nullptr));
        proc.process_in_place(buf.left, buf.right);
        const auto bm = pico2vibe_audio::analyze_basic_audio(buf, nullptr, true);
        const auto ld = pico2vibe_audio::measure_bs1770_loudness(buf);

        require(std::abs(bm.rms - exp_rms) <= 1.0e-4, "Golden RMS mismatch on " + case_id);
        require(std::abs(bm.peak - exp_peak) <= 1.0e-4, "Golden peak mismatch on " + case_id);
        require(std::abs(bm.dc_offset - exp_dc) <= 1.0e-4, "Golden DC mismatch on " + case_id);
        require(std::abs(bm.stereo_corr - exp_corr) <= 5.0e-4, "Golden stereo_corr mismatch on " + case_id);
        if (exp_lufs > -100.0) {
            require(ld.lufs_valid, "Golden LUFS invalid when valid measurement expected on " + case_id);
            require(std::abs(ld.lufs - exp_lufs) <= 0.05, "Golden LUFS mismatch on " + case_id);
        }

        const size_t n = buf.left.size();
        require(n >= 4u && buf.right.size() == n, "Invalid rendered buffer length on " + case_id);
        const std::array<size_t, 4> probe_indices = { 0u, n / 4u, n / 2u, (3u * n) / 4u };
        for (size_t p = 0; p < probe_indices.size(); ++p) {
            const size_t frame = probe_indices[p];
            const double act_l = static_cast<double>(buf.left[frame]);
            const double act_r = static_cast<double>(buf.right[frame]);
            require(std::isfinite(act_l) && std::isfinite(act_r),
                    "Non-finite rendered probe sample on " + case_id);
            require(std::abs(act_l - probe_l[p]) <= kProbeSampleTol,
                    "Golden probe_samples_l mismatch at index " + std::to_string(p) + " on " + case_id);
            require(std::abs(act_r - probe_r[p]) <= kProbeSampleTol,
                    "Golden probe_samples_r mismatch at index " + std::to_string(p) + " on " + case_id);
        }

        if (sr == 192000u) saw_192k = true;
        ++matched;
    }
    require(matched >= 10, "Too few golden cases verified from manifest");
    require(saw_192k, "Manifest did not verify a 192 kHz golden render");
    std::cout << "[PASS] golden-reference-manifest verified (" << matched << " numerical cases)\n";
}

}  // namespace

int main(int argc, char** argv) {
    try {
        fs::path baseline_bin;
        fs::path export_csv;
        fs::path manifest_path;
        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--verify-baseline-bin" && i + 1 < argc) baseline_bin = argv[++i];
            else if (arg == "--export-csv" && i + 1 < argc) export_csv = argv[++i];
            else if (arg == "--manifest" && i + 1 < argc) manifest_path = argv[++i];
            else throw std::runtime_error("Unknown arg: " + arg);
        }

        const OpticalCalibration exp_cal = make_experimental_b_refit_reference();
        const OpticalCalibration prod_cal = pico2vibe::make_production_optical_calibration();
        require(pico2vibe::optical_calibration_fingerprint_u64(exp_cal) ==
                    pico2vibe::kProductionOpticalFingerprintVariedU64,
                "Experimental B_REFIT fingerprint mismatch");
        require(pico2vibe::optical_calibration_fingerprint_u64(prod_cal) ==
                    pico2vibe::kProductionOpticalFingerprintVariedU64,
                "Production B_REFIT fingerprint mismatch");

        const bool verify_baseline = !baseline_bin.empty();
        std::unordered_map<std::string, CapturedRef> baseline_refs;
        if (verify_baseline) {
            baseline_refs = load_baseline_bin(baseline_bin);
        }

        std::ofstream csv;
        if (!export_csv.empty()) {
            pico2vibe_cal::detail::ensure_parent_dir(export_csv);
            csv.open(export_csv);
            if (!csv) throw std::runtime_error("Cannot open export CSV: " + export_csv.string());
            csv << std::setprecision(9);
            csv << "suite,group,signal,sample_rate_hz,quality,block_pattern,calibration_fingerprint,"
                << "max_abs_error,rms_residual,relative_null_db,rms_exp,rms_prod,rms_diff,"
                << "peak_exp,peak_prod,peak_diff,lufs_exp,lufs_prod,lufs_diff,corr_exp,corr_prod,"
                << "baseline_bin_max_abs_error\n";
        }

        double worst_max_err = 0.0;
        double worst_baseline_err = 0.0;
        int total_cases = 0;

        auto run_pair = [&](const std::string& suite,
                            const GroupSpec& grp,
                            const std::string& sig_name,
                            uint32_t sr,
                            UnivibeParams::QualityMode qm,
                            double sec,
                            const std::string& key_for_bin) {
            StereoBuffer buf_exp, buf_prod;
            buf_exp.sample_rate = buf_prod.sample_rate = sr;
            buf_exp.source_channels = buf_prod.source_channels = 2;
            generate_signal(sig_name, sr, sec, buf_exp.left, buf_exp.right);
            buf_prod.left = buf_exp.left;
            buf_prod.right = buf_exp.right;

            DesktopUnivibeProcessor proc_exp(make_studio_params(grp, static_cast<float>(sr), qm, &exp_cal));
            DesktopUnivibeProcessor proc_prod(make_studio_params(grp, static_cast<float>(sr), qm, nullptr));
            require(pico2vibe::optical_calibration_fingerprint_u64(proc_prod.effective_calibration()) ==
                        pico2vibe::kProductionOpticalFingerprintVariedU64,
                    "Effective production calibration fingerprint mismatch");

            proc_exp.process_in_place(buf_exp.left, buf_exp.right);
            proc_prod.process_in_place(buf_prod.left, buf_prod.right);

            const EquivMetrics m = compare_buffers(buf_exp, buf_prod);
            worst_max_err = std::max(worst_max_err, m.max_abs_err);
            require(m.max_abs_err == 0.0,
                    "Non-zero error between experimental G_studio_b_refit and M5.2 production on " + key_for_bin
                    + ": err=" + std::to_string(m.max_abs_err));

            double bin_err = -1.0;
            if (verify_baseline && !key_for_bin.empty()) {
                const std::string bin_key = key_for_bin + "|n=" + std::to_string(buf_prod.left.size());
                auto it = baseline_refs.find(bin_key);
                require(it != baseline_refs.end(), "Missing baseline binary key: " + bin_key);
                require(it->second.left.size() == buf_prod.left.size()
                            && it->second.right.size() == buf_prod.right.size(),
                        "Baseline binary length mismatch");
                bin_err = 0.0;
                for (size_t i = 0; i < buf_prod.left.size(); ++i) {
                    const float pl = buf_prod.left[i];
                    const float pr = buf_prod.right[i];
                    const float bl = it->second.left[i];
                    const float br = it->second.right[i];
                    require(std::isfinite(pl) && std::isfinite(pr) && std::isfinite(bl) && std::isfinite(br),
                            "Non-finite audio sample in baseline binary comparison on " + key_for_bin);
                    bin_err = std::max(bin_err, static_cast<double>(std::abs(pl - bl)));
                    bin_err = std::max(bin_err, static_cast<double>(std::abs(pr - br)));
                }
                worst_baseline_err = std::max(worst_baseline_err, bin_err);
                require(bin_err == 0.0,
                        "Non-zero error vs pre-change M5.1 binary capture on " + key_for_bin
                        + ": err=" + std::to_string(bin_err));
            }

            if (csv.is_open()) {
                const std::string qstr = (qm == UnivibeParams::QualityMode::eco) ? "eco"
                    : (qm == UnivibeParams::QualityMode::standard ? "standard" : "high");
                csv << suite << ',' << grp.name << ',' << sig_name << ',' << sr << ',' << qstr << ",PERIOD_32,"
                    << pico2vibe::kProductionOpticalFingerprintVariedHex << ','
                    << m.max_abs_err << ',' << m.rms_residual << ',' << m.rel_null_db << ','
                    << m.rms_a << ',' << m.rms_b << ',' << m.rms_diff << ','
                    << m.peak_a << ',' << m.peak_b << ',' << m.peak_diff << ','
                    << m.lufs_a << ',' << m.lufs_b << ',' << m.lufs_diff << ','
                    << m.corr_a << ',' << m.corr_b << ',' << bin_err << '\n';
            }
            ++total_cases;
        };

        // 1. All 6 groups x 7 signals @ 44100 Hz High
        const std::vector<std::string> signals = {
            "impulse", "sine_440hz", "sine_1khz", "broadband_noise",
            "multitone", "transient_decay", "silence_reactivation"
        };
        for (const auto& grp : control_groups()) {
            for (const auto& sig : signals) {
                run_pair("groups_x_signals", grp, sig, 44100u, UnivibeParams::QualityMode::high, 1.5,
                         "grp=" + grp.name + "|sig=" + sig + "|sr=44100|q=high");
            }
        }

        // 2. All 6 sample rates (44.1k .. 192k)
        for (uint32_t sr : {44100u, 48000u, 88200u, 96000u, 176400u, 192000u}) {
            for (const char* gname : {"classic_pulse", "vibrato"}) {
                const auto& grp = *std::find_if(control_groups().begin(), control_groups().end(),
                    [&](const GroupSpec& g) { return g.name == gname; });
                for (const char* sig : {"sine_440hz", "multitone"}) {
                    run_pair("sample_rates", grp, sig, sr, UnivibeParams::QualityMode::high, 0.75,
                             "grp=" + grp.name + "|sig=" + std::string(sig) + "|sr=" + std::to_string(sr) + "|q=high");
                }
            }
        }

        // 3. Quality modes Eco / Standard / High @ 48000 Hz
        for (auto qm : {UnivibeParams::QualityMode::eco, UnivibeParams::QualityMode::standard, UnivibeParams::QualityMode::high}) {
            const std::string qstr = (qm == UnivibeParams::QualityMode::eco) ? "eco"
                : (qm == UnivibeParams::QualityMode::standard ? "standard" : "high");
            run_pair("quality_modes", control_groups()[0], "transient_decay", 48000u, qm, 1.0,
                     "grp=classic_pulse|sig=transient_decay|sr=48000|q=" + qstr);
        }

        // 4. Block-size matrix (1, 16, 32, 64, 128, 256, 512, 1024, irregular) directly on Vibe
        //    Tests both: (a) bit-exact equivalence between exp and prod for each block pattern, and
        //    (b) block-size invariance vs PERIOD=32 reference (< 2e-6).
        {
            std::vector<float> src_l, src_r;
            generate_signal("multitone", 48000u, 0.5, src_l, src_r);
            const size_t n_total = src_l.size();

            auto render_vibe_blocks = [&](bool use_exp_override, const std::vector<int>& pattern) {
                std::array<float, PERIOD> il{}, ir{}, ol{}, orr{};
                Vibe v(ol.data(), orr.data());
                v.prepare(48000.0f);
                v.set_voicing(VibeVoicing::ClassicChorus);
                v.set_quality_mode(VibeQualityMode::High);
                if (use_exp_override) v.set_optical_calibration(exp_cal);
                v.reseed(1u);
                v.snap_smoothed_params();
                StereoBuffer out;
                out.sample_rate = 48000u;
                out.source_channels = 2;
                out.left.resize(n_total);
                out.right.resize(n_total);
                size_t pos = 0, pat_idx = 0;
                while (pos < n_total) {
                    const int host_bs = pattern[pat_idx++ % pattern.size()];
                    size_t remain_host = std::min(static_cast<size_t>(host_bs), n_total - pos);
                    while (remain_host > 0) {
                        const int take = static_cast<int>(std::min<size_t>(PERIOD, remain_host));
                        std::fill(il.begin(), il.end(), 0.0f);
                        std::fill(ir.begin(), ir.end(), 0.0f);
                        std::copy_n(src_l.data() + pos, take, il.data());
                        std::copy_n(src_r.data() + pos, take, ir.data());
                        v.out(il.data(), ir.data(), take);
                        std::copy_n(ol.data(), take, out.left.data() + pos);
                        std::copy_n(orr.data(), take, out.right.data() + pos);
                        pos += static_cast<size_t>(take);
                        remain_host -= static_cast<size_t>(take);
                    }
                }
                return out;
            };

            const StereoBuffer prod_32 = render_vibe_blocks(false, {32});
            const std::vector<std::pair<std::string, std::vector<int>>> patterns = {
                {"1", {1}}, {"16", {16}}, {"32", {32}}, {"64", {64}}, {"128", {128}},
                {"256", {256}}, {"512", {512}}, {"1024", {1024}},
                {"irregular", {5, 1, 17, 31, 2, 9, 23, 127}},
            };
            for (const auto& [pname, pat] : patterns) {
                const StereoBuffer a = render_vibe_blocks(true, pat);
                const StereoBuffer b = render_vibe_blocks(false, pat);
                const EquivMetrics m = compare_buffers(a, b);
                worst_max_err = std::max(worst_max_err, m.max_abs_err);
                require(m.max_abs_err == 0.0, "Block pattern " + pname + " broke B_REFIT parity");

                const EquivMetrics inv = compare_buffers(prod_32, b);
                require(inv.max_abs_err < 2.0e-6, "Block invariance violation on pattern " + pname);

                if (csv.is_open()) {
                    csv << "block_sizes,classic_pulse,multitone,48000,high," << pname << ','
                        << pico2vibe::kProductionOpticalFingerprintVariedHex << ','
                        << m.max_abs_err << ',' << m.rms_residual << ',' << m.rel_null_db << ','
                        << m.rms_a << ',' << m.rms_b << ',' << m.rms_diff << ','
                        << m.peak_a << ',' << m.peak_b << ',' << m.peak_diff << ','
                        << m.lufs_a << ',' << m.lufs_b << ',' << m.lufs_diff << ','
                        << m.corr_a << ',' << m.corr_b << ",-1\n";
                }
                ++total_cases;
            }
        }

        // 5. Persistence across all lifecycle transitions in Vibe
        {
            std::array<float, PERIOD> ol{}, orr{};
            Vibe v(ol.data(), orr.data());
            auto check_b_refit = [&](const char* stage) {
                require(pico2vibe::optical_calibration_fingerprint_u64(v.optical_calibration()) ==
                            pico2vibe::kProductionOpticalFingerprintVariedU64,
                        std::string("Lost B_REFIT reference_lamp at ") + stage);
                require(pico2vibe::optical_calibration_fingerprint_u64(v.studio_optical_calibration()) ==
                            pico2vibe::kProductionOpticalFingerprintVariedU64,
                        std::string("Lost B_REFIT studio_lamp at ") + stage);
            };
            check_b_refit("construction");
            for (float sr : {44100.0f, 48000.0f, 96000.0f, 192000.0f}) {
                v.prepare(sr);
                check_b_refit("prepare");
            }
            v.reseed(42u);
            check_b_refit("reseed");
            for (uint32_t i = 0; i < kVibeVoicingCount; ++i) {
                v.set_voicing(static_cast<VibeVoicing>(i));
                check_b_refit("set_voicing");
            }
            for (auto q : {VibeQualityMode::Eco, VibeQualityMode::Standard, VibeQualityMode::High}) {
                v.set_quality_mode(q);
                check_b_refit("set_quality_mode");
            }
            v.mode_chorus = false;
            check_b_refit("vibrato_mode");
            v.mode_chorus = true;
            check_b_refit("chorus_mode");
            v.clear_audio_history_keep_modulation();
            check_b_refit("clear_audio_history_keep_modulation");
        }

        if (!manifest_path.empty()) {
            verify_manifest(manifest_path);
        }

        if (!export_csv.empty()) {
            csv.flush();
            csv.close();
            require(static_cast<bool>(csv), "Failed writing/closing export CSV: " + export_csv.string());
        }

        std::cout << "[PASS] production_b_refit_equivalence_test (" << total_cases
                  << " cases, worst_max_abs_err=" << worst_max_err
                  << ", worst_baseline_bin_err=" << worst_baseline_err << ")\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "[FAIL] production_b_refit_equivalence_test: " << e.what() << '\n';
        return 1;
    }
}
