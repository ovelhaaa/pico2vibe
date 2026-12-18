#include "TestHarness.h"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace pico2vibe::test;

constexpr double kTauSec = 0.020;

struct BoundarySample {
    int64_t samplePos = 0;
    double elapsedMs = 0.0;
    double phaseErr = 0.0;
    uint64_t snapCount = 0;
    bool forcedReset = false;
    double activeBasePhase = 0.0;
};

struct ConvergenceResult {
    std::string scenario;
    double sampleRate = 48000.0;
    double bpm = 120.0;
    double division = 0.25;
    float drift = 0.0f;
    std::string blockPatternName;
    double injectedOffsetCycles = 0.0;
    bool nonRealtime = false;

    double initialPhaseErr = 0.0;
    double maxPhaseErr = 0.0;
    double maxOvershoot = 0.0;
    int signReversals = 0;
    uint64_t forcedResets = 0;
    double residual20ms = 0.0;
    double residual100ms = 0.0;
    double residual200ms = 0.0;
    double elapsed200ms = 200.0;
    double analytical20ms = 0.0;
    double analytical100ms = 0.0;
    double analytical200ms = 0.0;
    double absDev20ms = 0.0;
    double absDev100ms = 0.0;
    double maxBlockAvgFreqDevRatio = 0.0;
    double relRmsDiffDb = -300.0;
    double maxAbsDiff = 0.0;
    double meanCallbackUs = 0.0;
    bool passed = true;

    std::vector<BoundarySample> trajectory;
    StereoBuffer audio;
};

double simulateRateLimitedResidual(double initialErr,
                                   int64_t nSamples,
                                   double sampleRate,
                                   double bpm,
                                   double division) {
    double residual = initialErr;
    const double alpha = -std::expm1(-1.0 / (sampleRate * kTauSec));
    const double maxCorr = 0.5 * (bpm / (60.0 * division * sampleRate));
    for (int64_t i = 0; i < nSamples; ++i) {
        if (std::abs(residual) <= 1.0e-15) {
            return 0.0;
        }
        double corr = residual * alpha;
        if (corr > maxCorr) corr = maxCorr;
        else if (corr < -maxCorr) corr = -maxCorr;
        residual -= corr;
    }
    return residual;
}

double wrapSignedHalf(double x) {
    double w = x - std::floor(x + 0.5);
    if (w >= 0.5) w -= 1.0;
    if (w < -0.5) w += 1.0;
    return w;
}

double wrap01(double x) {
    double w = x - std::floor(x);
    if (w < 0.0 || w >= 1.0) w = 0.0;
    return w;
}

double maxAbsAudioDiff(const StereoBuffer& a, const StereoBuffer& b, std::size_t startSample) {
    require(a.left.size() == b.left.size() && a.right.size() == b.right.size(), "buffer size mismatch");
    double m = 0.0;
    for (std::size_t i = startSample; i < a.left.size(); ++i) {
        m = std::max(m, std::abs(static_cast<double>(a.left[i]) - static_cast<double>(b.left[i])));
        m = std::max(m, std::abs(static_cast<double>(a.right[i]) - static_cast<double>(b.right[i])));
    }
    return m;
}

ConvergenceResult runOffsetConvergenceScenario(
    const std::string& scenario,
    double sampleRate,
    double bpm,
    double division,
    float drift,
    const std::vector<int>& pattern,
    const std::string& patternName,
    int64_t injectSample,
    int64_t totalSamples,
    double offsetCycles,
    double initialPpq = 0.0,
    bool alignInjectionBoundary = true,
    bool nonRealtime = false,
    bool injectZeroCallbacks = false) {
    SimPlayHead playHead;
    Pico2VibeAudioProcessor proc;
    proc.setPlayHead(&playHead);
    proc.setNonRealtime(nonRealtime);
    const int maxBlock = std::max(1, *std::max_element(pattern.begin(), pattern.end()));
    proc.prepareToPlay(sampleRate, maxBlock);

    setParameter(proc, "tempo_sync", 1.0f);
    setParameter(proc, "phase_lock", 1.0f);
    setParameter(proc, "tempo_division_beats", static_cast<float>(division));
    setParameter(proc, "drift_amount", drift);
    setParameter(proc, "noise_amount", 0.0f);

    ConvergenceResult res;
    res.scenario = scenario;
    res.sampleRate = sampleRate;
    res.bpm = bpm;
    res.division = division;
    res.drift = drift;
    res.blockPatternName = patternName;
    res.injectedOffsetCycles = offsetCycles;
    res.nonRealtime = nonRealtime;
    res.audio.left.resize(static_cast<std::size_t>(totalSamples));
    res.audio.right.resize(static_cast<std::size_t>(totalSamples));

    const double beatsPerSample = bpm / (60.0 * sampleRate);
    const double baseInc = beatsPerSample / division;
    const double offsetPpq = offsetCycles * division;

    int64_t pos = 0;
    std::size_t patIdx = 0;
    bool offsetApplied = false;
    uint64_t snapsAtInject = 0;
    double prevRecordedPhase = 0.0;
    int64_t prevRecordedEndSample = 0;
    bool hasPrevBoundary = false;
    double prevErr = 0.0;
    bool hasPrevErr = false;

    double totalCbUs = 0.0;
    int cbCount = 0;

    while (pos < totalSamples) {
        int req = pattern[patIdx % pattern.size()];
        if (alignInjectionBoundary && pos < injectSample && pos + req > injectSample) {
            req = static_cast<int>(injectSample - pos);
        }
        const int n = static_cast<int>(std::min<int64_t>(req, totalSamples - pos));
        const bool activeOffset = (pos >= injectSample);
        const double ppq = initialPpq + static_cast<double>(pos) * beatsPerSample + (activeOffset ? offsetPpq : 0.0);

        if (injectZeroCallbacks && (pos == injectSample || pos == injectSample + 1024)) {
            playHead.set(bpm, ppq, true);
            juce::AudioBuffer<float> zeroBuf(2, 0);
            juce::MidiBuffer zeroMidi;
            proc.processBlock(zeroBuf, zeroMidi);
        }

        playHead.set(bpm, ppq, true);
        juce::AudioBuffer<float> buf(2, n);
        for (int i = 0; i < n; ++i) {
            const double t = static_cast<double>(pos + i) / sampleRate;
            const float x = 0.15f * static_cast<float>(std::sin(2.0 * kPiD * 220.0 * t));
            buf.setSample(0, i, x);
            buf.setSample(1, i, x);
        }
        juce::MidiBuffer midi;

        const uint64_t snapBefore = proc.getHostPhaseSnapCountForTesting();
        const auto t0 = std::chrono::steady_clock::now();
        proc.processBlock(buf, midi);
        const auto t1 = std::chrono::steady_clock::now();
        totalCbUs += static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count()) / 1000.0;
        ++cbCount;

        for (int i = 0; i < n; ++i) {
            const float l = buf.getSample(0, i);
            const float r = buf.getSample(1, i);
            require(std::isfinite(l) && std::isfinite(r), scenario + ": non-finite output");
            res.audio.left[static_cast<std::size_t>(pos + i)] = l;
            res.audio.right[static_cast<std::size_t>(pos + i)] = r;
        }

        const double err = proc.getLastPhaseErrorForTesting();
        const uint64_t snapAfter = proc.getHostPhaseSnapCountForTesting();
        const bool forcedReset = (pos > 0) && (snapAfter > snapBefore);
        const double curBasePhase = proc.getActiveHostBasePhaseForTesting();

        if (activeOffset && !offsetApplied) {
            offsetApplied = true;
            snapsAtInject = snapBefore;
            res.initialPhaseErr = err;
            res.maxPhaseErr = std::abs(err);
            hasPrevErr = true;
            prevErr = err;
        } else if (offsetApplied) {
            res.maxPhaseErr = std::max(res.maxPhaseErr, std::abs(err));
            if (hasPrevErr && std::abs(offsetCycles) > 0.0) {
                if ((offsetCycles > 0.0 && err < -1.0e-7) || (offsetCycles < 0.0 && err > 1.0e-7)) {
                    res.maxOvershoot = std::max(res.maxOvershoot, std::abs(err));
                }
                if ((prevErr > 1.0e-7 && err < -1.0e-7) || (prevErr < -1.0e-7 && err > 1.0e-7)) {
                    ++res.signReversals;
                }
            }
            prevErr = err;
        }

        const int64_t blockEndSample = pos + n;
        if (activeOffset) {
            const double elapsedMs = static_cast<double>(pos - injectSample) * 1000.0 / sampleRate;
            res.trajectory.push_back(BoundarySample {
                pos,
                elapsedMs,
                err,
                snapAfter,
                forcedReset,
                curBasePhase
            });
            if (hasPrevBoundary && !forcedReset && blockEndSample > prevRecordedEndSample) {
                const int64_t dn = blockEndSample - prevRecordedEndSample;
                const double actualDelta = wrapSignedHalf(curBasePhase - prevRecordedPhase);
                const double expectedDelta = wrapSignedHalf(static_cast<double>(dn) * baseInc);
                const double blockIncDiff = std::abs(actualDelta - expectedDelta) / static_cast<double>(dn);
                if (baseInc > 0.0) {
                    res.maxBlockAvgFreqDevRatio = std::max(res.maxBlockAvgFreqDevRatio, blockIncDiff / baseInc);
                }
            }
        }
        prevRecordedPhase = curBasePhase;
        prevRecordedEndSample = blockEndSample;
        hasPrevBoundary = true;

        pos += n;
        ++patIdx;
    }

    if (offsetApplied) {
        res.forcedResets = proc.getHostPhaseSnapCountForTesting() - snapsAtInject;
    }
    res.meanCallbackUs = totalCbUs / std::max(1, cbCount);

    auto residualAtMs = [&](double targetMs) -> double {
        double bestDist = 1.0e12;
        double bestErr = 0.0;
        for (const auto& s : res.trajectory) {
            const double d = std::abs(s.elapsedMs - targetMs);
            if (d < bestDist) {
                bestDist = d;
                bestErr = s.phaseErr;
            }
        }
        return bestErr;
    };
    auto elapsedAtMs = [&](double targetMs) -> double {
        double bestDist = 1.0e12;
        double bestMs = targetMs;
        for (const auto& s : res.trajectory) {
            const double d = std::abs(s.elapsedMs - targetMs);
            if (d < bestDist) {
                bestDist = d;
                bestMs = s.elapsedMs;
            }
        }
        return bestMs;
    };

    const double el20 = elapsedAtMs(20.0);
    const double el100 = elapsedAtMs(100.0);
    const double el200 = elapsedAtMs(200.0);
    res.elapsed200ms = el200;
    res.residual20ms = residualAtMs(20.0);
    res.residual100ms = residualAtMs(100.0);
    res.residual200ms = residualAtMs(200.0);
    res.analytical20ms = res.initialPhaseErr * std::exp(-el20 / (kTauSec * 1000.0));
    res.analytical100ms = res.initialPhaseErr * std::exp(-el100 / (kTauSec * 1000.0));
    res.analytical200ms = res.initialPhaseErr * std::exp(-el200 / (kTauSec * 1000.0));
    res.absDev20ms = std::abs(res.residual20ms - res.analytical20ms);
    res.absDev100ms = std::abs(res.residual100ms - res.analytical100ms);
    return res;
}

