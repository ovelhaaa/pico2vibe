#include "audio_analysis.hpp"
#include "optical_calibrations.hpp"
#include "processor.hpp"
#include "reference_configs.hpp"
#include "spectral_metrics.hpp"
#include "wav_io.hpp"
#include "dsp/vibe_core.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

StereoBuffer make_sine_buffer(uint32_t sr, uint16_t channels, double freq_hz, double sec, double amp) {
    const size_t n = static_cast<size_t>(std::llround(sec * static_cast<double>(sr)));
    StereoBuffer b;
    b.sample_rate = sr;
    b.source_channels = channels;
    b.left.resize(n);
    b.right.resize(n);
    for (size_t i = 0; i < n; ++i) {
        const float v = static_cast<float>(amp * std::sin(2.0 * pico2vibe_audio::kPi * freq_hz * static_cast<double>(i) / static_cast<double>(sr)));
        b.left[i] = v;
        b.right[i] = (channels == 2) ? static_cast<float>(0.85 * v) : v;
    }
    return b;
}

void write_custom_wav(const fs::path& path,
                      const StereoBuffer& buf,
                      uint16_t format_code,
                      uint16_t bits_per_sample,
                      bool include_extra_chunks) {
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("Failed to open custom WAV for writing");
    auto u16 = [&](uint16_t v) {
        char b[2] = {static_cast<char>(v & 0xff), static_cast<char>((v >> 8) & 0xff)};
        out.write(b, 2);
    };
    auto u32 = [&](uint32_t v) {
        char b[4] = {
            static_cast<char>(v & 0xff), static_cast<char>((v >> 8) & 0xff),
            static_cast<char>((v >> 16) & 0xff), static_cast<char>((v >> 24) & 0xff)
        };
        out.write(b, 4);
    };

    const uint16_t ch = std::max<uint16_t>(1, std::min<uint16_t>(2, buf.source_channels));
    const uint16_t bytes_per_smp = bits_per_sample / 8;
    const uint16_t block_align = static_cast<uint16_t>(ch * bytes_per_smp);
    const uint32_t data_bytes = static_cast<uint32_t>(buf.left.size() * block_align);
    const uint32_t extra_bytes = include_extra_chunks ? 18u : 0u; // JUNK chunk (4+4+5+1 pad = 14) + empty overhead
    const uint32_t junk_payload = 5u; // odd length tests padding handling
    const uint32_t list_payload = 12u;
    const uint32_t extra_total = include_extra_chunks ? ((8u + junk_payload + 1u) + (8u + list_payload)) : 0u;
    (void)extra_bytes;
    const uint32_t riff_size = 4u + (8u + 16u) + extra_total + (8u + data_bytes);

    out.write("RIFF", 4);
    u32(riff_size);
    out.write("WAVE", 4);
    if (include_extra_chunks) {
        out.write("JUNK", 4);
        u32(junk_payload);
        out.write("hello\0", 6); // 5 bytes payload + 1 pad byte
        out.write("LIST", 4);
        u32(list_payload);
        out.write("INFOISFT\0\0\0\0", 12);
    }
    out.write("fmt ", 4);
    u32(16u);
    u16(format_code);
    u16(ch);
    u32(buf.sample_rate);
    u32(buf.sample_rate * block_align);
    u16(block_align);
    u16(bits_per_sample);
    out.write("data", 4);
    u32(data_bytes);

    for (size_t i = 0; i < buf.left.size(); ++i) {
        for (uint16_t c = 0; c < ch; ++c) {
            const float v = (c == 0) ? buf.left[i] : buf.right[i];
            if (format_code == 3 && bits_per_sample == 32) {
                union { float f; uint32_t u; } cvt{v};
                u32(cvt.u);
            } else if (format_code == 1 && bits_per_sample == 24) {
                const double clamped = std::max(-1.0, std::min(0.999999, static_cast<double>(v)));
                const int32_t q = static_cast<int32_t>(std::llround(clamped * 8388607.0));
                char b[3] = {
                    static_cast<char>(q & 0xff),
                    static_cast<char>((q >> 8) & 0xff),
                    static_cast<char>((q >> 16) & 0xff)
                };
                out.write(b, 3);
            } else {
                const double clamped = std::max(-1.0, std::min(0.999999, static_cast<double>(v)));
                const int16_t q = static_cast<int16_t>(std::llround(clamped * 32767.0));
                u16(static_cast<uint16_t>(q));
            }
        }
    }
    out.flush();
    if (!out) throw std::runtime_error("Failed flushing custom WAV");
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

    const fs::path tmp_dir = fs::temp_directory_path() / "pico2vibe_sr_test";
    fs::create_directories(tmp_dir);

    struct Row {
        std::string case_id;
        uint32_t input_sr;
        uint32_t decoded_sr;
        uint16_t channels;
        std::string format;
        double measured_centroid_hz;
        double lfo_cycles_per_sec;
        bool rejected_as_expected;
        bool passed;
    };
    std::vector<Row> rows;
    int failures = 0;

    // 1. Validate 1000 Hz across all 6 rates (mono/stereo, PCM16, PCM24, Float32, extra RIFF chunks)
    struct FormatCase { std::string label; uint16_t ch; uint16_t fmt; uint16_t bits; bool extra; };
    const std::vector<FormatCase> fmt_cases = {
        {"pcm16_mono", 1, 1, 16, false},
        {"pcm16_stereo", 2, 1, 16, false},
        {"pcm24_mono_riff_extra", 1, 1, 24, true},
        {"float32_stereo", 2, 3, 32, false},
    };

    for (uint32_t sr : pico2vibe_audio::kStandardSampleRatesHz) {
        for (const auto& fc : fmt_cases) {
            const StereoBuffer src = make_sine_buffer(sr, fc.ch, 1000.0, 2.0, 0.488);
            const fs::path wav_path = tmp_dir / ("sine_" + std::to_string(sr) + "_" + fc.label + ".wav");
            if (fc.fmt == 1 && fc.bits == 16 && !fc.extra && fc.ch == 2) {
                write_wav_file_pcm16(wav_path.string(), src);
            } else if (fc.fmt == 3 && fc.bits == 32 && !fc.extra && fc.ch == 2) {
                write_wav_file_float32(wav_path.string(), src);
            } else {
                write_custom_wav(wav_path, src, fc.fmt, fc.bits, fc.extra);
            }

            const StereoBuffer dec = read_wav_file(wav_path.string());
            const auto metrics = pico2vibe_audio::analyze_basic_audio(dec, nullptr, false, 32768u);
            const auto tone = pico2vibe_audio::analyze_tone_distortion(
                dec.left, dec.sample_rate, 1000.0, 0.0, pico2vibe_audio::SpectralWindow::BlackmanHarris4, 0, 32768u, 0u);

            // Process through Reference at native sample rate and verify centroid near 1000 Hz
            StereoBuffer proc_buf = dec;
            UnivibeParams p = pico2vibe_ref::make_reference_base(true, 1.0f, 0.85f, 0.58f, 0.98f, 1.0f, true);
            p.sample_rate_hz = static_cast<float>(sr);
            p.has_optical_calibration = true;
            p.optical_calibration = pico2vibe_cal::get_optical_calibration("cand_b_m5", true);
            DesktopUnivibeProcessor proc(p);
            proc.process_in_place(proc_buf.left, proc_buf.right);
            const auto wet_m = pico2vibe_audio::analyze_basic_audio(proc_buf, nullptr, false, 32768u);

            const bool ok = (dec.sample_rate == sr) &&
                            (dec.source_channels == fc.ch) &&
                            std::abs(metrics.centroid_hz - 1000.0) <= 5.0 &&
                            std::abs(wet_m.centroid_hz - 1000.0) <= 15.0 &&
                            tone.valid &&
                            (tone.thd_db < -60.0);
            if (!ok) {
                ++failures;
                std::cerr << "[FAIL] SR sine test " << sr << " " << fc.label
                          << " dec_sr=" << dec.sample_rate << " centroid=" << metrics.centroid_hz
                          << " wet_centroid=" << wet_m.centroid_hz << '\n';
            }
            rows.push_back({"sine_1khz_" + fc.label, sr, dec.sample_rate, dec.source_channels, fc.label,
                            metrics.centroid_hz, 0.0, false, ok});
        }
    }

    // 2. Verify 1.0 Hz optical modulation completes 4 cycles in 4.0 s across every supported sample rate
    for (uint32_t sr : pico2vibe_audio::kStandardSampleRatesHz) {
        std::array<float, PERIOD> ol{}, orr{};
        Vibe v(ol.data(), orr.data());
        v.prepare(static_cast<float>(sr));
        v.set_voicing(VibeVoicing::ClassicChorus);
        v.set_nominal_components(true);
        v.set_processing_variant(ProcessingVariant::Reference);
        v.set_optical_calibration(pico2vibe_cal::get_optical_calibration("cand_b_m5", true));
        v.set_param(VibeParamId::LfoRateHz, 1.0f);
        v.set_param(VibeParamId::Depth, 0.85f);
        v.set_param(VibeParamId::SweepMin, 0.58f);
        v.set_param(VibeParamId::SweepMax, 0.98f);
        v.snap_smoothed_params();

        std::array<float, PERIOD> zero{};
        const double measure_sec = 4.0;
        const size_t total = static_cast<size_t>(std::llround(measure_sec * static_cast<double>(sr)));
        double prev_ph = static_cast<double>(v.optical_frame(0).phase);
        int wraps = 0;
        for (size_t i = 0; i < total; ++i) {
            v.out(zero.data(), zero.data(), 1);
            const double ph = static_cast<double>(v.optical_frame(0).phase);
            if (ph < prev_ph) ++wraps;
            prev_ph = ph;
        }
        const double unwrapped = static_cast<double>(wraps) + prev_ph;
        const double meas_hz = unwrapped / measure_sec;
        const bool ok = std::abs(meas_hz - 1.0) <= 0.01;
        if (!ok) {
            ++failures;
            std::cerr << "[FAIL] 1 Hz optical rate at sr=" << sr << " measured " << meas_hz << " Hz\n";
        }
        rows.push_back({"lfo_1hz_rate", sr, sr, 2, "optical_phase", 1000.0, meas_hz, false, ok});
    }

    // 3. Reject unsupported sample rates cleanly
    for (uint32_t bad_sr : {0u, 4000u, 1000000u}) {
        StereoBuffer b;
        b.sample_rate = bad_sr;
        b.source_channels = 1;
        b.left.assign(256, 0.1f);
        b.right.assign(256, 0.1f);
        std::string reason;
        const bool valid = pico2vibe_audio::validate_stereo_buffer(b, reason);
        bool ctor_threw = false;
        try {
            UnivibeParams p;
            p.sample_rate_hz = static_cast<float>(bad_sr);
            DesktopUnivibeProcessor proc(p);
        } catch (const std::exception&) {
            ctor_threw = true;
        }
        const bool ok = (!valid && ctor_threw);
        if (!ok) {
            ++failures;
            std::cerr << "[FAIL] Bad sample rate not rejected: " << bad_sr << '\n';
        }
        rows.push_back({"reject_bad_sr", bad_sr, 0u, 1, "validation", 0.0, 0.0, ok, ok});
    }

    if (!export_csv.empty()) {
        pico2vibe_cal::detail::ensure_parent_dir(export_csv);
        std::ofstream csv(export_csv);
        if (!csv) return 3;
        csv << std::setprecision(8);
        csv << "case_id,input_sr_hz,decoded_sr_hz,channels,format,measured_centroid_hz,lfo_cycles_per_sec,rejected_as_expected,passed\n";
        for (const auto& r : rows) {
            csv << r.case_id << ',' << r.input_sr << ',' << r.decoded_sr << ',' << r.channels << ','
                << r.format << ',' << r.measured_centroid_hz << ',' << r.lfo_cycles_per_sec << ','
                << (r.rejected_as_expected ? 1 : 0) << ',' << (r.passed ? 1 : 0) << '\n';
        }
    }

    std::error_code ec;
    fs::remove_all(tmp_dir, ec);

    if (failures > 0) {
        std::cerr << "audio_analysis_sample_rate_test FAILED (" << failures << " failures)\n";
        return 1;
    }
    std::cout << "[PASS] audio_analysis_sample_rate_test (" << rows.size() << " checks)\n";
    return 0;
}
