#include "audio_analysis.hpp"
#include "optical_calibrations.hpp"
#include "wav_io.hpp"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

StereoBuffer make_test_tone(size_t n, uint32_t sr, double amp, double freq_hz, double dc = 0.0) {
    StereoBuffer b;
    b.sample_rate = sr;
    b.source_channels = 2;
    b.left.resize(n);
    b.right.resize(n);
    for (size_t i = 0; i < n; ++i) {
        const float v = static_cast<float>(dc + amp * std::cos(2.0 * pico2vibe_audio::kPi * freq_hz * static_cast<double>(i) / static_cast<double>(sr)));
        b.left[i] = v;
        b.right[i] = v;
    }
    return b;
}

bool all_finite(const pico2vibe_audio::BasicAudioMetrics& m) {
    return std::isfinite(m.rms) && std::isfinite(m.peak) && std::isfinite(m.crest_db) &&
           std::isfinite(m.dc_offset) && std::isfinite(m.centroid_hz) &&
           std::isfinite(m.low_db) && std::isfinite(m.mid_db) && std::isfinite(m.high_db) &&
           std::isfinite(m.stereo_corr) && std::isfinite(m.mono_fold_db) &&
           std::isfinite(m.am_depth) && std::isfinite(m.diff_raw_db) &&
           std::isfinite(m.diff_matched_db) && std::isfinite(m.match_gain);
}

}  // namespace

