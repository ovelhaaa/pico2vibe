#pragma once

#include <cstdint>
#include <cstring>

#include "optical_model.hpp"

namespace pico2vibe {

inline constexpr const char* kProductionOpticalCalibrationId = "cand_b_refit";
inline constexpr const char* kProductionOpticalCalibrationName = "B_REFIT";
inline constexpr const char* kProductionDspRevision = "M5.2";
inline constexpr const char* kProductionDspFreezeId = "LUMNIVIBE_BETA1_BREFIT_V1";
inline constexpr const char* kProductionOpticalModelVersion = "optical_model_v2_dafx19_lut65";
inline constexpr uint32_t kProductionOpticalDefaultSeed = 1u;

inline constexpr uint64_t kProductionOpticalFingerprintVariedU64 = 0xa13b23431654e7abULL;
inline constexpr const char* kProductionOpticalFingerprintVariedHex = "a13b23431654e7ab";
inline constexpr uint64_t kProductionOpticalFingerprintNominalU64 = 0x67f5eeeec4416ab8ULL;
inline constexpr const char* kProductionOpticalFingerprintNominalHex = "67f5eeeec4416ab8";

// Frozen Beta 1 optical calibration (cand_b_refit / B_REFIT), preserved verbatim
// from M5.1 scientific evaluation without rounding or recalibration.
constexpr OpticalCalibration make_production_optical_calibration() noexcept {
    OpticalCalibration c{};
    c.lampAttack = 0.02880f;
    c.lampRelease = 0.08680f;
    c.lampGamma = 1.50000f;
    c.lampBias = 0.4214146236122678f;
    c.intensityBias = 0.053932325649448006f;
    c.lampDrive = 0.9713332182202683f;
    c.ldrAttack = 0.00300f;
    c.ldrRelease = 0.01200f;
    c.ldrCurve = 1.20000f;
    c.cells[0] = kDafxCells[0];
    c.cells[1] = kDafxCells[1];
    c.cells[2] = kDafxCells[2];
    c.cells[3] = kDafxCells[3];
    c.regionPower = 2.5428810396024337f;
    c.tolerance = 0.01200f;
    return c;
}

namespace detail {

inline uint64_t fnv1a_bytes_u64(uint64_t h, const void* ptr, std::size_t len) noexcept {
    const auto* bytes = static_cast<const uint8_t*>(ptr);
    for (std::size_t i = 0; i < len; ++i) {
        h ^= static_cast<uint64_t>(bytes[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

inline uint64_t fnv1a_f32_u64(uint64_t h, float v) noexcept {
    uint32_t bits = 0u;
    static_assert(sizeof(bits) == sizeof(v), "float must be 32-bit IEEE");
    std::memcpy(&bits, &v, sizeof(bits));
    if ((bits & 0x7FFFFFFFu) == 0u) {
        bits = 0u; // Canonicalize -0.0f to +0.0f without float equality.
    }
    const uint8_t le[4] = {
        static_cast<uint8_t>(bits & 0xFFu),
        static_cast<uint8_t>((bits >> 8) & 0xFFu),
        static_cast<uint8_t>((bits >> 16) & 0xFFu),
        static_cast<uint8_t>((bits >> 24) & 0xFFu),
    };
    return fnv1a_bytes_u64(h, le, sizeof(le));
}

inline uint64_t fnv1a_cstr_u64(uint64_t h, const char* s) noexcept {
    if (s != nullptr) {
        for (const char* p = s; *p != '\0'; ++p) {
            const uint8_t ch = static_cast<uint8_t>(*p);
            h ^= static_cast<uint64_t>(ch);
            h *= 1099511628211ULL;
        }
    }
    const uint8_t sep = 0xFFu;
    return fnv1a_bytes_u64(h, &sep, 1);
}

}  // namespace detail

inline uint64_t optical_calibration_fingerprint_u64(
    const OpticalCalibration& cal,
    const char* model_version = kProductionOpticalModelVersion) noexcept {
    uint64_t h = 14695981039346656037ULL;
    h = detail::fnv1a_cstr_u64(h, model_version ? model_version : kProductionOpticalModelVersion);
    h = detail::fnv1a_f32_u64(h, cal.lampAttack);
    h = detail::fnv1a_f32_u64(h, cal.lampRelease);
    h = detail::fnv1a_f32_u64(h, cal.lampGamma);
    h = detail::fnv1a_f32_u64(h, cal.lampBias);
    h = detail::fnv1a_f32_u64(h, cal.intensityBias);
    h = detail::fnv1a_f32_u64(h, cal.lampDrive);
    h = detail::fnv1a_f32_u64(h, cal.ldrAttack);
    h = detail::fnv1a_f32_u64(h, cal.ldrRelease);
    h = detail::fnv1a_f32_u64(h, cal.ldrCurve);
    for (int i = 0; i < 4; ++i) {
        h = detail::fnv1a_f32_u64(h, cal.cells[i].measuredMeanResistance);
        h = detail::fnv1a_f32_u64(h, cal.cells[i].measuredMinResistance);
        h = detail::fnv1a_f32_u64(h, cal.cells[i].measuredMaxResistance);
        h = detail::fnv1a_f32_u64(h, cal.cells[i].sensitivity);
        h = detail::fnv1a_f32_u64(h, cal.cells[i].responseScale);
    }
    h = detail::fnv1a_f32_u64(h, cal.regionPower);
    h = detail::fnv1a_f32_u64(h, cal.tolerance);
    return h;
}

}  // namespace pico2vibe
