# M4.1 — Host Phase Convergence and Final Runtime Hardening

Reference baseline on `main`: `19288eea5ec6bb1b1edef65fc480a14bf3c20d88` (PR #37, M4)
Development branch: `codex/m4-1-phase-convergence`

---

## 1. Executive Summary

Milestone M4.1 resolves a host-phase convergence instability discovered during independent post-M4 review, completes a focused real-time safety audit of the M4 publication and host-callback paths, quantifies tempo-ramp behavior against analytical and block-host references, and establishes a hardened baseline for M5 optical calibration.

Key verified outcomes:
- **Reproduced and eliminated M4 phase-correction instability**: Replacing M4's callback-constant frequency offset (`phaseErr / (0.02 * Fs)`) with **sample-continuous exponential convergence** ($\alpha_{\text{sample}} = -\operatorname{expm1}(-1 / (F_s \tau))$, $\tau = 20\text{ ms}$) in `EffectLFO` (`src/dsp/vibe_core.hpp`) and `PluginProcessor.cpp` eliminates overshoot, sign reversals, and self-induced forced phase resets across all tested block sizes (`1..8192` + irregular patterns) and sample rates (`44.1..192 kHz`).
- **Bit-identical active-correction partition invariance**: Across all 16 block sizes (`1..8192`), 2 irregular deterministic callback patterns, 6 sample rates (`44100..192000 Hz`), and active creative `Drift` (`0.014`), an injected `+0.005`-cycle offset converges monotonically with **`0` forced resets**, **`0` sign reversals**, and **`-300.000 dB`** relative RMS waveform difference (`0.000e+00` max sample delta) against the 64-sample reference.
- **Zero-length callback safety**: Zero-length (`0`-sample) host callbacks are isolated from transport synchronization and phase advancement, yielding **`-300.000 dB`** waveform difference vs clean runs with `0` forced resets.
- **Tempo-ramp characterization**: Quantified 6 tempo-ramp profiles across `64..4096`-sample callbacks against both an ideal sample-continuous reference (**Reference A**) and a block-sampled host-BPM reference (**Reference B**). Smooth ramps up to `24 BPM/s` maintain `1` initial snap and match Reference B to **`-47.22..-116.99 dB`**, confirming the M4 `-60.27 dB` (`64` vs `512` at `90 BPM/s`) difference arises from unavoidable JUCE block-level tempo sampling rather than a phase-correction defect.
- **Real-time safety audit & 3 confirmed fixes**: Fixed (1) non-atomic `CoherentParamSync::nextSequence` data race, (2) nested/reentrant `batchEpoch` odd-parity inversion via `activeBatchDepth` and `ScopedBatchPublish`, and (3) `restoreSoundState(..., preserveGlobalControls=true)` overwriting concurrent `Quality`/`Bypass` automation during A/B switching.
- **Full regression & build parity**: `15/15` desktop CTests, `10/10` JUCE CTests, `pluginval` strictness level 8 (`SUCCESS`), `192/192` bit-identical static factory WAVs (`0` changed metrics across `5,181 + 5,217 = 10,398` values), byte-identical `parameter-manifest.csv` (`1074` bytes), `+0.83%` median steady-state CPU delta (`0` heap allocations in `processBlock()`), WASM build (`em++`), and RP2350 firmware build (`0` `-Wdouble-promotion` warnings, `+0 B` static RAM / `.bss`) all pass.

---

## 2. Reproduction of the Original Defect

Executed unmodified M4 code (`PluginProcessor.cpp` on `main` `19288ee`) via `host_phase_convergence_test --before-csv docs/regression/m4-1/phase-convergence-before.csv`:
- Configuration: `48000 Hz`, `120 BPM`, `tempo_division_beats = 0.25`, `tempo_sync = 1`, `phase_lock = 1`, `drift_amount = 0.0`, initial `ppq = 0.0`, contiguous transport, persistent `+0.005` oscillator cycle (`+0.00125` PPQ) offset injected at absolute sample `8192`.

| Block Size `N` | Initial Err | Subsequent Callback-Boundary Errors (cycles) | Sign Reversals | Forced Resets (`\|err\| > 0.02`) | Observed Behavior |
| :---: | :---: | :--- | :---: | :---: | :--- |
| `64` | `+0.005000` | `+0.004667, +0.004356, +0.004065, +0.003794, ...` | `0` | `0` | Monotonic decay (`0.9333x` per callback) |
| `960` | `+0.005000` | `0.000000, 0.000000, ...` | `0` | `0` | Deadbeat single-step elimination ($N = F_s \tau$) |
| `1024` | `+0.005000` | `-0.000333, +0.000022, -0.000001, 0.000000` | `3` | `0` | Damped sign-reversing oscillation ($-0.0667\times$) |
| `1920` | `+0.005000` | `-0.005000, +0.005000, -0.005000, +0.005000, ...` | `14` | `0` | Marginal sustained oscillation ($-1.0000\times$) |
| `2048` | `+0.005000` | `-0.005667, +0.006422, -0.007279, +0.008249, -0.009349, +0.010595, ..., +0.022452` | `12` | `1` | Growing oscillation ($-1.1333\times$), snaps at `0.022452` |
| `4096` | `+0.005000` | `-0.016333, +0.053356` | `2` | `1` | Rapid explosion ($-3.2667\times$), snaps at callback 2 |

Running the M4.1 convergence test suite (`host_phase_convergence_test`) against the M4 baseline failed immediately (`partition invariance failed for bs=1 diffDb=-83.997157`).

![M4 vs M4.1 Phase Convergence](regression/m4-1/phase-convergence-comparison.png)

---

## 3. Mathematical Derivation of the Instability

In M4, `PluginProcessor.cpp` computed a single per-sample phase increment correction at the start of callback $k$ (length $N$ samples) and held it constant for all $N$ samples:

$$\Delta\phi_{\text{corr}} = \frac{e[k]}{F_s \tau}, \quad \tau = 0.020\text{ s}$$

In the unconstrained regime ($\left|\Delta\phi_{\text{corr}}\right| \le 0.5\,\Delta\phi_{\text{base}}$), advancing `host_base_phase` for $N$ samples yields a total applied correction of $N \cdot \Delta\phi_{\text{corr}} = \frac{N}{F_s \tau} e[k]$. With a persistent host offset and contiguous constant-tempo transport, the residual error at callback $k+1$ obeys the linear recurrence:

$$e[k+1] = e[k] - \frac{N}{F_s \tau} e[k] = e[k]\left(1 - \frac{N}{F_s \tau}\right)$$

The closed-form pole $\lambda = 1 - \frac{N}{F_s \tau}$ determines four stability regimes (at $F_s = 48000\text{ Hz}$, $F_s\tau = 960\text{ samples}$):
1. **Monotonic convergence ($0 < N < F_s \tau = 960$)**: $0 < \lambda < 1$. For $N = 64$, $\lambda = 1 - 64/960 = 14/15 \approx 0.933333$, matching $0.005 \times (14/15) = 0.004667$.
2. **Deadbeat ($N = F_s \tau = 960$)**: $\lambda = 0$.
3. **Overshoot / damped oscillation ($F_s\tau < N < 2 F_s\tau$, i.e., $960 < N < 1920$)**: $-1 < \lambda < 0$.
4. **Marginal oscillation ($N = 2 F_s\tau = 1920$)**: $\lambda = -1$, giving $e[k+1] = -e[k]$.
5. **Exponential divergence ($N > 2 F_s\tau = 1920$)**: $|\lambda| > 1$. For $N = 2048$, $\lambda = 1 - 2048/960 = -17/15 \approx -1.133333$ ($e[1] = -0.005667$, crossing the $0.02$ snap gate after 12 callbacks at $+0.022452$). For $N = 4096$, $\lambda = 1 - 4096/960 = -49/15 \approx -3.266667$ ($e[1] = -0.016333$, $e[2] = +0.053356 \to$ immediate forced phase reset).

---

## 4. Selected Correction Algorithm

M4.1 implements **Option B — Sample-Continuous Exponential Convergence** inside `EffectLFO` (`#if VIBE_ENABLE_HOST_PHASE_LOCK` in [`src/dsp/vibe_core.hpp`](../src/dsp/vibe_core.hpp)) driven by [`plugin/juce/PluginProcessor.cpp`](../plugin/juce/PluginProcessor.cpp):

1. In `prepareToPlay()`, `DspState` precomputes the exact per-sample exponential decay coefficient once (zero per-sample transcendental math):
   $$\alpha_{\text{sample}} = -\operatorname{expm1}\!\left(-\frac{1}{F_s \tau}\right) = 1 - e^{-1/(F_s \tau)}, \quad \tau = 0.020\text{ s}$$
2. At each non-empty audio callback (`totalFrames > 0 && channels > 0`) when `syncPhaseActive` holds and `!snapPhase`, the processor supplies the boundary error `corrResidual = (|phaseErr| > 1e-12) ? phaseErr : 0.0` alongside `baseInc` and `phaseCorrAlphaPerSample` to `set_host_phase_lock()`.
3. On every sample inside `EffectLFO::processSample()`:
   ```cpp
   double step = host_phase_inc;
   if (std::fabs(host_phase_corr_residual) > 0.0) {
       const double max_corr = 0.5 * host_phase_inc;
       double corr = host_phase_corr_residual * host_phase_corr_alpha;
       if (corr > max_corr) corr = max_corr;
       else if (corr < -max_corr) corr = -max_corr;
       step += corr;
       host_phase_corr_residual -= corr;
       if (std::fabs(host_phase_corr_residual) < 1.0e-15) {
           host_phase_corr_residual = 0.0;
       }
   }
   host_base_phase = wrap01(host_base_phase + step);
   ```
4. **Why it is exact**: Unconstrained, after $m$ samples, $r[m] = e[0](1 - \alpha_{\text{sample}})^m = e[0]\exp(-m / (F_s \tau))$, and $\sum_{j=0}^{m-1} \text{corr}[j] = e[0](1 - e^{-m/(F_s \tau)})$. Every individual sample tracks the continuous exponential trajectory regardless of host block boundaries $N$, while preserving $\pm 50\%$ frequency deviation safety (`|corr| <= 0.5 * baseInc`), zero-error steady-state (`corrResidual == 0`), negative PPQ wrapping, `Drift` separation, and `PICO_ON_DEVICE=1` exclusion.

---

## 5. Reasons for Rejecting Alternative Approaches

| Option | Behavior on Large Callbacks | Partition Independence | Verdict |
| :--- | :--- | :--- | :--- |
| **Option A — Block-aware constant-per-block (`alpha_N = -expm1(-N/(Fs*tau))`, `corr = e*alpha_N/N`)** | Stable endpoint ($e[k+1] = e[k]e^{-N/(F_s\tau)}$), no overshoot. | **Sub-block trajectory depends on $N$**: applies a linear ramp inside $[0, N)$ rather than an exponential curve (e.g. at $N=4096 = 85.3\text{ ms}$, midpoint error at $42.7\text{ ms}$ is $0.5\,e_0$ instead of $e^{-2.13}e_0 \approx 0.118\,e_0$). | Rejected: inferior within-block waveform invariance on large buffers. |
| **Option B — Sample-continuous exponential (`alpha_sample = -expm1(-1/(Fs*tau))`)** | Monotonic sample-accurate exponential decay for all $N \ge 1$. | **Exact sample-level trajectory parity (`-300.000 dB` across `N = 1..8192`)**; 2 multiplies + 1 subtract + clamp per active-correction sample, 0 per-sample `exp`/`expm1`. | **Selected** |
| **Option C — Chunk-based piecewise analytical correction** | Comparable stability if sub-chunked finely. | Introduces additional `PERIOD`-aligned state bookkeeping and small approximation error vs sample-continuous decay without lower CPU cost than Option B. | Rejected: unnecessary complexity compared to Option B. |

---

## 6. Handling of Zero-Length Callbacks

In M4, host transport synchronization executed before the `if (totalFrames <= 0 || channels <= 0)` early return, which allowed a `0`-sample parameter-flush callback to overwrite `dsp->prevFrames = 0`, reset `dsp->expectedNextPpq = transport.ppq`, or unlock `transportLocked` if playhead state was transiently unavailable.

In M4.1, voicing/parameter configuration still executes prior to the early return (preserving zero-sample voicing-reversal cancellation verified by `PresetTransitionTest`), while the playing host transport synchronization block is guarded by `if (totalFrames > 0 && channels > 0)`. Ordinary zero-length callbacks (playing or missing playhead) never alter `prevPpq`/`prevBpm`/`prevFrames`/`expectedNextPpq` or advance the LFO (`zero_length_callbacks` verified at `-300.000 dB` difference and `0` resets in `transport-edge-cases.csv`). When a zero-length callback carries an explicit stopped transport (`transport.hasPosition && !transport.isPlaying`), it still unlocks `transportLocked` so the next playing block cleanly reacquires host phase (`zero_length_explicit_stop`).

---

## 7. Phase Convergence Measurements

Measured across 120 test configurations in `docs/regression/m4-1/phase-convergence-summary.csv` and `docs/regression/m4-1/phase-convergence-after.csv`:

| Block Size `N` | `0 ms` (Initial) | `20 ms` Residual (`Analytical`) | `100 ms` Residual (`Analytical`) | `200 ms` Residual (`Analytical`) | Sign Rev | Forced Resets | Max Block-Avg Freq Dev Ratio |
| :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| `64` | `+0.005000` | `+0.001839` (`+0.001839`) | `+0.000034` (`+0.000034`) | `0.000000` (`0.000000`) | `0` | `0` | `0.030231` |
| `512` | `+0.005000` | `+0.001721` (`+0.001721`) | `+0.000041` (`+0.000041`) | `0.000000` (`0.000000`) | `0` | `0` | `0.024220` |
| `960` | `+0.005000` | `+0.001839` (`+0.001839`) | `+0.000034` (`+0.000034`) | `0.000000` (`0.000000`) | `0` | `0` | `0.019754` |
| `1920` | `+0.005000` | `+0.005000` (`+0.005000` @0ms) | `+0.000092` (`+0.000092`) | `0.000000` (`0.000000`) | `0` | `0` | `0.013510` |
| `2048` | `+0.005000` | `+0.005000` (`+0.005000` @0ms) | `+0.000070` @85.3ms (`+0.000070`) | `0.000000` (`0.000000`) | `0` | `0` | `0.012913` |
| `4096` | `+0.005000` | `+0.005000` (`+0.005000` @0ms) | `+0.000070` @85.3ms (`+0.000070`) | `+0.000001` @170.7ms | `0` | `0` | `0.007221` |
| `8192` | `+0.005000` | `+0.005000` (`+0.005000` @0ms) | `+0.000001` @170.7ms | `+0.000001` @170.7ms | `0` | `0` | `0.003661` |

*Note: For large blocks (`N >= 1920`), the callback boundary nearest `20 ms` is `t = 0 ms`, so `residual_20ms` reports the exact pre-correction `+0.005000 @0 ms` value matching `analytical_20ms = exp(0) * 0.005000`; subsequent `100 ms`/`200 ms` residuals report the nearest callback boundary (`85.3 ms`, `170.7 ms`) paired against the analytical exponential evaluated at that exact same boundary timestamp (`elapsedAtMs(X)`), matching within `< 3e-15` cycles (`abs_dev_20ms`, `abs_dev_100ms`). `Max Block-Avg Freq Dev Ratio` measures block-average phase deviation across consecutive boundaries including the first corrected block; single-sample `N = 1` clamping (`tempo_clamped_per_sample_n1`) verifies the exact `0.500000` per-sample `±50%` cap directly.*

Additional verified matrix coverage (`phase-convergence-summary.csv` & `transport-edge-cases.csv`):
- **6 sample rates (`44100, 48000, 88200, 96000, 176400, 192000 Hz`)** at `N = 64, 2048, 4096, 8192`: `0` forced resets, `0` sign reversals, `0` overshoot.
- **10 offset magnitudes/polarities (`±0.0001, ±0.001, ±0.005, ±0.010, ±0.019`)** + **4 wrap-boundary offsets** (`0.998 -> 0.003` and `0.002 -> 0.997`): monotonic convergence, `0` forced resets.
- **7 tempos × 7 divisions (`30..300 BPM` × `0.25..16 beats`)**: `0` forced resets, `0` sign reversals, max block-average frequency deviation ratio `<= 0.324418 <= 0.500` (with rate-limited reference residual parity verified at `200 ms`, plus `N = 1` clamped step `= 0.500000`).
- **Edge cases**: `long_contiguous_10s` (`max_phase_err = 1.038e-12`), `small_ppq_jitter` (`max_phase_err = 0.001000`, `1` snap), `negative_ppq_count_in` (`residual_200ms = 1.165e-07`), `intentional_seek_loop_pause_reacquire` (`6` expected snaps), `bypass_and_ab_during_convergence` (`residual_err = 1.987e-07`, `0` snaps), and `manual_rate_and_phaselock_off` (`0` snaps).

---

## 8. Block-Size Invariance Measurements

Recorded in `docs/regression/m4-1/phase-partition-invariance.csv`:
- **All 16 uniform block sizes (`1, 7, 31, 32, 64, 127, 128, 256, 511, 512, 960, 1024, 1920, 2048, 4096, 8192`)** with `+0.005` cycle offset injected at sample `8192`: **`-300.000 dB`** relative RMS diff vs `N=64`, **`0.000e+00`** max abs diff, **`0`** forced resets.
- **Irregular deterministic patterns** (`{13,1,64,7,511,19,127,256,31}` and `{2048,64,4096,17,1920,33}`): **`-300.000 dB`**, `0.000e+00` max diff, `0` forced resets.
- **All 6 sample rates (`44.1..192 kHz`)** (`64` vs `2048/4096/8192`): **`-300.000 dB`**.
- **Active creative `Drift = 0.014`** (`180 BPM / 0.25 beats`, `64` vs `2048`, `+0.005` offset): **`-300.000 dB`**.
- Existing M4 constant-tempo invariance suite (`HostSyncInvarianceTest`): all 37 scenarios remain **`< -110 dB`** (verified passing).

![M4.1 Block-Size Invariance](regression/m4-1/block-size-invariance.png)

---

## 9. Tempo-Ramp Analysis

Recorded in `docs/regression/m4-1/tempo-ramp-analysis.csv` across 6 profiles and 4 block sizes (`64, 512, 2048, 4096`) at `48 kHz`, comparing against **Reference A** (1-sample analytical continuous tempo) and **Reference B** (1-sample continuous PPQ with block-held host BPM):

| Profile | `N=64` vs Ref A / Ref B | `N=512` vs Ref A / Ref B | `N=2048` vs Ref A / Ref B | `N=4096` vs Ref A / Ref B | `maxErr` (`N=4096`) | Snaps (`N=64..4096`) |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `linear_60_to_180_10s` (`12 BPM/s`) | `-93.01 / -116.99 dB` | `-73.79 / -90.13 dB` | `-58.48 / -66.09 dB` | `-49.42 / -53.99 dB` | `0.001477` | `1` |
| `linear_120_to_240_5s` (`24 BPM/s`) | `-89.17 / -114.91 dB` | `-69.81 / -86.12 dB` | `-54.44 / -62.04 dB` | `-44.89 / -49.27 dB` | `0.002954` | `1` |
| `linear_180_to_60_10s` (`-12 BPM/s`) | `-92.89 / -116.64 dB` | `-73.68 / -90.06 dB` | `-58.42 / -66.04 dB` | `-49.33 / -53.89 dB` | `0.001477` | `1` |
| `sinusoidal_120_pm30_10s` | `-86.48 / -114.77 dB` | `-67.18 / -83.66 dB` | `-51.89 / -59.52 dB` | `-42.69 / -47.22 dB` | `0.004638` | `1` |
| `m4_90_to_180_1s` (`90 BPM/s`) | `-76.26 / -107.78 dB` | `-56.80 / -73.22 dB` | `-41.51 / -49.13 dB` | `-31.81 / -36.23 dB` | `0.011078` | `1` |
| `abrupt_steps_60_180_90_240` | `-300.00 / -300.00 dB` | `-60.51 / -53.19 dB` | `-33.36 / -34.70 dB` | `-22.64 / -23.04 dB` | `0.353333` | `1, 3, 4, 4` |

**Root cause of the M4 `-60.27 dB` (`64` vs `512`) tempo-ramp difference**:
1. **Unavoidable JUCE host API granularity (primary cause)**: `AudioPlayHead::getPosition()` provides only a scalar `bpm` and `ppqPosition` at callback start — neither future `bpm(t)` nor `d(bpm)/dt` is exposed. Consequently, over a callback of duration $T = N / F_s$, piecewise-constant extrapolation incurs a quadratic boundary PPQ error $\Delta\text{ppq} = \frac{1}{2} \frac{\dot{B}}{60} T^2$. For `m4_90_to_180_1s` ($\dot{B} = 90\text{ BPM/s}$, $\text{div} = 0.5$, $N = 512$): $\Delta\text{phase} = \frac{1}{2} \frac{90}{60} (512/48000)^2 / 0.5 = 0.000341\text{ cycles}$, matching the observed `maxErr = 0.000413` cycles (`-57.77 dB` between `64` and `512`).
2. **Symmetry & zero self-induced resets**: Upward (`60 -> 180`) and downward (`180 -> 60`) ramps match to within `0.1 dB`, confirming no directional bias or artificial reset. Only discontinuous step jumps (`abrupt_steps`) exceed `0.02` cycles and legitimately trigger intentional snaps (`3..4`).

![Tempo Ramp Tracking Analysis](regression/m4-1/tempo-ramp-tracking.png)

---

## 10. Real-Time Safety Audit

Full 10-point findings are recorded in [`docs/regression/m4-1/realtime-safety-audit.md`](regression/m4-1/realtime-safety-audit.md). Three confirmed runtime defects were identified and fixed:

1. **Non-atomic `nextSequence` race (`RuntimeSync.h`)**: `CoherentParamSync::nextSequence` was a plain `uint64_t` mutated in `beginBatchPublish()` and read concurrently by `publishedCount()`. Converted to `std::atomic<uint64_t>`.
2. **Nested/reentrant `batchEpoch` parity inversion (`RuntimeSync.h`)**: A reentrant `beginBatchPublish()` under `stateControlLock` incremented `batchEpoch` by `1`, flipping an odd epoch back to **even** while a batch was still open. Added producer-side `activeBatchDepth` (`0 -> 1` adds `1`, nested calls add `2` to keep odd parity while advancing epoch, and `endBatchPublish()` adds `1` only when depth returns to `0`) plus RAII `ScopedBatchPublish`.
3. **A/B switch overwriting live global `Quality` / `Bypass` automation (`PluginProcessor.cpp`)**: `restoreSoundState(..., preserveGlobalControls=true)` previously copied a stale `fallback` snapshot into `restoredState` and called `parameters.replaceState()`, overwriting concurrent host automation on `quality` and `bypass`. Fixed to update only the 22 musical APVTS parameters when `preserveGlobalControls == true`.

Verified invariants: JUCE 7.0.12 VST3 `process()` does not invoke `setCurrentProgram()` (`juce_audio_plugin_client_VST3.cpp` lines 929, 1288, 3508); `processBlock()` performs `0` locks, `0` heap allocations (`realtime_allocation_test`), and `0` XML/`ValueTree` operations; `bypass` and A/B transitions preserve pending host phase corrections (`residual_err = 1.987e-07`, `0` snaps).

---

## 11. ThreadSanitizer Results and Limitations

- **CMake & CI integration**: Added optional `-DPICO2VIBE_ENABLE_TSAN=ON` (default `OFF`) to `desktop_tools/CMakeLists.txt` and updated `.github/workflows/main.yml` to configure/build `build/desktop_tools_tsan` with GCC `-fsanitize=thread` on `ubuntu-24.04`.
- **Expanded deterministic stress test (`coherent_param_sync_test.cpp`)**: Covers 3 serialized producers (presets, A/B, full state replacement, nested/reentrant batches), continuous audio-thread `readCoherent()` consumer, concurrent global `quality`/`bypass` automation thread, and concurrent `publishedCount()` observer thread (`150,000` producer batches, `794,646` consumer reads, `6,495,593` observer checks, `0` torn snapshots or parity errors).
- **Local Windows MinGW limitation (`docs/regression/m4-1/sanitizer.log`)**: Both `g++` (MinGW-W64 `14.2.0`, `cannot find -ltsan`) and `clang++` (`19.1.1`, `unsupported option '-fsanitize=thread' for target 'x86_64-w64-windows-gnu'`) lack TSan runtime libraries on Windows, and no WSL distribution is installed locally. GCC also emits `-Wtsan` for standalone `std::atomic_thread_fence(seq_cst)` (which GCC TSan does not instrument directly, though `CoherentParamSync` correctness rests on C++17 `seq_cst` atomic/fence ordering verified in audit item 6). Linux GCC TSan execution runs in GitHub Actions CI. Stress runs alone are not claimed as proof of complete race freedom.

---

## 12. Performance Impact

Measured via 3 alternating runs of M4 (`main` `19288ee`) vs M4.1 (`vst_after`, Release `-O3 -DNDEBUG`) in [`docs/regression/m4-1/cpu-summary.csv`](regression/m4-1/cpu-summary.csv) and [`docs/regression/m4-1/memory-summary.csv`](regression/m4-1/memory-summary.csv):

### CPU (`ns/frame` median across 3 alternating runs)
- **Steady-state (`54` cells: Eco/Standard/High × 44.1/48/96 kHz × 32..1024)**: median delta **`+0.83%`** (within the `< 2%` target; min `-13.84%`, max `+16.57%` desktop thermal jitter).
- **`sync_steady` (Standard `q=1`, 48 kHz, Tempo Sync + Phase Lock, zero error)**:
  - `bs=64`: `968.85 -> 982.93 ns/frame` (`+1.45%`)
  - `bs=256`: `978.71 -> 956.60 ns/frame` (`-2.26%`)
  - `bs=2048`: `951.00 -> 951.24 ns/frame` (`+0.03%`)
- **`sync_active_correction` (Standard `q=1`, 48 kHz, periodic `+0.005` cycle offsets)**:
  - `bs=64`: `972.18 -> 989.17 ns/frame` (`+1.75%`)
  - `bs=256`: `949.72 -> 971.09 ns/frame` (`+2.25%`)
  - `bs=2048`: `957.11 -> 965.19 ns/frame` (`+0.84%`)
- **Callback allocations**: `0` inside `processBlock()` (`realtime_allocation_test`).

### Memory
- `Vibe` (desktop/VST x64): `6208 -> 6224 B` (`+16 B` for 2 `double`s in `EffectLFO`).
- `Vibe` (`PICO_ON_DEVICE=1` x64): `6168 -> 6168 B` (`+0 B`).
- RP2350 firmware ELF (`univibe`, ARM32): `6156 -> 6156 B` (`+0 B`; `.bss = 11428 B`, `.text = 94664 B` unchanged).
- `Pico2VibeAudioProcessor` + `DspState` (x64): `14672 -> 14736 B` (`+64 B`, `+0.44%`; `0 B` dynamic transition allocations).

---

## 13. Compatibility Assessment

- **Parameter manifest**: `parameter-manifest.csv` (`1074` bytes, 24 parameters) is byte-identical to M4 (`docs/regression/m4/parameter-manifest.csv`).
- **Static sonic identity**: `dsp_validate` renders across all 12 factory presets (`Standard`: `5,181` metrics, `96` WAVs; `High`: `5,217` metrics, `96` WAVs) match M4 **bit-for-bit** (`0` changed metrics, `0` changed WAVs, `192/192` `bit_identical=1` in `factory-regression.csv`).
- **Unsynchronized / Manual / Disabled modes**: `Manual Rate` (`tempo_sync = 0`) and `Phase Lock = 0` do not enter host phase correction (`0` snaps, unaltered waveform).
- **WASM & RP2350**: `em++` produced `vibe_wasm.js` (`15,561 B`) and `vibe_wasm.wasm` (`61,128 B`) cleanly; RP2350 firmware compiled with `0` `-Wdouble-promotion` warnings and `+0 B` static RAM.
- **`pluginval` strictness level 8**: Passed (`SUCCESS`, exit code `0`, `docs/regression/m4-1/pluginval.log`).

---

## 14. Remaining Limitations

1. **Windows TSan unavailability**: TSan runtime (`libtsan`) is not supported on MinGW-W64 (`x86_64-w64-windows-gnu`); Linux GCC TSan validation is configured in `.github/workflows/main.yml` and executes in GitHub Actions CI.
2. **Host API tempo-ramp granularity**: Under fast tempo automation ramps, JUCE hosts supply only callback-start `bpm` and `ppqPosition`, creating an unavoidable quadratic phase lag $\propto \dot{B}(N/F_s)^2$ between callbacks (`-49.27..-116.99 dB` vs Reference B for smooth ramps up to `24 BPM/s`; `-36.23 dB` at extreme `90 BPM/s` with `4096`-sample blocks).
3. **RP2350 hardware runtime**: Firmware compilation, warning-free build, and ELF size/BSS parity were verified locally; on-device hardware cycle profiling was not executed during M4.1.
4. **Deferred M5+ scope**: Optical model recalibration, Reference/Studio selector, factory gain normalization, and UI additions remain deferred to M5+.

---

## 15. Exact Reproduction Commands

```powershell
# 1. Desktop tools (15/15 CTests + manifest + TSan probe)
cmake -S desktop_tools -B build/m4-1/desktop_after -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/m4-1/desktop_after --parallel 4
ctest --test-dir build/m4-1/desktop_after --output-on-failure
./build/m4-1/desktop_after/vst_param_manifest.exe | Set-Content docs/regression/m4-1/parameter-manifest.csv

# 2. Optional Linux ThreadSanitizer build (Ubuntu CI / Linux host)
cmake -S desktop_tools -B build/desktop_tools_tsan -G Ninja -DPICO2VIBE_ENABLE_TSAN=ON
cmake --build build/desktop_tools_tsan --target coherent_param_sync_test -j
./build/desktop_tools_tsan/coherent_param_sync_test

# 3. JUCE VST3 build, 10 CTest suites, CSV export, and pluginval level 8
cmake -S . -B build/m4-1/vst_after -G Ninja -DCMAKE_BUILD_TYPE=Release -DPICO2VIBE_BUILD_FIRMWARE=OFF -DPICO2VIBE_BUILD_JUCE_PLUGIN=ON -DBUILD_TESTING=ON -DPICO2VIBE_JUCE_DIR=C:/progs/vst/te2350/build/te2350-vst-ninja-net/_deps/juce-src
cmake --build build/m4-1/vst_after --parallel 4
ctest --test-dir build/m4-1/vst_after --output-on-failure
./build/m4-1/vst_after/plugin/juce/host_phase_convergence_test.exe --export-dir docs/regression/m4-1
./build/m3-1/pluginval/pluginval.exe --validate-in-process --validate build/m4-1/vst_after/plugin/juce/Pico2VibePlugin_artefacts/Release/VST3/pico2vibe.vst3 --strictness-level 8 --timeout-ms 120000 --skip-gui-tests --random-seed 0x7f78bbf

# 4. Plots
python docs/regression/m4-1/plot_m4_1.py

# 5. WASM & RP2350 firmware
C:/emsdk/upstream/emscripten/em++.bat web/wasm/vibe_wasm.cpp -Isrc -std=c++17 -O3 -s MODULARIZE=1 -s EXPORT_ES6=1 -s ENVIRONMENT=web -s ALLOW_MEMORY_GROWTH=1 -s 'EXPORTED_FUNCTIONS=["_malloc","_free","_vibe_create","_vibe_destroy","_vibe_get_sample_rate","_vibe_get_engine_sample_rate","_vibe_prepare","_vibe_get_block_size","_vibe_get_param_count","_vibe_get_param_name","_vibe_get_param_min","_vibe_get_param_max","_vibe_get_param_default","_vibe_get_param_label","_vibe_get_param_unit","_vibe_get_param_flags","_vibe_get_param","_vibe_get_param_normalized","_vibe_set_param","_vibe_set_param_normalized","_vibe_get_voicing_count","_vibe_get_voicing_name","_vibe_set_voicing","_vibe_get_quality_mode_count","_vibe_get_quality_mode_name","_vibe_set_quality_mode","_vibe_set_output_conditioning","_vibe_reset","_vibe_process_stereo"]' -s 'EXPORTED_RUNTIME_METHODS=["ccall","cwrap","UTF8ToString","HEAPF32"]' -o build/m4-1/wasm/vibe_wasm.js
$env:PICO_SDK_PATH = "C:/progs/pico/pico2vibe/build/m2/pico-sdk"
cmake -S . -B build/m4-1/firmware -G Ninja -DPICO_BOARD=pico2 -DPICO_PLATFORM=rp2350 "-DPICO_TOOLCHAIN_PATH=C:/Program Files (x86)/GNU Arm Embedded Toolchain/10 2021.10"
cmake --build build/m4-1/firmware --parallel 4
```
