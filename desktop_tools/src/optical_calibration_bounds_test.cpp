#include "dsp/optical_model.hpp"
#include "dsp/production_optical_calibration.hpp"
#include "dsp/vibe_core.hpp"
#include "optical_calibrations.hpp"

#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace {

void require(bool cond, const char* msg) {
    if (!cond) throw std::runtime_error(msg);
}

}  // namespace

int main() {
    try {
        // 1. Nominal tolerance must disable unit dispersion completely
        OpticalCalibration nom = OpticalModel::make_nominal(OpticalCalibration{});
        OpticalModel m_a, m_b;
        m_a.prepare(48000.0f);
        m_b.prepare(48000.0f);
        m_a.configure(nom, 11u);
        m_b.configure(nom, 999u);
        for (int c = 0; c < 4; ++c) {
            require(m_a.cell_min(c) == kDafxCells[c].measuredMinResistance, "Nominal min R mismatch");
            require(m_a.cell_max(c) == kDafxCells[c].measuredMaxResistance, "Nominal max R mismatch");
            require(m_a.resistance_for_brightness(0.5f, c) == m_b.resistance_for_brightness(0.5f, c),
                    "Nominal curve depended on seed");
        }

        // 2. Monotonicity & bounds across normal & candidate calibrations across sample rates
        const OpticalCalibration cand_b = pico2vibe_cal::get_optical_calibration("cand_b_m5", true);
        for (float sr : {44100.0f, 48000.0f, 96000.0f, 192000.0f}) {
            OpticalModel ref;
            ref.prepare(sr);
            ref.configure(cand_b, 1u);
            for (int c = 0; c < 4; ++c) {
                float prev = ref.resistance_for_brightness(0.0f, c);
                for (int j = 1; j <= 100; ++j) {
                    const float b = 0.01f * j;
                    const float r = ref.resistance_for_brightness(b, c);
                    require(std::isfinite(r) && r >= ref.cell_min(c) && r <= ref.cell_max(c), "Out of bounds");
                    require(r <= prev + 1e-3f, "Non-monotonic resistance curve");
                    prev = r;
                }
            }
        }

        // 3. No double tolerance in Vibe::set_optical_calibration with nominal_components
        std::array<float, PERIOD> ol{}, orr{};
        Vibe v1(ol.data(), orr.data()), v2(ol.data(), orr.data());
        v1.prepare(44100.0f); v2.prepare(44100.0f);
        v1.set_nominal_components(true); v2.set_nominal_components(true);
        v1.reseed(1u); v2.reseed(9999u);
        OpticalCalibration with_tol;
        with_tol.tolerance = 0.02f;
        v1.set_optical_calibration(with_tol);
        v2.set_optical_calibration(with_tol);
        require(v1.optical_frame(0).resistance[0] == v2.optical_frame(0).resistance[0],
                "Nominal Vibe leaked seed tolerance via set_optical_calibration");

        // 4. Preserving requested tolerance when nominal mode toggles true -> false
        v1.set_nominal_components(false);
        v2.set_nominal_components(false);
        require(v1.optical_calibration().tolerance == with_tol.tolerance,
                "Disabling nominal mode lost requested custom calibration tolerance");
        require(v1.optical_frame(0).resistance[0] != v2.optical_frame(0).resistance[0],
                "Disabling nominal mode did not restore per-seed tolerance dispersion");

        // 5. Production B_REFIT calibration fingerprints & sample-rate monotonicity
        const auto prod_var = pico2vibe::make_production_optical_calibration();
        const auto prod_nom = OpticalModel::make_nominal(prod_var);
        require(pico2vibe::optical_calibration_fingerprint_u64(prod_var) ==
                    pico2vibe::kProductionOpticalFingerprintVariedU64,
                "Production B_REFIT varied fingerprint mismatch");
        require(pico2vibe::optical_calibration_fingerprint_u64(prod_nom) ==
                    pico2vibe::kProductionOpticalFingerprintNominalU64,
                "Production B_REFIT nominal fingerprint mismatch");
        for (float sr : {44100.0f, 48000.0f, 88200.0f, 96000.0f, 176400.0f, 192000.0f}) {
            OpticalModel ref;
            ref.prepare(sr);
            ref.configure(prod_var, pico2vibe::kProductionOpticalDefaultSeed);
            for (int c = 0; c < 4; ++c) {
                float prev = ref.resistance_for_brightness(0.0f, c);
                for (int j = 1; j <= 100; ++j) {
                    const float b = 0.01f * j;
                    const float r = ref.resistance_for_brightness(b, c);
                    require(std::isfinite(r) && r >= ref.cell_min(c) && r <= ref.cell_max(c), "B_REFIT out of bounds");
                    require(r <= prev + 1e-3f, "B_REFIT non-monotonic resistance curve");
                    prev = r;
                }
            }
        }

        std::cout << "optical_calibration_bounds_test passed\n";
        return EXIT_SUCCESS;
    } catch (const std::exception& e) {
        std::cerr << "optical_calibration_bounds_test failed: " << e.what() << '\n';
        return EXIT_FAILURE;
    }
}