void writeBeforeCsv(const std::string& path) {
    const std::filesystem::path outPath(path);
    if (!outPath.parent_path().empty()) {
        std::filesystem::create_directories(outPath.parent_path());
    }
    std::ofstream out(outPath);
    require(static_cast<bool>(out), "cannot open before-csv path: " + path);
    out << "sample_rate,bpm,division,block_size,sample_pos,elapsed_ms,phase_err,snap_count,forced_reset\n";

    for (int bs : { 64, 960, 1024, 1920, 2048, 4096 }) {
        const auto res = runOffsetConvergenceScenario(
            "m4_before_repro", 48000.0, 120.0, 0.25, 0.0f,
            { bs }, std::to_string(bs), 8192, 8192 + 28672, +0.005, 0.0, true);
        for (const auto& s : res.trajectory) {
            out << "48000,120,0.25," << bs << ',' << s.samplePos << ','
                << std::fixed << std::setprecision(4) << s.elapsedMs << ','
                << std::setprecision(6) << s.phaseErr << ','
                << s.snapCount << ',' << (s.forcedReset ? 1 : 0) << '\n';
        }
        std::cout << "[M4 before repro] bs=" << bs
                  << " init=" << std::fixed << std::setprecision(6) << res.initialPhaseErr
                  << " max_err=" << res.maxPhaseErr
                  << " sign_rev=" << res.signReversals
                  << " forced_resets=" << res.forcedResets << "\n";
    }
    out.flush();
    out.close();
    require(!out.fail(), "failed writing before-csv path: " + path);
}

struct TempoProfile {
    std::string name;
    double seconds = 10.0;
    double division = 0.5;
    int mode = 0; // 0: linear, 1: abrupt, 2: sinusoidal
    double startBpm = 60.0;
    double endBpm = 180.0;

    double bpmAt(double tSec) const {
        if (mode == 0) {
            const double u = std::clamp(tSec / seconds, 0.0, 1.0);
            return startBpm + (endBpm - startBpm) * u;
        }
        if (mode == 1) {
            if (tSec < 2.0) return 60.0;
            if (tSec < 4.0) return 180.0;
            if (tSec < 6.5) return 90.0;
            return 240.0;
        }
        return 120.0 + 30.0 * std::sin(2.0 * kPiD * 0.2 * tSec);
    }

    // Exact integral of bpm(t)/60 from 0 to tSec.
    double ppqAt(double tSec) const {
        if (mode == 0) {
            const double u = std::clamp(tSec / seconds, 0.0, 1.0);
            const double avgBpm = startBpm + 0.5 * (endBpm - startBpm) * u;
            return (tSec * avgBpm) / 60.0;
        }
        if (mode == 1) {
            double ppq = 0.0;
            const double t0 = std::min(tSec, 2.0);
            ppq += t0 * (60.0 / 60.0);
            if (tSec > 2.0) {
                const double t1 = std::min(tSec, 4.0) - 2.0;
                ppq += t1 * (180.0 / 60.0);
            }
            if (tSec > 4.0) {
                const double t2 = std::min(tSec, 6.5) - 4.0;
                ppq += t2 * (90.0 / 60.0);
            }
            if (tSec > 6.5) {
                const double t3 = tSec - 6.5;
                ppq += t3 * (240.0 / 60.0);
            }
            return ppq;
        }
        return (120.0 * tSec + (30.0 / (2.0 * kPiD * 0.2)) * (1.0 - std::cos(2.0 * kPiD * 0.2 * tSec))) / 60.0;
    }
};