int main(int argc, char** argv) {
    fs::path export_csv;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--export-csv" && i + 1 < argc) {
            export_csv = argv[++i];
        } else {
            std::cerr << "Unknown arg: " << argv[i] << '\n';
            return 2;
        }
    }

    const std::vector<size_t> lengths = {
        0, 1, 2, 7, 31, 32, 63, 127, 255, 511,
        512, 513, 1000, 1023, 1024, 1025, 1200,
        2047, 2048, 2049, 4095, 4096, 4097,
        16383, 16384, 16385, 32767, 32768, 32769,
        44100, 48000, 96000
    };

    struct Row {
        std::string case_name;
        size_t sample_count;
        size_t window_samples;
        size_t fft_size;
        double rms;
        double centroid_hz;
        bool rejected;
        bool passed;
    };
    std::vector<Row> rows;
    int failures = 0;

    // 1. All 32 exact lengths
    for (size_t n : lengths) {
        StereoBuffer b = make_test_tone(n, 44100u, 0.5, 1000.0);
        if (n == 0) {
            std::string reason;
            const bool valid = pico2vibe_audio::validate_stereo_buffer(b, reason);
            bool threw = false;
            try {
                (void)pico2vibe_audio::analyze_basic_audio(b);
            } catch (const std::exception&) {
                threw = true;
            }
            const bool ok = (!valid && threw);
            if (!ok) {
                ++failures;
                std::cerr << "[FAIL] Length 0 was not cleanly rejected\n";
            }
            rows.push_back({"length_sweep", n, 0, 0, 0.0, 0.0, ok, ok});
            continue;
        }
        const auto m = pico2vibe_audio::analyze_basic_audio(b, &b);
        bool ok = all_finite(m) && (m.sample_count == n) && (m.window_samples <= n) &&
                  (n < 2 ? !m.spectral_valid : (m.fft_size >= m.window_samples));
        if (n >= 1000) {
            ok = ok && std::abs(m.centroid_hz - 1000.0) <= 25.0 && std::abs(m.rms - (0.5 / std::sqrt(2.0))) <= 0.015;
        } else if (n == 1) {
            ok = ok && std::abs(m.rms - 0.5) <= 1e-5;
        }
        if (!ok) {
            ++failures;
            std::cerr << "[FAIL] Length " << n << " centroid=" << m.centroid_hz << " rms=" << m.rms << '\n';
        }
        rows.push_back({"length_sweep", n, m.window_samples, m.fft_size, m.rms, m.centroid_hz, false, ok});
    }

    // 2. Amplitude normalization invariance on zero-padded 1200 vs 2048 vs 4096
    {
        const auto m1200 = pico2vibe_audio::analyze_basic_audio(make_test_tone(1200, 44100u, 0.5, 1000.0));
        const auto m4096 = pico2vibe_audio::analyze_basic_audio(make_test_tone(4096, 44100u, 0.5, 1000.0));
        const bool ok = std::abs(m1200.rms - m4096.rms) < 0.01 &&
                        std::abs(m1200.mid_db - m4096.mid_db) < 0.05 &&
                        std::abs(m1200.centroid_hz - 1000.0) < 5.0;
        if (!ok) {
            ++failures;
            std::cerr << "[FAIL] Zero-padded normalization mismatch: 1200 mid_db=" << m1200.mid_db
                      << " vs 4096 mid_db=" << m4096.mid_db << '\n';
        }
        rows.push_back({"zero_pad_norm_1200_vs_4096", 1200, m1200.window_samples, m1200.fft_size, m1200.rms, m1200.centroid_hz, false, ok});
    }

    // 3. Edge signal classes: silence, very low amp, DC, full-scale, short impulse
    struct SignalEdge { std::string name; StereoBuffer buf; };
    std::vector<SignalEdge> edges;
    edges.push_back({"silence_4096", make_test_tone(4096, 44100u, 0.0, 440.0, 0.0)});
    edges.push_back({"very_low_amp_1e-6", make_test_tone(4096, 44100u, 1e-6, 1000.0, 0.0)});
    edges.push_back({"dc_only_0.5", make_test_tone(4096, 44100u, 0.0, 440.0, 0.5)});
    edges.push_back({"full_scale_1.0", make_test_tone(4096, 44100u, 1.0, 1000.0, 0.0)});
    {
        StereoBuffer imp = make_test_tone(17, 44100u, 0.0, 0.0, 0.0);
        imp.left[0] = 1.0f;
        imp.right[0] = 1.0f;
        edges.push_back({"short_impulse_17", imp});
    }
    for (const auto& e : edges) {
        const auto m = pico2vibe_audio::analyze_basic_audio(e.buf, &e.buf);
        const bool ok = all_finite(m);
        if (!ok) {
            ++failures;
            std::cerr << "[FAIL] Edge signal non-finite: " << e.name << '\n';
        }
        rows.push_back({e.name, e.buf.left.size(), m.window_samples, m.fft_size, m.rms, m.centroid_hz, false, ok});
    }

    // 4. Stereo channel length mismatch rejection
    {
        StereoBuffer bad = make_test_tone(512, 44100u, 0.25, 440.0);
        bad.right.pop_back();
        std::string reason;
        const bool valid = pico2vibe_audio::validate_stereo_buffer(bad, reason);
        bool threw = false;
        try {
            (void)pico2vibe_audio::analyze_basic_audio(bad);
        } catch (const std::exception&) {
            threw = true;
        }
        const bool ok = (!valid && threw);
        if (!ok) {
            ++failures;
            std::cerr << "[FAIL] Stereo channel mismatch not rejected\n";
        }
        rows.push_back({"stereo_length_mismatch", 512, 0, 0, 0.0, 0.0, ok, ok});
    }

    // 5. Truncated / malformed WAV rejection
    const fs::path tmp_dir = fs::temp_directory_path() / "pico2vibe_bounds_test";
    fs::create_directories(tmp_dir);
    for (const char* kind : {"truncated_header", "bad_magic", "truncated_data_chunk"}) {
        const fs::path p = tmp_dir / (std::string(kind) + ".wav");
        {
            std::ofstream f(p, std::ios::binary);
            if (std::string(kind) == "truncated_header") {
                f.write("RIFF\x10\0\0\0WAVE", 12);
            } else if (std::string(kind) == "bad_magic") {
                const std::string garbage(64, 'X');
                f.write(garbage.data(), static_cast<std::streamsize>(garbage.size()));
            } else {
                // Valid 44-byte header claiming 1000 bytes of data with only 8 bytes present
                const uint8_t hdr[52] = {
                    'R','I','F','F', 44,4,0,0, 'W','A','V','E',
                    'f','m','t',' ', 16,0,0,0, 1,0, 1,0, 0x44,0xAC,0,0, 0x88,0x58,1,0, 2,0, 16,0,
                    'd','a','t','a', 0xE8,3,0,0, 0,0,0,0,0,0,0,0
                };
                f.write(reinterpret_cast<const char*>(hdr), 52);
            }
        }
        bool threw = false;
        try {
            (void)read_wav_file(p.string());
        } catch (const std::exception&) {
            threw = true;
        }
        if (!threw) {
            ++failures;
            std::cerr << "[FAIL] Malformed WAV not rejected: " << kind << '\n';
        }
        rows.push_back({kind, 0, 0, 0, 0.0, 0.0, threw, threw});
    }
    std::error_code ec;
    fs::remove_all(tmp_dir, ec);

    if (!export_csv.empty()) {
        pico2vibe_cal::detail::ensure_parent_dir(export_csv);
        std::ofstream csv(export_csv);
        if (!csv) return 3;
        csv << std::setprecision(8);
        csv << "case_name,sample_count,window_samples,fft_size,rms,centroid_hz,rejected,passed\n";
        for (const auto& r : rows) {
            csv << r.case_name << ',' << r.sample_count << ',' << r.window_samples << ',' << r.fft_size << ','
                << r.rms << ',' << r.centroid_hz << ',' << (r.rejected ? 1 : 0) << ',' << (r.passed ? 1 : 0) << '\n';
        }
    }

    if (failures > 0) {
        std::cerr << "audio_analysis_bounds_test FAILED (" << failures << " failures)\n";
        return 1;
    }
    std::cout << "[PASS] audio_analysis_bounds_test (" << rows.size() << " checks across 32 lengths + edge/malformed cases)\n";
    return 0;
}
