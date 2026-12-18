#include "dsp/vibe_core.hpp"
#include "dsp/factory_presets.hpp"
#include "dsp/production_optical_calibration.hpp"

#include <array>
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <new>
#include <stdexcept>

namespace {

thread_local bool g_count_allocs = false;
thread_local std::size_t g_alloc_count = 0;

}  // namespace

void* operator new(std::size_t sz) {
    if (g_count_allocs) {
        ++g_alloc_count;
    }
    if (void* p = std::malloc(sz ? sz : 1)) {
        return p;
    }
    throw std::bad_alloc();
}

void operator delete(void* p) noexcept {
    std::free(p);
}

void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}

namespace {

void require(bool cond, const char* msg) {
    if (!cond) throw std::runtime_error(msg);
}

}  // namespace

int main() {
    try {
        std::array<float, PERIOD> in_l{}, in_r{}, out_l{}, out_r{};
        Vibe vibe(out_l.data(), out_r.data());

        // 1. Default variant MUST be Studio with B_REFIT production calibration,
        //    and LegacyOptical / historical calibrations remain selectable.
        require(vibe.get_processing_variant() == ProcessingVariant::Studio, "Default variant is not Studio");
        require(vibe.get_optical_topology() == OpticalTopology::StudioStereo, "Default topology is not StudioStereo");
        require(vibe.get_optical_mode() == OpticalMode::ReferenceOptical, "Default optical mode is not ReferenceOptical");
        require(!vibe.is_nominal_components(), "Default nominal_components must be false");
        require(pico2vibe::optical_calibration_fingerprint_u64(vibe.optical_calibration()) ==
                    pico2vibe::kProductionOpticalFingerprintVariedU64,
                "Default reference_lamp calibration is not B_REFIT");
        require(pico2vibe::optical_calibration_fingerprint_u64(vibe.studio_optical_calibration()) ==
                    pico2vibe::kProductionOpticalFingerprintVariedU64,
                "Default studio_lamp calibration is not B_REFIT");
        vibe.prepare(44100.0f);
        vibe.set_quality_mode(VibeQualityMode::High);
        require(pico2vibe::optical_calibration_fingerprint_u64(vibe.optical_calibration()) ==
                    pico2vibe::kProductionOpticalFingerprintVariedU64,
                "B_REFIT calibration lost after prepare()");

        OpticalCalibration m41_cal;
        m41_cal.lampAttack = 0.02880f;
        m41_cal.lampRelease = 0.08680f;
        vibe.set_optical_calibration(m41_cal);
        require(pico2vibe::optical_calibration_fingerprint_u64(vibe.optical_calibration()) !=
                    pico2vibe::kProductionOpticalFingerprintVariedU64,
                "Explicit historical calibration override did not apply");
        vibe.clear_optical_calibration();
        require(pico2vibe::optical_calibration_fingerprint_u64(vibe.optical_calibration()) ==
                    pico2vibe::kProductionOpticalFingerprintVariedU64,
                "clear_optical_calibration() did not restore B_REFIT");

        vibe.set_optical_mode(OpticalMode::LegacyOptical);
        for (int i = 0; i < 64; ++i) {
            for (int k = 0; k < PERIOD; ++k) in_l[k] = in_r[k] = 0.2f * std::sin(0.04f * k);
            vibe.out(in_l.data(), in_r.data(), PERIOD);
        }
        vibe.set_optical_mode(OpticalMode::ReferenceOptical);

        // 2. Zero heap allocations in both Studio and Reference Vibe::out()
        g_alloc_count = 0;
        g_count_allocs = true;
        for (int i = 0; i < 128; ++i) {
            vibe.out(in_l.data(), in_r.data(), PERIOD);
        }
        vibe.set_processing_variant(ProcessingVariant::Reference);
        for (int i = 0; i < 128; ++i) {
            vibe.out(in_l.data(), in_r.data(), PERIOD);
        }
        g_count_allocs = false;
        require(g_alloc_count == 0, "Dynamic heap allocation detected inside Vibe::out() or variant switch");

        // 3. Factory presets count and parameter count contract preserved
        require(vibe_param_count() == 20u, "Unexpected parameter count change");
        require(sizeof(pico2vibe::kFactoryPresets) / sizeof(pico2vibe::kFactoryPresets[0]) == 12u,
                "Unexpected factory preset count change");

        std::cout << "studio_compatibility_test passed (sizeof(Vibe)=" << sizeof(Vibe)
                  << ", allocs=" << g_alloc_count << ")\n";
        return EXIT_SUCCESS;
    } catch (const std::exception& e) {
        g_count_allocs = false;
        std::cerr << "studio_compatibility_test failed: " << e.what() << '\n';
        return EXIT_FAILURE;
    }
}
