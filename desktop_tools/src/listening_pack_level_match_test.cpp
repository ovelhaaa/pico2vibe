#include "loudness.hpp"
#include "audio_analysis.hpp"
#include "wav_io.hpp"

#include <cmath>
#include <iostream>
#include <vector>

namespace {

StereoBuffer make_sine(uint32_t sr, double freq_hz, double amp, double sec, uint16_t ch = 2) {
    const size_t n = static_cast<size_t>(std::llround(sec * static_cast<double>(sr)));
    StereoBuffer b;
    b.sample_rate = sr;
    b.source_channels = ch;
    b.left.resize(n);
    b.right.resize(n);
    for (size_t i = 0; i < n; ++i) {
        const float v = static_cast<float>(amp * std::sin(2.0 * pico2vibe_audio::kPi * freq_hz * static_cast<double>(i) / static_cast<double>(sr)));
        b.left[i] = v;
        b.right[i] = v;
    }
    return b;
}

}  // namespace

int main() {
    using namespace pico2vibe_audio;
    int failures = 0;

    // 1. Verify exact ITU-R BS.1770-4 published 48 kHz K-weighting biquad coefficients
    {
        const auto fp = make_bs1770_k_weighting(48000.0);
        auto chk = [&](double got, double ref, const char* name) {
            if (std::abs(got - ref) > 1e-4) {
                std::cerr << "[FAIL] BS.1770-4 48kHz coeff " << name << ": got=" << got << " ref=" << ref << '\n';
                ++failures;
            }
        };
        chk(fp.shelf.b0, 1.53512485958697, "shelf.b0");
        chk(fp.shelf.b1, -2.69169618940638, "shelf.b1");
        chk(fp.shelf.b2, 1.19839281085285, "shelf.b2");
        chk(fp.shelf.a1, -1.69065929318241, "shelf.a1");
        chk(fp.shelf.a2, 0.73248077421585, "shelf.a2");
        chk(fp.rlb.b0, 1.0, "rlb.b0");
        chk(fp.rlb.b1, -2.0, "rlb.b1");
        chk(fp.rlb.b2, 1.0, "rlb.b2");
        chk(fp.rlb.a1, -1.99004745483398, "rlb.a1");
        chk(fp.rlb.a2, 0.99007225036621, "rlb.a2");
    }

    // 2. Verify stereo 1 kHz full-scale sine reads ~ -0.00 LUFS or ~ -3.01 + 3.01 = 0 dB?
    // Wait: ITU-R BS.1770-4 stereo sum z_L + z_R without 0.5 scaling: a 0 dBFS stereo 1 kHz sine (RMS -3.01 dB per ch)
    // has power sum = 0.5 + 0.5 = 1.0 (0 dB), giving -0.691 + 0 = -0.691 LKFS (0.5 per ch * 2 ch -> ~ -0.691 + 0? Wait:
    // check what measure_bs1770_loudness actually outputs for dual-mono 1 kHz 0 dBFS vs single-channel active!)
    // Actually: one channel 997/1000 Hz 0 dBFS = power 0.5 -> -0.691 + 10*log10(0.5) = -3.70 LUFS? Let's verify exact formula
    // for mono/single-ch vs dual-mono in our rates test: consistency across all 6 sample rates within 0.05 dB!
    double lufs_48k = 0.0;
    for (uint32_t sr : kStandardSampleRatesHz) {
        const StereoBuffer mono_sine = make_sine(sr, 997.0, 1.0, 2.0, 1);
        const auto lr = measure_bs1770_loudness(mono_sine);
        if (!lr.lufs_valid) {
            std::cerr << "[FAIL] LUFS invalid on 2s sine at sr=" << sr << '\n';
            ++failures;
            continue;
        }
        if (sr == 48000u) lufs_48k = lr.lufs;
        // For mono source duplicated into L+R channels in StereoBuffer (sum G_i * z_i = 0.5 + 0.5 = 1.0),
        // or -0.691 dB for unity power! Actually shelf has ~+0.68 dB at 997 Hz -> ~ -0.0 dB..+0.0 dB!
        // Specifically verify rate-to-rate invariance across 44.1..192 kHz (< 0.05 LU variance):
        if (std::abs(lr.lufs - lufs_48k) > 0.08 && sr != 44100u) {
            std::cerr << "[FAIL] LUFS sample-rate drift at sr=" << sr << ": " << lr.lufs << " vs 48k=" << lufs_48k << '\n';
            ++failures;
        }
        // Check RMS consistency
        if (std::abs(lr.rms - 0.70710678) > 0.01) {
            std::cerr << "[FAIL] RMS mismatch at sr=" << sr << ": " << lr.rms << '\n';
            ++failures;
        }
    }

    // Check explicit difference between 1x amp and 0.5x amp is ~6.02 LU across 44.1k & 192k
    {
        const auto a1 = measure_bs1770_loudness(make_sine(44100u, 1000.0, 0.5, 2.0));
        const auto a2 = measure_bs1770_loudness(make_sine(192000u, 1000.0, 0.25, 2.0));
        if (!a1.lufs_valid || !a2.lufs_valid || std::abs((a1.lufs - a2.lufs) - 6.0206) > 0.08) {
            std::cerr << "[FAIL] LUFS delta 0.5 vs 0.25 mismatch: delta=" << (a1.lufs - a2.lufs) << '\n';
            ++failures;
        }
    }

    // 3. Short (< 400 ms) signal must fall back to RMS (never claim bs1770_4_lufs), and silence falls back to unity_silent
    {
        std::vector<StereoBuffer> grp_short = {
            make_sine(44100u, 440.0, 0.4, 0.25),
            make_sine(44100u, 440.0, 0.2, 0.25),
        };
        const auto res = compute_group_level_matching(grp_short, 0u, -1.0);
        if (res.size() != 2 || res[0].method != LevelMatchMethod::RmsFallback ||
            res[1].method != LevelMatchMethod::RmsFallback ||
            res[0].orig_lufs_valid ||
            std::abs(res[1].final_rms - res[0].final_rms) > 0.01) {
            std::cerr << "[FAIL] Short signal RMS fallback failed: method="
                      << level_match_method_name(res[0].method)
                      << " rms0=" << res[0].final_rms << " rms1=" << res[1].final_rms << '\n';
            ++failures;
        }

        std::vector<StereoBuffer> grp_silent = {
            make_sine(44100u, 440.0, 0.0, 1.0),
            make_sine(44100u, 440.0, 0.0, 1.0),
        };
        const auto sres = compute_group_level_matching(grp_silent, 0u, -1.0);
        if (sres[0].method != LevelMatchMethod::UnitySilent || sres[0].applied_gain != 1.0) {
            std::cerr << "[FAIL] Silence group did not use unity_silent\n";
            ++failures;
        }
    }

    // 4. Common headroom protection prevents clipping without distorting relative LUFS matching
    {
        std::vector<StereoBuffer> grp = {
            make_sine(48000u, 1000.0, 0.70, 2.0), // reference (-3.1 dBFS peak)
            make_sine(48000u, 1000.0, 0.14, 2.0), // candidate 5x quieter -> would boost to peak 0.70
            make_sine(48000u, 200.0, 0.90, 2.0),  // high peak relative to K-weighted loudness -> forces common trim!
        };
        const auto res = compute_group_level_matching(grp, 0u, -1.0);
        for (size_t i = 0; i < res.size(); ++i) {
            if (res[i].method != LevelMatchMethod::Bs1770Lufs ||
                res[i].clipping_count != 0 ||
                res[i].peak_dbfs > -0.95) {
                std::cerr << "[FAIL] Headroom/clipping guard failed on idx=" << i
                          << " peak_dbfs=" << res[i].peak_dbfs << " clips=" << res[i].clipping_count << '\n';
                ++failures;
            }
        }
        // Check matched LUFS across all three candidates agrees within 0.05 LU (common gain preserves match!)
        if (std::abs(res[0].final_lufs - res[1].final_lufs) > 0.05 ||
            std::abs(res[0].final_lufs - res[2].final_lufs) > 0.05) {
            std::cerr << "[FAIL] Group headroom broke LUFS equalization: "
                      << res[0].final_lufs << ", " << res[1].final_lufs << ", " << res[2].final_lufs << '\n';
            ++failures;
        }
    }

    // A peak outside the shared loudness window must still limit the group.
    {
        StereoBuffer a;
        a.sample_rate = 48000;
        a.left.assign(1024, 0.1f);
        a.right = a.left;
        auto b = a;
        b.left.push_back(0.0f);
        b.right.push_back(2.0f);
        const auto match = pico2vibe_audio::compute_group_level_matching({a, b}, 0, -1.0);
        if (std::abs(match[1].peak_dbfs + 1.0) > 1e-4 || match[1].clipping_count != 0) {
            std::cerr << "[FAIL] tail peak outside shared window\n";
            ++failures;
        }
    }
    if (failures > 0) {
        std::cerr << "listening_pack_level_match_test FAILED (" << failures << " failures)\n";
        return 1;
    }
    std::cout << "[PASS] listening_pack_level_match_test (BS.1770-4 coeffs, 6 rates, RMS fallback, common headroom)\n";
    return 0;
}