struct TempoRampRun {
    StereoBuffer audio;
    double maxPhaseErr = 0.0;
    double rmsPhaseErr = 0.0;
    uint64_t snapCount = 0;
    std::vector<int> snapSamplePositions;
};

TempoRampRun runTempoTimeline(const TempoProfile& prof, double sr, int blockSize, bool idealSampleContinuous) {
    SimPlayHead ph;
    Pico2VibeAudioProcessor proc;
    proc.setPlayHead(&ph);
    proc.prepareToPlay(sr, blockSize);
    setParameter(proc, "tempo_sync", 1.0f);
    setParameter(proc, "phase_lock", 1.0f);
    setParameter(proc, "tempo_division_beats", static_cast<float>(prof.division));
    setParameter(proc, "drift_amount", 0.0f);
    setParameter(proc, "noise_amount", 0.0f);

    const int totalSamples = static_cast<int>(std::llround(prof.seconds * sr));
    TempoRampRun out;
    out.audio.left.resize(static_cast<std::size_t>(totalSamples));
    out.audio.right.resize(static_cast<std::size_t>(totalSamples));

    const int step = idealSampleContinuous ? 1 : blockSize;
    double errSq = 0.0;
    int cbCount = 0;
    int pos = 0;
    while (pos < totalSamples) {
        const int n = std::min(step, totalSamples - pos);
        const double tSec = static_cast<double>(pos) / sr;
        const double curBpm = prof.bpmAt(tSec);
        const double curPpq = prof.ppqAt(tSec);
        ph.set(curBpm, curPpq, true);

        juce::AudioBuffer<float> buf(2, n);
        for (int i = 0; i < n; ++i) {
            const float x = 0.15f * static_cast<float>(
                std::sin(2.0 * kPiD * 220.0 * static_cast<double>(pos + i) / sr));
            buf.setSample(0, i, x);
            buf.setSample(1, i, x);
        }
        juce::MidiBuffer midi;
        const uint64_t snapsBefore = proc.getHostPhaseSnapCountForTesting();
        proc.processBlock(buf, midi);
        if (proc.getHostPhaseSnapCountForTesting() > snapsBefore) {
            out.snapSamplePositions.push_back(pos);
        }
        for (int i = 0; i < n; ++i) {
            const float l = buf.getSample(0, i);
            const float r = buf.getSample(1, i);
            require(std::isfinite(l) && std::isfinite(r), prof.name + ": non-finite tempo ramp output");
            out.audio.left[static_cast<std::size_t>(pos + i)] = l;
            out.audio.right[static_cast<std::size_t>(pos + i)] = r;
        }
        if (pos > 0) {
            const double err = proc.getLastPhaseErrorForTesting();
            out.maxPhaseErr = std::max(out.maxPhaseErr, std::abs(err));
            errSq += err * err;
            ++cbCount;
        }
        pos += n;
    }
    out.rmsPhaseErr = std::sqrt(errSq / std::max(1, cbCount));
    out.snapCount = proc.getHostPhaseSnapCountForTesting();
    return out;
}

