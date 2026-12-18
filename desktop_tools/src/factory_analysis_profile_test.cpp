#include "analysis_profiles.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

int main(int argc, char** argv) {
    try {
        using namespace pico2vibe_analysis;
        std::ofstream export_csv;
        bool do_export = false;
        if (argc == 3 && std::string(argv[1]) == "--export") {
            export_csv.open(argv[2]);
            if (!export_csv) throw std::runtime_error("Cannot open export CSV");
            export_csv << "preset_key,preset_name,voicing_index,mapped_profile_name,deepest_notch_db,side_min_db,side_max_db,mono_fold_min_db,correlation_min,broadband_hf_max_db\n";
            do_export = true;
        }

        const AnalysisProfileId expected[12] = {
            AnalysisProfileId::ClassicChorus, // factory_0: Classic Uni-Vibe
            AnalysisProfileId::ShinEiDark,    // factory_1: Shin-ei Dark
            AnalysisProfileId::DejaVibe,      // factory_2: Deja Lead
            AnalysisProfileId::VoodooWide,    // factory_3: Voodoo Wide
            AnalysisProfileId::ModernHiFi,    // factory_4: Modern Hi-Fi
            AnalysisProfileId::Vibrato,       // factory_5: Classic Vibrato
            AnalysisProfileId::DeepChorus,    // factory_6: Hendrix Deep
            AnalysisProfileId::GentleClean,   // factory_7: Gentle Clean
            AnalysisProfileId::FastRotary,    // factory_8: Rotary Fast
            AnalysisProfileId::BassAnchor,    // factory_9: Bass Anchor
            AnalysisProfileId::LoFiDrift,     // factory_10: Lamp Drift
            AnalysisProfileId::SlowSweep,     // factory_11: Psychedelic Slow
        };

        for (int i = 0; i < 12; ++i) {
            const std::string key = "factory_" + std::to_string(i);
            const auto spec = resolve_analysis_profile(key);
            if (spec.profile_id != expected[i]) {
                throw std::runtime_error("Factory preset profile mismatch at index " + std::to_string(i));
            }
            if (do_export) {
                const auto& f = pico2vibe::kFactoryPresets[i];
                export_csv << key << ",\"" << f.name << "\"," << static_cast<int>(f.voicing) << ','
                           << spec.profile_name << ',' << spec.deepest_notch_db << ','
                           << spec.side_min_db << ',' << spec.side_max_db << ','
                           << spec.mono_fold_min_db << ',' << spec.correlation_min << ','
                           << spec.broadband_hf_max_db << '\n';
            }
        }

        // Verify key factory presets match their legacy named counterparts identically
        if (resolve_analysis_profile("factory_1").profile_id != resolve_analysis_profile("shin_ei_dark").profile_id)
            throw std::runtime_error("factory_1 != shin_ei_dark");
        if (resolve_analysis_profile("factory_2").profile_id != resolve_analysis_profile("deja_vibe").profile_id)
            throw std::runtime_error("factory_2 != deja_vibe");
        if (resolve_analysis_profile("factory_3").profile_id != resolve_analysis_profile("voodoo_wide").profile_id)
            throw std::runtime_error("factory_3 != voodoo_wide");
        if (resolve_analysis_profile("factory_4").profile_id != resolve_analysis_profile("hifi").profile_id)
            throw std::runtime_error("factory_4 != hifi");
        if (resolve_analysis_profile("factory_5").profile_id != resolve_analysis_profile("vibrato").profile_id)
            throw std::runtime_error("factory_5 != vibrato");

        std::cout << "factory_analysis_profile_test passed: all 12 factory presets resolve accurately\n";
        return EXIT_SUCCESS;
    } catch (const std::exception& e) {
        std::cerr << "factory_analysis_profile_test failed: " << e.what() << '\n';
        return EXIT_FAILURE;
    }
}
