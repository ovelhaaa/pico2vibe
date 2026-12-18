#include "optical_calibrations.hpp"
#include "processor.hpp"
#include "reference_configs.hpp"
#include "spectral_metrics.hpp"
#include "dsp/vibe_core.hpp"

#include <array>
#include <cmath>
#include <iostream>
#include <vector>

namespace {

constexpr double kPiD = 3.14159265358979323846;

}  // namespace

int main() {
    using namespace pico2vibe_audio;
    int failures = 0;
    constexpr uint32_t kSr = 44100u;
    constexpr size_t kN = 524288u; // df = 44100 / 524288 = 0.084 Hz (cleanly separates 1 Hz sidebands with BlackmanHarris4)

    // 1. Pure 440 Hz sine
    {
        std::vector<float> x(kN);
        for (size_t i = 0; i < kN; ++i) {
            x[i] = static_cast<float>(0.5 * std::sin(2.0 * kPiD * 440.0 * static_cast<double>(i) / kSr));
        }
        const auto m = analyze_tone_distortion(x, kSr, 440.0, 0.0, SpectralWindow::BlackmanHarris4, 0, kN, 0u);
        if (!m.valid || std::abs(m.fundamental_amp - 0.5) > 0.01 || m.thd_db > -95.0 || m.thd_n_db > -90.0) {
            std::cerr << "[FAIL] Pure sine THD/amp mismatch: amp=" << m.fundamental_amp
                      << " thd=" << m.thd_db << " thdn=" << m.thd_n_db << '\n';
            ++failures;
        }
    }

    // 2. Known polynomial nonlinearity: y = x + a2*x^2 + a3*x^3 with x = A sin(w0 t), A = 0.5
    {
        const double A = 0.5, a2 = 0.04, a3 = 0.08;
        // Trig identities:
        // H1 = A + 0.75 * a3 * A^3 = 0.5075
        // H2 = 0.5 * a2 * A^2 = 0.005 -> -40.13 dBc
        // H3 = 0.25 * a3 * A^3 = 0.0025 -> -46.15 dBc
        const double h1_th = A + 0.75 * a3 * A * A * A;
        const double h2_dbc_th = 20.0 * std::log10((0.5 * a2 * A * A) / h1_th);
        const double h3_dbc_th = 20.0 * std::log10((0.25 * a3 * A * A * A) / h1_th);
        const double thd_th = 10.0 * std::log10(std::pow(10.0, h2_dbc_th / 10.0) + std::pow(10.0, h3_dbc_th / 10.0));

        std::vector<float> y(kN);
        for (size_t i = 0; i < kN; ++i) {
            const double x = A * std::sin(2.0 * kPiD * 440.0 * static_cast<double>(i) / kSr);
            y[i] = static_cast<float>(x + a2 * x * x + a3 * x * x * x);
        }
        const auto m = analyze_tone_distortion(y, kSr, 440.0, 0.0, SpectralWindow::BlackmanHarris4, 0, kN, 0u);
        if (!m.valid ||
            std::abs(m.harmonics_dbc[0] - h2_dbc_th) > 0.3 ||
            std::abs(m.harmonics_dbc[1] - h3_dbc_th) > 0.3 ||
            std::abs(m.thd_db - thd_th) > 0.3) {
            std::cerr << "[FAIL] Polynomial THD mismatch: H2=" << m.harmonics_dbc[0] << " (exp " << h2_dbc_th
                      << "), H3=" << m.harmonics_dbc[1] << " (exp " << h3_dbc_th
                      << "), THD=" << m.thd_db << " (exp " << thd_th << ")\n";
            ++failures;
        }
    }

    // 3. Known AM sine: (1 + 0.4 * cos(2*pi*1*t)) * 0.5*sin(2*pi*440*t) -> sidebands -10.97 dBc, THD < -90 dB
    {
        const double m_am = 0.4;
        const double exp_sb_db = 10.0 * std::log10(0.5 * m_am * m_am); // 2 * (m/2)^2 = m^2/2 = 0.08 -> -10.969 dB
        std::vector<float> y(kN);
        for (size_t i = 0; i < kN; ++i) {
            const double t = static_cast<double>(i) / kSr;
            y[i] = static_cast<float>(0.5 * (1.0 + m_am * std::cos(2.0 * kPiD * 1.0 * t)) * std::sin(2.0 * kPiD * 440.0 * t));
        }
        const auto m = analyze_tone_distortion(y, kSr, 440.0, 1.0, SpectralWindow::BlackmanHarris4, 8, kN, 0u);
        if (!m.valid || !m.sidebands_resolved || m.thd_db > -90.0 ||
            std::abs(m.sideband_db - exp_sb_db) > 0.25) {
            std::cerr << "[FAIL] AM sideband separation failed: sb=" << m.sideband_db
                      << " (exp " << exp_sb_db << "), thd=" << m.thd_db << '\n';
            ++failures;
        }
    }

    // 4. Known FM sine: 0.5 * sin(2*pi*440*t + beta*sin(2*pi*1*t)) -> Bessel sidebands captured, THD < -85 dB
    {
        const double beta = 0.6;
        std::vector<float> y(kN);
        for (size_t i = 0; i < kN; ++i) {
            const double t = static_cast<double>(i) / kSr;
            y[i] = static_cast<float>(0.5 * std::sin(2.0 * kPiD * 440.0 * t + beta * std::sin(2.0 * kPiD * 1.0 * t)));
        }
        const auto m = analyze_tone_distortion(y, kSr, 440.0, 1.0, SpectralWindow::BlackmanHarris4, 8, kN, 0u);
        if (!m.valid || !m.sidebands_resolved || m.sideband_db < -15.0 || m.thd_db > -85.0) {
            std::cerr << "[FAIL] FM sideband separation failed: sb=" << m.sideband_db
                      << " thd=" << m.thd_db << " resid=" << m.residual_unclassified_db << '\n';
            ++failures;
        }
    }

    // 5. Known two-tone IMD test (600 + 700 Hz through polynomial cubic nonlinearity y = x + 0.08*x^3)
    {
        std::vector<float> y(65536);
        for (size_t i = 0; i < y.size(); ++i) {
            const double t = static_cast<double>(i) / kSr;
            const double x = 0.25 * (std::sin(2.0 * kPiD * 600.0 * t) + std::sin(2.0 * kPiD * 700.0 * t));
            y[i] = static_cast<float>(x + 0.08 * x * x * x);
        }
        const auto im = analyze_twotone_imd(y, kSr, 600.0, 700.0, 0.0, SpectralWindow::BlackmanHarris4, 0, 65536u, 0u);
        if (!im.valid || im.imd_db < -60.0 || im.imd_db > -25.0) {
            std::cerr << "[FAIL] Two-tone IMD measurement out of expected range: imd_db=" << im.imd_db << '\n';
            ++failures;
        }
    }

    // 6. Silence handles gracefully without NaN
    {
        std::vector<float> z(4096, 0.0f);
        const auto m = analyze_tone_distortion(z, kSr, 440.0);
        if (m.valid || !std::isfinite(m.thd_db) || !std::isfinite(m.fundamental_amp)) {
            std::cerr << "[FAIL] Silence handling invalid/NaN\n";
            ++failures;
        }
    }

    // 7. Moving 1 Hz Reference vs Studio separates modulation sidebands from nonlinear harmonics
    {
        const size_t total = kN + 44100u;
        std::vector<float> in(total);
        for (size_t i = 0; i < total; ++i) {
            in[i] = static_cast<float>(0.25 * std::sin(2.0 * kPiD * 440.0 * static_cast<double>(i) / kSr));
        }
        UnivibeParams pref = pico2vibe_ref::make_reference_base(true, 1.0f, 0.85f, 0.58f, 0.98f, 1.0f, true);
        pref.sample_rate_hz = static_cast<float>(kSr);
        pref.has_optical_calibration = true;
        pref.optical_calibration = pico2vibe_cal::get_optical_calibration("cand_b_m5", true);
        std::vector<float> refl = in, refr = in;
        DesktopUnivibeProcessor proc_ref(pref);
        proc_ref.process_in_place(refl, refr);
        const auto mref = analyze_tone_distortion(refl, kSr, 440.0, 1.0, SpectralWindow::BlackmanHarris4, 10, kN, 44100u);

        UnivibeParams pstu;
        pstu.preset = UnivibeParams::Preset::classic_chorus;
        pstu.quality_mode = UnivibeParams::QualityMode::high;
        pstu.output_conditioning = true;
        pstu.sample_rate_hz = static_cast<float>(kSr);
        pstu.rate_hz = 1.0f;
        std::vector<float> stul = in, stur = in;
        DesktopUnivibeProcessor proc_stu(pstu);
        proc_stu.process_in_place(stul, stur);
        const auto mstu = analyze_tone_distortion(stul, kSr, 440.0, 1.0, SpectralWindow::BlackmanHarris4, 10, kN, 44100u);

        if (!mref.valid || !mstu.valid || mref.thd_db > -80.0 || mref.sideband_db < -30.0 || mstu.thd_db <= mref.thd_db + 20.0) {
            std::cerr << "[FAIL] Moving Ref vs Studio separation check failed: ref(thd=" << mref.thd_db
                      << ", sb=" << mref.sideband_db << ") stu(thd=" << mstu.thd_db
                      << ", sb=" << mstu.sideband_db << ")\n";
            ++failures;
        }
    }

    if (failures > 0) {
        std::cerr << "spectral_measurement_validation_test FAILED (" << failures << " failures)\n";
        return 1;
    }
    std::cout << "[PASS] spectral_measurement_validation_test (sine, poly, AM, FM, IMD, silence, moving Ref vs Studio)\n";
    return 0;
}
