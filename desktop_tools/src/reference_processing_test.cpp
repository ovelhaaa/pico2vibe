#include "dsp/vibe_core.hpp"
#include "processor.hpp"

#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {

void require(bool cond, const char* msg) {
    if (!cond) throw std::runtime_error(msg);
}

}  // namespace

int main() {
    try {
        // 1. Nominal Reference mono-in determinism & exact L/R parity even with nonzero width/drift
        std::array<float, PERIOD> in_l{}, in_r{}, out_l{}, out_r{};
        Vibe ref_a(out_l.data(), out_r.data());
        ref_a.prepare(48000.0f);
        ref_a.set_processing_variant(ProcessingVariant::Reference);
        ref_a.set_nominal_components(true);
        ref_a.set_param(VibeParamId::StereoWidth, 1.25f);
        ref_a.set_param(VibeParamId::DriftAmount, 0.05f);
        ref_a.set_param(VibeParamId::Feedback, 0.60f);  // Must be ignored (no global feedback in Reference)
        ref_a.set_param(VibeParamId::NoiseAmount, 1.0f); // Must be ignored (no added hiss in Reference)
        ref_a.set_param(VibeParamId::Mix, 0.50f);
        ref_a.set_param(VibeParamId::Depth, 0.85f);
        ref_a.set_param(VibeParamId::LfoRateHz, 1.2f);
        ref_a.reseed(77u);
        ref_a.snap_smoothed_params();

        double max_lr_diff = 0.0;
        for (int blk = 0; blk < 1500; ++blk) {
            for (int i = 0; i < PERIOD; ++i) {
                const float x = 0.25f * std::sin(0.05f * (blk * PERIOD + i));
                in_l[i] = x;
                in_r[i] = x;
            }
            ref_a.out(in_l.data(), in_r.data(), PERIOD);
            const auto fl = ref_a.optical_frame(0);
            const auto fr = ref_a.optical_frame(1);
            require(fl.brightness == fr.brightness && fl.phase == fr.phase,
                    "Reference variant must share single lamp state");
            for (int c = 0; c < 4; ++c) {
                require(fl.resistance[c] == fr.resistance[c], "Reference cells diverged between L/R");
            }
            for (int i = 0; i < PERIOD; ++i) {
                require(std::isfinite(out_l[i]) && std::isfinite(out_r[i]), "Non-finite Reference output");
                require(std::abs(out_l[i]) <= 8.0f && std::abs(out_r[i]) <= 8.0f, "Unbounded Reference output");
                max_lr_diff = std::max(max_lr_diff, std::abs(static_cast<double>(out_l[i] - out_r[i])));
            }
        }
        require(max_lr_diff < 1e-6, "Nominal Reference mono input did not produce bit-identical L/R");

        // 2. Determinism across repeated runs
        Vibe ref_b(out_l.data(), out_r.data());
        ref_b.prepare(48000.0f);
        ref_b.set_processing_variant(ProcessingVariant::Reference);
        ref_b.set_nominal_components(true);
        ref_b.set_param(VibeParamId::StereoWidth, 0.0f);
        ref_b.set_param(VibeParamId::DriftAmount, 0.0f);
        ref_b.set_param(VibeParamId::Feedback, 0.0f);
        ref_b.set_param(VibeParamId::NoiseAmount, 0.0f);
        ref_b.set_param(VibeParamId::Mix, 0.50f);
        ref_b.set_param(VibeParamId::Depth, 0.85f);
        ref_b.set_param(VibeParamId::LfoRateHz, 1.2f);
        ref_b.reseed(77u);
        ref_b.snap_smoothed_params();
        std::vector<float> run_a(1024), run_b(1024);
        for (int blk = 0; blk < 32; ++blk) {
            for (int i = 0; i < PERIOD; ++i) in_l[i] = in_r[i] = (blk == 0 && i == 0) ? 0.5f : 0.0f;
            ref_a.reseed(77u);
            ref_b.reseed(77u);
            break;
        }
        // Fresh identical 512-sample captures from ref_a vs ref_b after identical reseed(77u)
        ref_a.prepare(48000.0f); ref_a.set_processing_variant(ProcessingVariant::Reference); ref_a.set_nominal_components(true); ref_a.reseed(77u);
        ref_b.prepare(48000.0f); ref_b.set_processing_variant(ProcessingVariant::Reference); ref_b.set_nominal_components(true); ref_b.reseed(77u);
        for (int blk = 0; blk < 16; ++blk) {
            for (int i = 0; i < PERIOD; ++i) in_l[i] = in_r[i] = 0.2f * std::sin(0.1f * (blk * PERIOD + i));
            ref_a.out(in_l.data(), in_r.data(), PERIOD);
            for (int i = 0; i < PERIOD; ++i) run_a[blk * PERIOD + i] = out_l[i];
            ref_b.out(in_l.data(), in_r.data(), PERIOD);
            for (int i = 0; i < PERIOD; ++i) run_b[blk * PERIOD + i] = out_l[i];
        }
        for (size_t i = 0; i < run_a.size(); ++i) {
            require(run_a[i] == run_b[i], "Reference determinism failed");
        }

        // 3. Feedback isolation: feedback=0 vs feedback=0.65 must be identical in Reference
        UnivibeParams p_fb0;
        p_fb0.reference_variant = true;
        p_fb0.nominal_components = true;
        p_fb0.feedback = 0.0f;
        p_fb0.mix = 0.5f;
        UnivibeParams p_fb65 = p_fb0;
        p_fb65.feedback = 0.65f;
        std::vector<float> buf0(2048, 0.0f), buf0_r(2048, 0.0f), buf65(2048, 0.0f), buf65_r(2048, 0.0f);
        for (size_t i = 0; i < buf0.size(); ++i) {
            buf0[i] = buf0_r[i] = buf65[i] = buf65_r[i] = 0.3f * std::sin(0.07f * i);
        }
        DesktopUnivibeProcessor proc0(p_fb0), proc65(p_fb65);
        proc0.process_in_place(buf0, buf0_r);
        proc65.process_in_place(buf65, buf65_r);
        for (size_t i = 0; i < buf0.size(); ++i) {
            require(buf0[i] == buf65[i], "Reference leaked global feedback into output");
        }

        // 4. Raw Reference vs safety-conditioned Reference separation (loud impulse triggers conditioner soft clip, leaves raw unclipped)
        UnivibeParams p_raw = p_fb0;
        p_raw.output_conditioning = false;
        UnivibeParams p_cond = p_fb0;
        p_cond.output_conditioning = true;
        std::vector<float> raw_l(1024, 0.0f), raw_r(1024, 0.0f), cond_l(1024, 0.0f), cond_r(1024, 0.0f);
        for (size_t i = 0; i < raw_l.size(); ++i) {
            const float x = 1.4f * std::sin(0.08f * i);
            raw_l[i] = raw_r[i] = cond_l[i] = cond_r[i] = x;
        }
        DesktopUnivibeProcessor proc_raw(p_raw), proc_cond(p_cond);
        proc_raw.process_in_place(raw_l, raw_r);
        proc_cond.process_in_place(cond_l, cond_r);
        double max_raw = 0.0, max_cond = 0.0;
        for (size_t i = 0; i < raw_l.size(); ++i) {
            require(std::isfinite(raw_l[i]) && std::isfinite(cond_l[i]), "Non-finite output");
            max_raw = std::max(max_raw, std::abs(static_cast<double>(raw_l[i])));
            max_cond = std::max(max_cond, std::abs(static_cast<double>(cond_l[i])));
        }
        require(max_raw > 1.0 && max_cond < max_raw, "Output conditioner separation not observed on hot signal");

        std::cout << "reference_processing_test passed\n";
        return EXIT_SUCCESS;
    } catch (const std::exception& e) {
        std::cerr << "reference_processing_test failed: " << e.what() << '\n';
        return EXIT_FAILURE;
    }
}