// Block-held BPM reference (Reference B): samples host BPM only at block boundaries
// (piecewise-constant blockBpm) while advancing PPQ monotonically along the true timeline,
// isolating block-level tempo extrapolation from callback-level PPQ sampling.
TempoRampRun runBlockHostReferenceB(const TempoProfile& prof, double sr, int hostBlockSize) {
    SimPlayHead ph;
    Pico2VibeAudioProcessor proc;
    proc.setPlayHead(&ph);
    proc.prepareToPlay(sr, 1);
    setParameter(proc, "tempo_sync", 1.0f);
    setParameter(proc, "phase_lock", 1.0f);
    setParameter(proc, "tempo_division_beats", static_cast<float>(prof.division));
    setParameter(proc, "drift_amount", 0.0f);
    setParameter(proc, "noise_amount", 0.0f);

    const int totalSamples = static_cast<int>(std::llround(prof.seconds * sr));
    TempoRampRun out;
    out.audio.left.resize(static_cast<std::size_t>(totalSamples));
    out.audio.right.resize(static_cast<std::size_t>(totalSamples));

    int pos = 0;
    while (pos < totalSamples) {
        const int blockLen = std::min(hostBlockSize, totalSamples - pos);
        const double blockStartSec = static_cast<double>(pos) / sr;
        const double blockBpm = prof.bpmAt(blockStartSec);

        for (int i = 0; i < blockLen; ++i) {
            const double subSec = static_cast<double>(pos + i) / sr;
            ph.set(blockBpm, prof.ppqAt(subSec), true);
            juce::AudioBuffer<float> buf(2, 1);
            const float x = 0.15f * static_cast<float>(
                std::sin(2.0 * kPiD * 220.0 * subSec));
            buf.setSample(0, 0, x);
            buf.setSample(1, 0, x);
            juce::MidiBuffer midi;
            proc.processBlock(buf, midi);
            out.audio.left[static_cast<std::size_t>(pos + i)] = buf.getSample(0, 0);
            out.audio.right[static_cast<std::size_t>(pos + i)] = buf.getSample(1, 0);
        }
        pos += blockLen;
    }
    out.snapCount = proc.getHostPhaseSnapCountForTesting();
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        juce::ScopedJuceInitialiser_GUI juceInit;

        std::string beforeCsvPath;
        std::string exportDir;
        for (int i = 1; i + 1 < argc; i += 2) {
            if (std::string(argv[i]) == "--before-csv") beforeCsvPath = argv[i + 1];
            else if (std::string(argv[i]) == "--export-dir") exportDir = argv[i + 1];
        }

        if (!beforeCsvPath.empty()) {
            writeBeforeCsv(beforeCsvPath);
            return 0;
        }

        std::ofstream afterTrajCsv;
        std::ofstream summaryCsv;
        std::ofstream invarianceCsv;
        std::ofstream tempoCsv;
        std::ofstream edgeCsv;
        if (!exportDir.empty()) {
            std::filesystem::create_directories(exportDir);
            afterTrajCsv.open(exportDir + "/phase-convergence-after.csv");
            require(static_cast<bool>(afterTrajCsv), "cannot open phase-convergence-after.csv");
            afterTrajCsv << "sample_rate,bpm,division,block_size,sample_pos,elapsed_ms,phase_err,snap_count,forced_reset\n";

            summaryCsv.open(exportDir + "/phase-convergence-summary.csv");
            require(static_cast<bool>(summaryCsv), "cannot open phase-convergence-summary.csv");
            summaryCsv << "scenario,sample_rate,bpm,division,drift,block_pattern,offset_cycles,non_realtime,"
                          "initial_err,max_err,max_overshoot,sign_reversals,forced_resets,"
                          "residual_20ms,analytical_20ms,residual_100ms,analytical_100ms,"
                          "residual_200ms,analytical_200ms,abs_dev_20ms,abs_dev_100ms,"
                          "max_block_avg_freq_dev_ratio,mean_cb_us,passed\n";

            invarianceCsv.open(exportDir + "/phase-partition-invariance.csv");
            require(static_cast<bool>(invarianceCsv), "cannot open phase-partition-invariance.csv");
            invarianceCsv << "scenario,sample_rate,bpm,division,drift,block_pattern,offset_cycles,"
                             "rel_rms_diff_db,max_abs_diff,forced_resets,passed\n";

            tempoCsv.open(exportDir + "/tempo-ramp-analysis.csv");
            require(static_cast<bool>(tempoCsv), "cannot open tempo-ramp-analysis.csv");
            tempoCsv << "profile,block_size,vs_ref_a_db,vs_ref_b_db,vs_bs64_db,max_phase_err,rms_phase_err,snap_count,passed\n";

            edgeCsv.open(exportDir + "/transport-edge-cases.csv");
            require(static_cast<bool>(edgeCsv), "cannot open transport-edge-cases.csv");
            edgeCsv << "scenario,sample_rate,metric_name,metric_value,snap_count,passed\n";
        }

        auto logSummary = [&](const ConvergenceResult& r, bool ok) {
            if (summaryCsv) {
                summaryCsv << r.scenario << ',' << static_cast<int>(r.sampleRate) << ',' << r.bpm << ','
                           << r.division << ',' << r.drift << ',' << r.blockPatternName << ','
                           << std::fixed << std::setprecision(5) << r.injectedOffsetCycles << ','
                           << (r.nonRealtime ? 1 : 0) << ','
                           << std::setprecision(6) << r.initialPhaseErr << ',' << r.maxPhaseErr << ','
                           << r.maxOvershoot << ',' << r.signReversals << ',' << r.forcedResets << ','
                           << r.residual20ms << ',' << r.analytical20ms << ','
                           << r.residual100ms << ',' << r.analytical100ms << ','
                           << r.residual200ms << ',' << r.analytical200ms << ','
                           << std::scientific << std::setprecision(6) << r.absDev20ms << ',' << r.absDev100ms << ','
                           << std::fixed << std::setprecision(6) << r.maxBlockAvgFreqDevRatio << ','
                           << std::setprecision(3) << r.meanCallbackUs << ','
                           << (ok ? 1 : 0) << '\n';
            }
        };

        // 1. Primary M4.1B convergence & partition invariance across all 16 block sizes + irregular patterns
        //    at 48 kHz, 120 BPM, div 0.25, +0.005 cycles injected at sample 8192.
        const std::vector<int> blockSizes = {
            1, 7, 31, 32, 64, 127, 128, 256, 511, 512, 960, 1024, 1920, 2048, 4096, 8192
        };
        const auto ref64 = runOffsetConvergenceScenario(
            "primary_bs64_ref", 48000.0, 120.0, 0.25, 0.0f,
            { 64 }, "64", 8192, 48000, +0.005);

        for (int bs : blockSizes) {
            auto r = runOffsetConvergenceScenario(
                "primary_48k_120bpm_div0.25", 48000.0, 120.0, 0.25, 0.0f,
                { bs }, std::to_string(bs), 8192, 48000, +0.005);
            const double diffDb = relativeRmsDiffDb(ref64.audio, r.audio, 8192);
            const double maxDiff = maxAbsAudioDiff(ref64.audio, r.audio, 8192);

            if (afterTrajCsv && (bs == 64 || bs == 960 || bs == 1024 || bs == 1920 || bs == 2048 || bs == 4096)) {
                for (const auto& s : r.trajectory) {
                    if (s.samplePos <= 8192 + 12288) {
                        afterTrajCsv << "48000,120,0.25," << bs << ',' << s.samplePos << ','
                                     << std::fixed << std::setprecision(4) << s.elapsedMs << ','
                                     << std::setprecision(6) << s.phaseErr << ','
                                     << s.snapCount << ',' << (s.forcedReset ? 1 : 0) << '\n';
                    }
                }
            }

            const bool analyticalOk =
                std::abs(r.residual20ms - r.analytical20ms) < 5.0e-6
                && std::abs(r.residual100ms - r.analytical100ms) < 5.0e-6
                && std::abs(r.residual200ms - r.analytical200ms) < 5.0e-6;
            const bool convOk =
                std::abs(r.initialPhaseErr - 0.005) < 1.0e-5
                && r.maxPhaseErr <= 0.00501
                && r.maxOvershoot < 1.0e-6
                && r.signReversals == 0
                && r.forcedResets == 0
                && r.maxBlockAvgFreqDevRatio <= 0.5001
                && analyticalOk;
            const bool invOk = diffDb < -110.0;
            logSummary(r, convOk);
            if (invarianceCsv) {
                invarianceCsv << "primary_48k_120bpm_div0.25_p0.005,48000,120,0.25,0.0," << bs
                              << ",0.00500," << std::fixed << std::setprecision(3) << diffDb << ','
                              << std::scientific << maxDiff << ',' << r.forcedResets << ','
                              << ((convOk && invOk) ? 1 : 0) << '\n';
            }
            require(convOk, "primary convergence failed for bs=" + std::to_string(bs)
                                + " init=" + std::to_string(r.initialPhaseErr)
                                + " max=" + std::to_string(r.maxPhaseErr)
                                + " forced=" + std::to_string(r.forcedResets)
                                + " overshoot=" + std::to_string(r.maxOvershoot)
                                + " signRev=" + std::to_string(r.signReversals)
                                + " freqDev=" + std::to_string(r.maxBlockAvgFreqDevRatio)
                                + " res20=" + std::to_string(r.residual20ms)
                                + " ana20=" + std::to_string(r.analytical20ms)
                                + " res100=" + std::to_string(r.residual100ms)
                                + " ana100=" + std::to_string(r.analytical100ms)
                                + " res200=" + std::to_string(r.residual200ms)
                                + " ana200=" + std::to_string(r.analytical200ms));
            require(invOk, "partition invariance failed for bs=" + std::to_string(bs)
                               + " diffDb=" + std::to_string(diffDb));
        }

        // Irregular deterministic callback patterns with +0.005 offset at sample 8192
        const std::vector<std::pair<std::string, std::vector<int>>> irregularPatterns = {
            { "irregular_mix", { 13, 1, 64, 7, 511, 19, 127, 256, 31 } },
            { "irregular_large", { 2048, 64, 4096, 17, 1920, 33 } }
        };
        for (const auto& pat : irregularPatterns) {
            auto r = runOffsetConvergenceScenario(
                "irregular_48k_120bpm_div0.25", 48000.0, 120.0, 0.25, 0.0f,
                pat.second, pat.first, 8192, 48000, +0.005);
            const double diffDb = relativeRmsDiffDb(ref64.audio, r.audio, 8192);
            const double maxDiff = maxAbsAudioDiff(ref64.audio, r.audio, 8192);
            const bool ok = (r.maxOvershoot < 1.0e-6) && (r.signReversals == 0) && (r.forcedResets == 0) && (diffDb < -110.0);
            logSummary(r, ok);
            if (invarianceCsv) {
                invarianceCsv << "irregular_48k_120bpm_div0.25_p0.005,48000,120,0.25,0.0," << pat.first
                              << ",0.00500," << std::fixed << std::setprecision(3) << diffDb << ','
                              << std::scientific << maxDiff << ',' << r.forcedResets << ',' << (ok ? 1 : 0) << '\n';
            }
            require(ok, "irregular pattern convergence failed for " + pat.first);
        }

        // 2. Sample-rate matrix across all 6 sample rates (44.1..192 kHz) and large block sizes (2048, 4096, 8192)
        for (double sr : { 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0 }) {
            const int64_t injectAt = static_cast<int64_t>(std::llround(0.2 * sr));
            const int64_t totalS = static_cast<int64_t>(std::llround(1.0 * sr));
            const auto srRef = runOffsetConvergenceScenario(
                "sr_matrix_ref", sr, 120.0, 0.25, 0.0f, { 64 }, "64", injectAt, totalS, +0.005);
            for (int bs : { 64, 2048, 4096, 8192 }) {
                const auto r = runOffsetConvergenceScenario(
                    "sr_matrix", sr, 120.0, 0.25, 0.0f, { bs }, std::to_string(bs), injectAt, totalS, +0.005);
                const double diffDb = relativeRmsDiffDb(srRef.audio, r.audio, static_cast<std::size_t>(injectAt));
                const double maxDiff = maxAbsAudioDiff(srRef.audio, r.audio, static_cast<std::size_t>(injectAt));
                const bool ok = (r.forcedResets == 0) && (r.signReversals == 0)
                    && (r.maxOvershoot < 1.0e-6)
                    && (std::abs(r.residual200ms) < 1.0e-5)
                    && (diffDb < -110.0);
                logSummary(r, ok);
                if (invarianceCsv) {
                    invarianceCsv << "sr_matrix," << static_cast<int>(sr) << ",120,0.25,0.0," << bs
                                  << ",0.00500," << std::fixed << std::setprecision(3) << diffDb << ','
                                  << std::scientific << maxDiff << ',' << r.forcedResets << ',' << (ok ? 1 : 0) << '\n';
                }
                require(ok, "sample-rate matrix failed at sr=" + std::to_string(static_cast<int>(sr))
                                + " bs=" + std::to_string(bs));
            }
        }

        // 3. Full offset polarity/magnitude matrix (+-0.0001 .. +-0.019) + wrap boundary tests
        // Use bs=512 (block = 512/24000 = 0.02133 beats > max |offsetPpq| = 0.019 * 0.25 = 0.00475)
        // so negative offsets preserve monotonic PPQ without triggering backward seek detection.
        for (double off : { +0.0001, -0.0001, +0.001, -0.001, +0.005, -0.005, +0.010, -0.010, +0.019, -0.019 }) {
            for (int bs : { 512, 2048, 4096 }) {
                const auto r = runOffsetConvergenceScenario(
                    "offset_matrix", 48000.0, 120.0, 0.25, 0.0f,
                    { bs }, std::to_string(bs), 8192, 48000, off);
                const bool ok = (r.forcedResets == 0)
                    && (r.signReversals == 0)
                    && (r.maxOvershoot < 1.0e-6)
                    && (std::abs(r.residual200ms) < 2.0e-5)
                    && (r.maxPhaseErr <= std::abs(off) + 1.0e-5);
                logSummary(r, ok);
                require(ok, "offset matrix failed for off=" + std::to_string(off) + " bs=" + std::to_string(bs));
            }
        }

        // Wrap boundary offsets: inject right across phase 0.0 / 1.0 wrap
        for (double off : { +0.005, -0.005, +0.019, -0.019 }) {
            // At 120 BPM, div 0.25, sample 8192 is 8192/24000 = 0.341333... beats -> phase 0.36533.
            // Choose initialPpq so phase at sample 8192 is ~0.998 (for +off) or ~0.002 (for -off).
            const double basePhaseAt8192 = wrap01((8192.0 / 24000.0) / 0.25);
            const double desiredPrePhase = (off > 0.0) ? 0.998 : 0.002;
            const double initPpq = wrap01(desiredPrePhase - basePhaseAt8192) * 0.25;
            const auto r = runOffsetConvergenceScenario(
                "wrap_boundary", 48000.0, 120.0, 0.25, 0.0f,
                { 2048 }, "2048", 8192, 48000, off, initPpq);
            const bool ok = (r.forcedResets == 0) && (r.signReversals == 0)
                && (r.maxOvershoot < 1.0e-6) && (std::abs(r.residual200ms) < 2.0e-5);
            logSummary(r, ok);
            require(ok, "wrap boundary failed for off=" + std::to_string(off));
        }

        // 4. Tempo x Division matrix (30..300 BPM x 0.25..16 beats) + clamped per-sample N=1 verification
        const double tempos[] = { 30.0, 60.0, 120.0, 180.0, 240.0, 300.0 };
        const double divisions[] = { 0.25, 0.5, 1.0, 1.5, 2.0, 4.0, 16.0 };
        for (double bpm : tempos) {
            for (double div : divisions) {
                const int bs = 2048;
                // Keep beat jump <= 0.008 beats (< 0.01 forwardTol) so this matrix tests
                // correction-only convergence rather than intentional forward-seek detection.
                const double offCycles = std::min(0.005, 0.008 / div);
                const auto r = runOffsetConvergenceScenario(
                    "tempo_div_matrix", 48000.0, bpm, div, 0.0f,
                    { bs }, std::to_string(bs), 9600, 48000, offCycles);
                const int64_t n200 = static_cast<int64_t>(std::llround(r.elapsed200ms * 48000.0 / 1000.0));
                const double expected200 = simulateRateLimitedResidual(r.initialPhaseErr, n200, 48000.0, bpm, div);
                const bool ok = (r.forcedResets == 0)
                    && (r.signReversals == 0)
                    && (r.maxOvershoot < 1.0e-6)
                    && (r.maxBlockAvgFreqDevRatio <= 0.5001)
                    && (std::abs(r.residual200ms - expected200) < 1.0e-5)
                    && (std::abs(r.residual200ms) < std::abs(r.initialPhaseErr) * 0.90);
                logSummary(r, ok);
                require(ok, "tempo/div convergence failed bpm=" + std::to_string(bpm)
                                + " div=" + std::to_string(div)
                                + " forced=" + std::to_string(r.forcedResets)
                                + " signRev=" + std::to_string(r.signReversals)
                                + " overshoot=" + std::to_string(r.maxOvershoot)
                                + " freqDev=" + std::to_string(r.maxBlockAvgFreqDevRatio)
                                + " res200=" + std::to_string(r.residual200ms)
                                + " expected200=" + std::to_string(expected200));
            }
        }
        {
            // Explicit clamped per-sample test (N=1): verifies individual sample steps enforce the +-50% cap
            // on the first corrected step (+0.0005 / 960 > 0.5 * baseInc at 30 BPM, div 16).
            const auto r = runOffsetConvergenceScenario(
                "tempo_clamped_per_sample_n1", 48000.0, 30.0, 16.0, 0.0f,
                { 1 }, "1", 512, 24576, +0.0005);
            const int64_t n200 = static_cast<int64_t>(std::llround(r.elapsed200ms * 48000.0 / 1000.0));
            const double expected200 = simulateRateLimitedResidual(r.initialPhaseErr, n200, 48000.0, 30.0, 16.0);
            const bool ok = (r.forcedResets == 0)
                && (r.signReversals == 0)
                && (r.maxOvershoot < 1.0e-6)
                && (r.maxBlockAvgFreqDevRatio <= 0.5001)
                && (r.maxBlockAvgFreqDevRatio >= 0.49)
                && (std::abs(r.residual200ms - expected200) < 1.0e-5)
                && (std::abs(r.residual200ms) < std::abs(r.initialPhaseErr) * 0.90);
            logSummary(r, ok);
            require(ok, "clamped N=1 per-sample test failed: freqDev=" + std::to_string(r.maxBlockAvgFreqDevRatio)
                            + " res200=" + std::to_string(r.residual200ms)
                            + " expected200=" + std::to_string(expected200));
        }

        // Drift enabled + non-realtime invariance with active phase correction
        {
            const auto rt64 = runOffsetConvergenceScenario(
                "drift_active_rt", 48000.0, 180.0, 0.25, 0.014f,
                { 64 }, "64", 8192, 48000, +0.005, 0.0, true, false);
            const auto rt2048 = runOffsetConvergenceScenario(
                "drift_active_rt", 48000.0, 180.0, 0.25, 0.014f,
                { 2048 }, "2048", 8192, 48000, +0.005, 0.0, true, false);
            const auto offline2048 = runOffsetConvergenceScenario(
                "drift_active_offline", 48000.0, 180.0, 0.25, 0.014f,
                { 2048 }, "2048", 8192, 48000, +0.005, 0.0, true, true);
            const double driftDiffDb = relativeRmsDiffDb(rt64.audio, rt2048.audio, 8192);
            const double offlineDiffDb = relativeRmsDiffDb(rt2048.audio, offline2048.audio, 8192);
            const bool ok = (rt2048.forcedResets == 0) && (rt2048.signReversals == 0)
                && (driftDiffDb < -90.0) && (offlineDiffDb < -120.0);
            logSummary(rt2048, ok);
            logSummary(offline2048, ok);
            if (invarianceCsv) {
                invarianceCsv << "drift_enabled_180bpm_div0.25_p0.005,48000,180,0.25,0.014,2048,0.00500,"
                              << std::fixed << std::setprecision(3) << driftDiffDb << ','
                              << std::scientific << maxAbsAudioDiff(rt64.audio, rt2048.audio, 8192) << ','
                              << rt2048.forcedResets << ',' << (ok ? 1 : 0) << '\n';
            }
            require(ok, "drift/offline convergence failed: driftDiffDb=" + std::to_string(driftDiffDb)
                            + " offlineDiffDb=" + std::to_string(offlineDiffDb));
        }

        // 5. Transport Edge Cases
        // 5a. Zero-length callbacks injected before, during, and after convergence must be exact no-ops;
        // explicit stopped transport in a zero-length callback unlocks for next playing reacquisition.
        {
            const auto clean = runOffsetConvergenceScenario(
                "zero_len_clean", 48000.0, 120.0, 0.25, 0.0f,
                { 512 }, "512", 8192, 24000, +0.005, 0.0, true, false, false);
            const auto withZeros = runOffsetConvergenceScenario(
                "zero_len_injected", 48000.0, 120.0, 0.25, 0.0f,
                { 512 }, "512", 8192, 24000, +0.005, 0.0, true, false, true);
            const double diffDb = relativeRmsDiffDb(clean.audio, withZeros.audio, 0);
            const bool ok = (diffDb <= -299.0) && (withZeros.forcedResets == 0);
            if (edgeCsv) {
                edgeCsv << "zero_length_callbacks,48000,rel_rms_diff_db," << std::fixed << std::setprecision(3)
                        << diffDb << ',' << withZeros.forcedResets << ',' << (ok ? 1 : 0) << '\n';
            }
            require(ok, "zero-length callbacks perturbed phase or audio: diffDb=" + std::to_string(diffDb));

            SimPlayHead ph;
            Pico2VibeAudioProcessor proc;
            proc.setPlayHead(&ph);
            proc.prepareToPlay(48000.0, 512);
            setParameter(proc, "tempo_sync", 1.0f);
            setParameter(proc, "phase_lock", 1.0f);
            setParameter(proc, "tempo_division_beats", 1.0f);
            setParameter(proc, "drift_amount", 0.0f);
            setParameter(proc, "noise_amount", 0.0f);
            juce::MidiBuffer midi;
            juce::AudioBuffer<float> block512(2, 512);
            juce::AudioBuffer<float> block0(2, 0);

            ph.set(120.0, 1.0, true);
            block512.clear();
            proc.processBlock(block512, midi);
            const uint64_t snapsLocked = proc.getHostPhaseSnapCountForTesting();
            require(snapsLocked == 1u, "expected initial lock snap before zero-frame stop test");

            // Missing playhead on a zero-frame callback must remain a no-op (keep lock & phase)
            proc.setPlayHead(nullptr);
            proc.processBlock(block0, midi);
            require(proc.getTransportPhase() >= 0.0f, "zero-frame callback without playhead unexpectedly unlocked");

            // Explicit stopped transport on a zero-frame callback must unlock so next nearby playing block reacquires
            proc.setPlayHead(&ph);
            const double ppqExpectedNext = 1.0 + 512.0 * (120.0 / (60.0 * 48000.0));
            ph.set(120.0, ppqExpectedNext, false);
            proc.processBlock(block0, midi);
            require(proc.getTransportPhase() < 0.0f, "zero-frame explicit stop did not unlock transportPhase");

            ph.set(120.0, ppqExpectedNext, true);
            block512.clear();
            proc.processBlock(block512, midi);
            const uint64_t snapsReacquired = proc.getHostPhaseSnapCountForTesting();
            const bool stopOk = (snapsReacquired == snapsLocked + 1u);
            if (edgeCsv) {
                edgeCsv << "zero_length_explicit_stop,48000,snaps_after_reacquire," << std::fixed << std::setprecision(1)
                        << static_cast<double>(snapsReacquired) << ',' << snapsReacquired << ',' << (stopOk ? 1 : 0) << '\n';
            }
            require(stopOk, "zero-frame explicit stop failed to trigger reacquisition snap on resume");
        }

        // 5b. Long contiguous timeline (10 seconds, Drift = 0) -> zero accumulated drift
        {
            const auto longRun = runOffsetConvergenceScenario(
                "long_contiguous_10s", 48000.0, 120.0, 0.25, 0.0f,
                { 2048 }, "2048", 480000, 480000, 0.0);
            // Measure last callback error
            SimPlayHead ph;
            Pico2VibeAudioProcessor proc;
            proc.setPlayHead(&ph);
            proc.prepareToPlay(48000.0, 2048);
            setParameter(proc, "tempo_sync", 1.0f);
            setParameter(proc, "phase_lock", 1.0f);
            setParameter(proc, "tempo_division_beats", 0.25f);
            setParameter(proc, "drift_amount", 0.0f);
            setParameter(proc, "noise_amount", 0.0f);
            double maxErr = 0.0;
            for (int b = 0; b < 250; ++b) {
                const double ppq = static_cast<double>(b * 2048) * (120.0 / (60.0 * 48000.0));
                ph.set(120.0, ppq, true);
                juce::AudioBuffer<float> buf(2, 2048);
                buf.clear();
                juce::MidiBuffer midi;
                proc.processBlock(buf, midi);
                if (b > 0) maxErr = std::max(maxErr, std::abs(proc.getLastPhaseErrorForTesting()));
            }
            const bool ok = (maxErr < 1.0e-10) && (proc.getHostPhaseSnapCountForTesting() == 1u);
            if (edgeCsv) {
                edgeCsv << "long_contiguous_10s,48000,max_phase_err," << std::scientific << maxErr << ','
                        << proc.getHostPhaseSnapCountForTesting() << ',' << (ok ? 1 : 0) << '\n';
            }
            require(ok, "long contiguous timeline accumulated drift: maxErr=" + std::to_string(maxErr));
            (void)longRun;
        }

        // 5c. Small PPQ jitter (+-0.0005 cycles, monotonic PPQ)
        {
            SimPlayHead ph;
            Pico2VibeAudioProcessor proc;
            proc.setPlayHead(&ph);
            proc.prepareToPlay(48000.0, 512);
            setParameter(proc, "tempo_sync", 1.0f);
            setParameter(proc, "phase_lock", 1.0f);
            setParameter(proc, "tempo_division_beats", 0.25f);
            setParameter(proc, "drift_amount", 0.0f);
            setParameter(proc, "noise_amount", 0.0f);
            double maxErr = 0.0;
            for (int b = 0; b < 100; ++b) {
                const double jitterCycles = ((b % 2) == 0 ? 0.0005 : -0.0005);
                const double ppq = static_cast<double>(b * 512) * (120.0 / (60.0 * 48000.0)) + jitterCycles * 0.25;
                ph.set(120.0, ppq, true);
                juce::AudioBuffer<float> buf(2, 512);
                buf.clear();
                juce::MidiBuffer midi;
                proc.processBlock(buf, midi);
                if (b > 0) maxErr = std::max(maxErr, std::abs(proc.getLastPhaseErrorForTesting()));
            }
            const uint64_t snaps = proc.getHostPhaseSnapCountForTesting();
            const bool ok = (maxErr < 0.002) && (snaps == 1u);
            if (edgeCsv) {
                edgeCsv << "small_ppq_jitter,48000,max_phase_err," << std::fixed << std::setprecision(6)
                        << maxErr << ',' << snaps << ',' << (ok ? 1 : 0) << '\n';
            }
            require(ok, "small PPQ jitter triggered reset or large error: maxErr=" + std::to_string(maxErr)
                            + " snaps=" + std::to_string(snaps));
        }

        // 5d. Negative PPQ count-in with +0.005 offset
        {
            const auto negRun = runOffsetConvergenceScenario(
                "negative_ppq_count_in", 48000.0, 120.0, 0.25, 0.0f,
                { 2048 }, "2048", 8192, 48000, +0.005, -8.0);
            const bool ok = (negRun.forcedResets == 0) && (negRun.signReversals == 0)
                && (negRun.maxOvershoot < 1.0e-6) && (std::abs(negRun.residual200ms) < 1.0e-5);
            if (edgeCsv) {
                edgeCsv << "negative_ppq_count_in,48000,residual_200ms," << std::scientific << negRun.residual200ms
                        << ',' << negRun.forcedResets << ',' << (ok ? 1 : 0) << '\n';
            }
            require(ok, "negative PPQ convergence failed");
        }

        // 5e. Intentional loop wrap, forward seek, backward seek, pause/restart, loss & reacquisition
        {
            SimPlayHead ph;
            Pico2VibeAudioProcessor proc;
            proc.setPlayHead(&ph);
            proc.prepareToPlay(48000.0, 512);
            setParameter(proc, "tempo_sync", 1.0f);
            setParameter(proc, "phase_lock", 1.0f);
            setParameter(proc, "tempo_division_beats", 1.0f);
            setParameter(proc, "drift_amount", 0.0f);
            setParameter(proc, "noise_amount", 0.0f);
            juce::AudioBuffer<float> buf(2, 512);
            juce::MidiBuffer midi;

            auto stepAt = [&](double bpm, double ppq, bool playing, bool looping = false) {
                ph.set(bpm, ppq, playing, looping);
                buf.clear();
                proc.processBlock(buf, midi);
            };
            stepAt(120.0, 1.0, true);
            const uint64_t s1 = proc.getHostPhaseSnapCountForTesting();
            require(s1 == 1u, "expected initial snap");

            // Loop wrap backward
            stepAt(120.0, 0.25, true, true);
            const uint64_t s2 = proc.getHostPhaseSnapCountForTesting();
            require(s2 == 2u && std::abs(proc.getTransportPhase() - 0.25f) < 1.0e-5f, "loop wrap did not snap");

            // Forward seek
            stepAt(120.0, 8.75, true, false);
            const uint64_t s3 = proc.getHostPhaseSnapCountForTesting();
            require(s3 == 3u && std::abs(proc.getTransportPhase() - 0.75f) < 1.0e-5f, "forward seek did not snap");

            // Backward seek
            stepAt(120.0, 2.50, true, false);
            const uint64_t s4 = proc.getHostPhaseSnapCountForTesting();
            require(s4 == 4u && std::abs(proc.getTransportPhase() - 0.50f) < 1.0e-5f, "backward seek did not snap");

            // Pause & restart
            stepAt(120.0, 2.60, false);
            require(proc.getTransportPhase() < 0.0f, "pause did not unlock phase");
            stepAt(120.0, 4.125, true);
            const uint64_t s5 = proc.getHostPhaseSnapCountForTesting();
            require(s5 == 5u && std::abs(proc.getTransportPhase() - 0.125f) < 1.0e-5f, "restart did not snap");

            // Temporary loss of PPQ, loss of BPM, and reacquisition
            ph.setWithoutPpq(120.0, true);
            buf.clear();
            proc.processBlock(buf, midi);
            require(proc.getTransportPhase() < 0.0f, "missing PPQ did not unlock");
            ph.setWithoutBpm(5.0, true);
            buf.clear();
            proc.processBlock(buf, midi);
            require(proc.getTransportPhase() < 0.0f && proc.getHostTempoBpm() <= 0.0f, "missing BPM did not unlock");
            stepAt(120.0, 5.5, true);
            const uint64_t s6 = proc.getHostPhaseSnapCountForTesting();
            require(s6 == 6u && std::abs(proc.getTransportPhase() - 0.5f) < 1.0e-5f, "reacquisition failed");

            if (edgeCsv) {
                edgeCsv << "intentional_seek_loop_pause_reacquire,48000,total_intentional_snaps,"
                        << s6 << ',' << s6 << ",1\n";
            }
        }

        // 5f. Bypass toggle & A/B slot switch mid-convergence preserve pending phase correction
        {
            SimPlayHead ph;
            Pico2VibeAudioProcessor proc;
            proc.setPlayHead(&ph);
            proc.prepareToPlay(48000.0, 512);
            setParameter(proc, "tempo_sync", 1.0f);
            setParameter(proc, "phase_lock", 1.0f);
            setParameter(proc, "tempo_division_beats", 0.25f);
            setParameter(proc, "drift_amount", 0.0f);
            setParameter(proc, "noise_amount", 0.0f);
            proc.selectComparisonSlot(1);
            setParameter(proc, "tempo_sync", 1.0f);
            setParameter(proc, "phase_lock", 1.0f);
            setParameter(proc, "tempo_division_beats", 0.25f);
            setParameter(proc, "drift_amount", 0.0f);
            setParameter(proc, "noise_amount", 0.0f);
            proc.selectComparisonSlot(0);

            const double bps = 120.0 / (60.0 * 48000.0);
            juce::MidiBuffer midi;
            for (int b = 0; b < 4; ++b) {
                ph.set(120.0, static_cast<double>(b * 512) * bps, true);
                juce::AudioBuffer<float> buf(2, 512);
                buf.clear();
                proc.processBlock(buf, midi);
            }
            const uint64_t snapsBefore = proc.getHostPhaseSnapCountForTesting();
            // Inject +0.005 cycles and concurrently toggle bypass & A/B slot mid-convergence
            double errAfter = 0.0;
            for (int b = 4; b < 24; ++b) {
                if (b == 5) setParameter(proc, "bypass", 1.0f);
                if (b == 6) proc.selectComparisonSlot(1);
                if (b == 8) setParameter(proc, "bypass", 0.0f);
                ph.set(120.0, static_cast<double>(b * 512) * bps + 0.005 * 0.25, true);
                juce::AudioBuffer<float> buf(2, 512);
                buf.clear();
                proc.processBlock(buf, midi);
                errAfter = proc.getLastPhaseErrorForTesting();
            }
            const uint64_t snapsAfter = proc.getHostPhaseSnapCountForTesting();
            const bool ok = (snapsAfter == snapsBefore) && (std::abs(errAfter) < 1.0e-5);
            if (edgeCsv) {
                edgeCsv << "bypass_and_ab_during_convergence,48000,residual_err," << std::scientific << errAfter
                        << ',' << (snapsAfter - snapsBefore) << ',' << (ok ? 1 : 0) << '\n';
            }
            require(ok, "bypass/AB during convergence caused snap or prevented convergence");
        }

        // 5g. Manual Rate mode & Phase Lock disabled are completely unaffected by host PPQ offsets
        {
            auto runDisabledCheck = [&](bool manualMode) {
                SimPlayHead ph;
                Pico2VibeAudioProcessor proc;
                proc.setPlayHead(&ph);
                proc.prepareToPlay(48000.0, 512);
                setParameter(proc, "tempo_sync", manualMode ? 0.0f : 1.0f);
                setParameter(proc, "phase_lock", manualMode ? 1.0f : 0.0f);
                setParameter(proc, "noise_amount", 0.0f);
                for (int b = 0; b < 20; ++b) {
                    ph.set(120.0, static_cast<double>(b * 512) * (120.0 / (60.0 * 48000.0)) + (b >= 5 ? 0.01 : 0.0), true);
                    juce::AudioBuffer<float> buf(2, 512);
                    buf.clear();
                    juce::MidiBuffer midi;
                    proc.processBlock(buf, midi);
                }
                require(proc.getHostPhaseSnapCountForTesting() == 0u, "correction engaged when disabled");
                require(proc.getTransportPhase() < 0.0f, "transportPhase reported active when disabled");
            };
            runDisabledCheck(true);
            runDisabledCheck(false);
            if (edgeCsv) {
                edgeCsv << "manual_rate_and_phaselock_off,48000,snaps,0.0,0,1\n";
            }
        }

        // 6. M4.1D Tempo Ramp Investigation (Reference A: sample-continuous vs Reference B: block-constant host)
        const std::vector<TempoProfile> tempoProfiles = {
            { "linear_60_to_180_10s", 10.0, 0.5, 0, 60.0, 180.0 },
            { "linear_120_to_240_5s", 5.0, 0.5, 0, 120.0, 240.0 },
            { "linear_180_to_60_10s", 10.0, 0.5, 0, 180.0, 60.0 },
            { "abrupt_steps_60_180_90_240", 8.0, 0.5, 1, 60.0, 240.0 },
            { "sinusoidal_120_pm30_10s", 10.0, 0.5, 2, 120.0, 120.0 },
            { "m4_90_to_180_1s", 1.0, 0.5, 0, 90.0, 180.0 },
        };

        for (const auto& prof : tempoProfiles) {
            constexpr double sr = 48000.0;
            const auto refA = runTempoTimeline(prof, sr, 1, true);
            const auto run64 = runTempoTimeline(prof, sr, 64, false);
            const std::size_t skip = static_cast<std::size_t>(std::llround(0.25 * sr));

            for (int bs : { 64, 512, 2048, 4096 }) {
                const auto run = runTempoTimeline(prof, sr, bs, false);
                const auto refB = runBlockHostReferenceB(prof, sr, bs);
                const double vsRefADb = relativeRmsDiffDb(refA.audio, run.audio, skip);
                const double vsRefBDb = relativeRmsDiffDb(refB.audio, run.audio, skip);
                const double vsBs64Db = relativeRmsDiffDb(run64.audio, run.audio, skip);
                const bool finiteOk = std::isfinite(vsRefADb) && std::isfinite(vsRefBDb) && std::isfinite(vsBs64Db);
                // Smooth linear/sinusoidal ramps should produce 0 extra forced resets beyond initial snap
                // and closely match Reference B (block-level host timing).
                const bool smoothRamp = (prof.mode != 1);
                const double refBLimitDb = (prof.name == "m4_90_to_180_1s" && bs >= 4096) ? -34.0 : -45.0;
                bool abruptSnapOk = true;
                if (prof.mode == 1) {
                    if (bs == 64) {
                        abruptSnapOk = (run.snapCount == 1u);
                    } else if (bs == 4096) {
                        const bool hitStep2s = std::find(run.snapSamplePositions.begin(), run.snapSamplePositions.end(), 98304)
                                               != run.snapSamplePositions.end();
                        abruptSnapOk = (run.snapCount >= 2u) && hitStep2s;
                    } else {
                        abruptSnapOk = (run.snapCount >= 2u);
                    }
                }
                const bool rampOk = finiteOk
                    && (!smoothRamp || (run.snapCount <= 1u && refB.snapCount <= 1u && vsRefBDb < refBLimitDb))
                    && abruptSnapOk;

                if (tempoCsv) {
                    tempoCsv << prof.name << ',' << bs << ','
                             << std::fixed << std::setprecision(3)
                             << vsRefADb << ',' << vsRefBDb << ',' << vsBs64Db << ','
                             << std::setprecision(6) << run.maxPhaseErr << ',' << run.rmsPhaseErr << ','
                             << run.snapCount << ',' << (rampOk ? 1 : 0) << '\n';
                }
                std::cout << "tempo_ramp " << prof.name << " bs=" << bs
                          << " vsRefA=" << std::fixed << std::setprecision(2) << vsRefADb << " dB"
                          << " vsRefB=" << vsRefBDb << " dB"
                          << " vs64=" << vsBs64Db << " dB"
                          << " maxErr=" << std::setprecision(6) << run.maxPhaseErr
                          << " snaps=" << run.snapCount << "\n";
                require(rampOk, "tempo ramp check failed for " + prof.name + " bs=" + std::to_string(bs));
            }
        }

        if (!exportDir.empty()) {
            auto verifyStream = [](std::ofstream& s, const char* name) {
                s.flush();
                s.close();
                require(!s.fail(), std::string("failed writing export CSV: ") + name);
            };
            verifyStream(afterTrajCsv, "phase-convergence-after.csv");
            verifyStream(summaryCsv, "phase-convergence-summary.csv");
            verifyStream(invarianceCsv, "phase-partition-invariance.csv");
            verifyStream(tempoCsv, "tempo-ramp-analysis.csv");
            verifyStream(edgeCsv, "transport-edge-cases.csv");
        }

        std::cout << "host_phase_convergence_test passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "host_phase_convergence_test failed: " << e.what() << "\n";
        return 1;
    }
}
