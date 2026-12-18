// Shared platform-neutral Univibe DSP core.
#pragma once

#include <cmath>
#include <cstdint>
#include "optical_model.hpp"
#include "nonlinear_transfer.hpp"
#if defined(VIBE_DESKTOP_ANALYSIS)
#include "nonlinear_aa.hpp"
#endif

#define SAMPLE_RATE     44100.0f
#define SAMPLE_RATE_HZ  44100u
#define SLOT_BITS       32u
#define CHANNELS        2u
#define PERIOD          32
#define DMA_WORDS_PER_BLOCK   (PERIOD * CHANNELS)

#define cSAMPLE_RATE    (1.0f / SAMPLE_RATE)
#define fSAMPLE_RATE    SAMPLE_RATE
#define fPERIOD         ((float)PERIOD)

#define AUDIO_SYS_CLOCK_HZ 135475200u

constexpr float kDefaultVibeSampleRateHz = SAMPLE_RATE;
constexpr float kMinVibeSampleRateHz = 8000.0f;
constexpr float kMaxVibeSampleRateHz = 384000.0f;

// DSP diagnostic/mitigation toggles for time-varying IIR coefficient modulation.
#ifndef VIBE_DIAG_FREEZE_MODULATION
#define VIBE_DIAG_FREEZE_MODULATION 0
#endif

#ifndef VIBE_DIAG_DISABLE_FEEDBACK
#define VIBE_DIAG_DISABLE_FEEDBACK 0
#endif

#ifndef VIBE_LIMIT_470PF_STAGE
#define VIBE_LIMIT_470PF_STAGE 1
#endif

#ifndef VIBE_COEFF_UPDATE_PER_SAMPLE
#define VIBE_COEFF_UPDATE_PER_SAMPLE 0
#endif

#ifndef VIBE_LDR_COEFF_SMOOTH_TAU_SEC
#define VIBE_LDR_COEFF_SMOOTH_TAU_SEC 0.0015f
#endif

#ifndef VIBE_470PF_MAX_CORNER_HZ
#define VIBE_470PF_MAX_CORNER_HZ 15000.0f
#endif

// Desktop/host transport phase lock uses double accumulation; disabled on MCU
// firmware by default to preserve zero double-precision RAM/cycle overhead.
#ifndef VIBE_ENABLE_HOST_PHASE_LOCK
#if defined(PICO_ON_DEVICE)
#define VIBE_ENABLE_HOST_PHASE_LOCK 0
#else
#define VIBE_ENABLE_HOST_PHASE_LOCK 1
#endif
#endif

// Embedded build defaults; each safety stage also has an independent runtime switch.
#ifndef ENABLE_OUTPUT_DC_BLOCKER
#define ENABLE_OUTPUT_DC_BLOCKER 1
#endif

#ifndef ENABLE_OUTPUT_AUTO_HEADROOM
#define ENABLE_OUTPUT_AUTO_HEADROOM 1
#endif

#ifndef ENABLE_OUTPUT_SOFT_LIMITER
#define ENABLE_OUTPUT_SOFT_LIMITER 1
#endif

// TPDF belongs only to embedded float_to_pcm24(), never floating-point output.
#ifndef ENABLE_TPDF_DITHER
#define ENABLE_TPDF_DITHER 1
#endif

static inline float fast_soft_clip(float x) {
    return x / (1.0f + fabsf(x));
}

static inline float clampf(float v, float lo, float hi) {
    if (!std::isfinite(v)) {
        return lo;
    }
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

static inline float zap_denormal(float x) {
    return (std::fabs(x) < 1.0e-20f) ? 0.0f : x;
}

static inline float noise_bipolar(uint32_t &state) {
    state = state * 1664525u + 1013904223u;
    const float uni = (float)((state >> 8) & 0x00FFFFFFu) * (1.0f / 16777215.0f);
    return uni * 2.0f - 1.0f;
}

static inline float fast_sqrt01(float v) {
    return sqrtf(clampf(v, 0.0f, 1.0f));
}

static inline float lerpf(float a, float b, float t) {
    return a + (b - a) * t;
}

constexpr float kLfoRateMinHz = 0.02f;
constexpr float kLfoRateMaxHz = 12.0f;
constexpr float kSyncedLfoRateMaxHz = 20.0f;

static inline float map_lfo_rate_normalized(float n) {
    n = clampf(n, 0.0f, 1.0f);
    return kLfoRateMinHz * powf(kLfoRateMaxHz / kLfoRateMinHz, n);
}

static inline float unmap_lfo_rate_normalized(float hz) {
    hz = clampf(hz, kLfoRateMinHz, kLfoRateMaxHz);
    return clampf(logf(hz / kLfoRateMinHz) / logf(kLfoRateMaxHz / kLfoRateMinHz), 0.0f, 1.0f);
}

static inline float tempo_synced_lfo_rate_hz(float manual_hz, float tempo_sync, float bpm, float division_beats) {
    if (tempo_sync < 0.5f) {
        return clampf(manual_hz, kLfoRateMinHz, kLfoRateMaxHz);
    }
    const float safe_bpm = clampf(bpm, 30.0f, 300.0f);
    const float safe_division = clampf(division_beats, 0.25f, 16.0f);
    return clampf(safe_bpm / (60.0f * safe_division), kLfoRateMinHz, kSyncedLfoRateMaxHz);
}

// Keeps low/mid feedback behavior familiar while giving the top of the knob
// more useful sustain range for audible repeats.
// Studio creative feedback mapping; distinct from circuit feedback topology.
static inline float feedback_musical_gain(float knob) {
    const float k = clampf(knob, 0.0f, 0.65f);
    const float normalized = k * (1.0f / 0.65f);
    const float shaped = normalized * normalized * (3.0f - 2.0f * normalized);
    const float boosted = k + 0.10f * shaped * k;
    return clampf(boosted, 0.0f, 0.70f);
}

constexpr float kPi = 3.14159265358979323846f;
struct VibeOutputDcBlocker {
    float x1 = 0.0f;
    float y1 = 0.0f;
};

// Studio safety chain, separate from circuit gain and musical output trim.
struct VibeOutputConditionerConfig {
    bool dc_blocker = ENABLE_OUTPUT_DC_BLOCKER != 0;
    bool auto_headroom = ENABLE_OUTPUT_AUTO_HEADROOM != 0;
    bool soft_limiter = ENABLE_OUTPUT_SOFT_LIMITER != 0;
};

class VibeOutputConditioner {
public:
    // Configure at prepare/reset boundaries; reset histories after changing stages.
    void configure(VibeOutputConditionerConfig next) { config = next; }
    VibeOutputConditionerConfig configuration() const { return config; }
    void reset(float sample_rate_hz = kDefaultVibeSampleRateHz, uint32_t seed = 0xC001C0DEu) {
        dc_l = {};
        dc_r = {};
        env = 0.0f;
        trim = 1.0f;
        dither_rng = seed ? seed : 0xC001C0DEu;
        const float sr = clampf(sample_rate_hz, kMinVibeSampleRateHz, kMaxVibeSampleRateHz);
        dc_r_coef = expf(-2.0f * kPi * 8.0f * (1.0f / sr));
    }

    void process_frame(float in_l, float in_r, float *out_l, float *out_r) {
        float y_l = dc_block_sample(dc_l, in_l);
        float y_r = dc_block_sample(dc_r, in_r);

        if (config.auto_headroom) {
            const float abs_y = fmaxf(fabsf(y_l), fabsf(y_r));
            const float env_attack = 0.14f;
            const float env_release = 0.003f;
            env += (abs_y > env ? env_attack : env_release) * (abs_y - env);
            const float target = (env > 0.92f) ? (0.92f / (env + 1e-12f)) : 1.0f;
            const float trim_attack = 0.20f;
            const float trim_release = 0.0015f;
            trim += (target < trim ? trim_attack : trim_release) * (target - trim);
            y_l *= trim;
            y_r *= trim;
        }

        if (config.soft_limiter) {
            const float limit_drive = 1.25f;
            y_l = soft_clip_cubic(y_l * limit_drive) * (1.0f / limit_drive);
            y_r = soft_clip_cubic(y_r * limit_drive) * (1.0f / limit_drive);
        }
        *out_l = y_l;
        *out_r = y_r;
    }

    uint32_t &dither_rng_state() { return dither_rng; }

private:
    float dc_block_sample(VibeOutputDcBlocker &s, float x) {
        if (!config.dc_blocker) return x;
        const float y = (x - s.x1) + dc_r_coef * s.y1;
        s.x1 = x;
        s.y1 = y;
        return y;
    }

    VibeOutputConditionerConfig config {};
    VibeOutputDcBlocker dc_l;
    VibeOutputDcBlocker dc_r;
    float env = 0.0f;
    float trim = 1.0f;
    float dc_r_coef = 0.99886f;
    uint32_t dither_rng = 0xC001C0DEu;
};

struct ParamRamp {
    float value = 0.0f;
    float step = 0.0f;

    void begin(float current, float target, int samples) {
        value = current;
        step = (samples > 0) ? ((target - current) / (float)samples) : 0.0f;
    }

    float tick() {
        const float out = value;
        value += step;
        return out;
    }
};

struct VibeUserParams {
    float depth = 0.85f;
    float feedback = 0.42f;
    float mix = 0.50f;
    float input_drive = 2.3f;
    float output_gain = 1.0f;
    float stereo_width = 0.75f;
    float sweep_min = 0.58f;
    float sweep_max = 0.98f;
    float lfo_rate_hz = 1.20f;
    float drift_amount = 0.018f;
    float drift_rate_hz = 0.08f;
    float noise_amount = 0.0f;
    float lamp_lag = 1.0f;
    float tempo_sync = 0.0f;
    float tempo_bpm = 120.0f;
    float tempo_division_beats = 1.0f;
    float pre_hpf_hz = 22.0f;
    float tone_tilt = 0.0f;
    float sat_asymmetry = 0.04f;
    float sat_out_trim = 0.82f;
};

// Physical optical/circuit model parameters: LDR/lamp inertia, phase cells, mismatch and transistor trim.
struct VibeTuningParams {
    float lamp_attack_sec = 0.010f;
    float lamp_release_sec = 0.040f;
    float ldr_dark_ohms = 1000000.0f;
    float ldr_curve = 7.6009f;
    float ldr_min_ohms = 3900.0f;
    float ldr_max_ohms = 1000000.0f;
    float emitter_fb_scale = 12500.0f;
    float emitter_fb_min = 0.01f;
    float emitter_fb_max = 2.50f;
    float stage_state_limit = 6.0f;
    float bjt_gain_trim = 0.35f;
    float lfo_shape_smoothing = 0.20f;
    float stereo_phase_offset = 0.25f;
    float control_smoothing_hz = 18.0f;
    float lamp_hysteresis = 0.020f;
    float stage_time_spread = 0.012f;
    float feedback_sat = 0.55f;
    float gain_comp_depth = 0.18f;
    float tilt_hz = 850.0f;
    float pre_hpf_hz_min = 8.0f;
    float pre_hpf_hz_max = 160.0f;
};

static inline float ldr_resistance_from_brightness(float brightness, const VibeTuningParams &tuning, float curve_scale) {
    static constexpr float kLdrCurveLut[256] = {
    1.00000000e+00f, 9.70632410e-01f, 9.42127275e-01f, 9.14459267e-01f, 8.87603802e-01f, 8.61537018e-01f, 8.36235752e-01f, 8.11677523e-01f,
    7.87840510e-01f, 7.64703533e-01f, 7.42246033e-01f, 7.20448056e-01f, 6.99290233e-01f, 6.78753764e-01f, 6.58820401e-01f, 6.39472434e-01f,
    6.20692669e-01f, 6.02464422e-01f, 5.84771493e-01f, 5.67598164e-01f, 5.50929174e-01f, 5.34749711e-01f, 5.19045401e-01f, 5.03802289e-01f,
    4.89006829e-01f, 4.74645877e-01f, 4.60706672e-01f, 4.47176827e-01f, 4.34044321e-01f, 4.21297486e-01f, 4.08924994e-01f, 3.96915852e-01f,
    3.85259390e-01f, 3.73945250e-01f, 3.62963379e-01f, 3.52304020e-01f, 3.41957699e-01f, 3.31915226e-01f, 3.22167676e-01f, 3.12706387e-01f,
    3.03522954e-01f, 2.94609217e-01f, 2.85957254e-01f, 2.77559378e-01f, 2.69408128e-01f, 2.61496261e-01f, 2.53816746e-01f, 2.46362760e-01f,
    2.39127679e-01f, 2.32105076e-01f, 2.25288709e-01f, 2.18672522e-01f, 2.12250637e-01f, 2.06017348e-01f, 1.99967115e-01f, 1.94094562e-01f,
    1.88394473e-01f, 1.82861781e-01f, 1.77491571e-01f, 1.72279072e-01f, 1.67219650e-01f, 1.62308812e-01f, 1.57542194e-01f, 1.52915559e-01f,
    1.48424798e-01f, 1.44065919e-01f, 1.39835050e-01f, 1.35728432e-01f, 1.31742415e-01f, 1.27873457e-01f, 1.24118122e-01f, 1.20473072e-01f,
    1.16935068e-01f, 1.13500967e-01f, 1.10167717e-01f, 1.06932357e-01f, 1.03792011e-01f, 1.00743890e-01f, 9.77852847e-02f, 9.49135665e-02f,
    9.21261838e-02f, 8.94206598e-02f, 8.67945905e-02f, 8.42456426e-02f, 8.17715511e-02f, 7.93701177e-02f, 7.70392086e-02f, 7.47767527e-02f,
    7.25807397e-02f, 7.04492182e-02f, 6.83802945e-02f, 6.63721300e-02f, 6.44229405e-02f, 6.25309940e-02f, 6.06946094e-02f, 5.89121550e-02f,
    5.71820470e-02f, 5.55027480e-02f, 5.38727661e-02f, 5.22906528e-02f, 5.07550023e-02f, 4.92644502e-02f, 4.78176720e-02f, 4.64133822e-02f,
    4.50503331e-02f, 4.37273133e-02f, 4.24431475e-02f, 4.11966946e-02f, 3.99868469e-02f, 3.88125296e-02f, 3.76726991e-02f, 3.65663427e-02f,
    3.54924774e-02f, 3.44501488e-02f, 3.34384310e-02f, 3.24564249e-02f, 3.15032579e-02f, 3.05780831e-02f, 2.96800785e-02f, 2.88084461e-02f,
    2.79624115e-02f, 2.71412228e-02f, 2.63441505e-02f, 2.55704863e-02f, 2.48195428e-02f, 2.40906526e-02f, 2.33831682e-02f, 2.26964609e-02f,
    2.20299205e-02f, 2.13829549e-02f, 2.07549890e-02f, 2.01454650e-02f, 1.95538412e-02f, 1.89795920e-02f, 1.84222072e-02f, 1.78811913e-02f,
    1.73560638e-02f, 1.68463581e-02f, 1.63516211e-02f, 1.58714134e-02f, 1.54053083e-02f, 1.49528915e-02f, 1.45137611e-02f, 1.40875269e-02f,
    1.36738102e-02f, 1.32722433e-02f, 1.28824695e-02f, 1.25041424e-02f, 1.21369259e-02f, 1.17804936e-02f, 1.14345289e-02f, 1.10987244e-02f,
    1.07727816e-02f, 1.04564110e-02f, 1.01493314e-02f, 9.85126996e-03f, 9.56196190e-03f, 9.28115013e-03f, 9.00858511e-03f, 8.74402468e-03f,
    8.48723374e-03f, 8.23798414e-03f, 7.99605440e-03f, 7.76122955e-03f, 7.53330094e-03f, 7.31206605e-03f, 7.09732829e-03f, 6.88889686e-03f,
    6.68658656e-03f, 6.49021763e-03f, 6.29961558e-03f, 6.11461105e-03f, 5.93503966e-03f, 5.76074185e-03f, 5.59156274e-03f, 5.42735202e-03f,
    5.26796377e-03f, 5.11325637e-03f, 4.96309235e-03f, 4.81733829e-03f, 4.67586467e-03f, 4.53854580e-03f, 4.40525964e-03f, 4.27588778e-03f,
    4.15031526e-03f, 4.02843051e-03f, 3.91012521e-03f, 3.79529426e-03f, 3.68383561e-03f, 3.57565024e-03f, 3.47064201e-03f, 3.36871761e-03f,
    3.26978650e-03f, 3.17376075e-03f, 3.08055504e-03f, 2.99008656e-03f, 2.90227493e-03f, 2.81704211e-03f, 2.73431237e-03f, 2.65401220e-03f,
    2.57607026e-03f, 2.50041728e-03f, 2.42698605e-03f, 2.35571132e-03f, 2.28652976e-03f, 2.21937989e-03f, 2.15420205e-03f, 2.09093833e-03f,
    2.02953251e-03f, 1.96993003e-03f, 1.91207793e-03f, 1.85592481e-03f, 1.80142077e-03f, 1.74851738e-03f, 1.69716764e-03f, 1.64732592e-03f,
    1.59894793e-03f, 1.55199068e-03f, 1.50641245e-03f, 1.46217275e-03f, 1.41923226e-03f, 1.37755283e-03f, 1.33709742e-03f, 1.29783009e-03f,
    1.25971595e-03f, 1.22272113e-03f, 1.18681276e-03f, 1.15195893e-03f, 1.11812867e-03f, 1.08529192e-03f, 1.05341951e-03f, 1.02248312e-03f,
    9.92455257e-04f, 9.63309238e-04f, 9.35019167e-04f, 9.07559907e-04f, 8.80907060e-04f, 8.55036943e-04f, 8.29926568e-04f, 8.05553625e-04f,
    7.81896456e-04f, 7.58934041e-04f, 7.36645978e-04f, 7.15012460e-04f, 6.94014268e-04f, 6.73632741e-04f, 6.53849771e-04f, 6.34647779e-04f,
    6.16009703e-04f, 5.97918982e-04f, 5.80359543e-04f, 5.63315782e-04f, 5.46772555e-04f, 5.30715162e-04f, 5.15129337e-04f, 5.00001230e-04f,
    };

    const float x = clampf(brightness, 0.0f, 1.0f) * curve_scale;
    const float pos = clampf(x, 0.0f, 1.0f) * 255.0f;
    const int idx = (int)pos;
    const int idx2 = (idx < 255) ? (idx + 1) : 255;
    const float frac = pos - (float)idx;
    const float unit = lerpf(kLdrCurveLut[idx], kLdrCurveLut[idx2], frac);
    return clampf(tuning.ldr_dark_ohms * unit, tuning.ldr_min_ohms, tuning.ldr_max_ohms);
}

// Musical post-processing/voicing parameters: level behavior and stereo presentation.
struct VibeMusicalParams {
    float auto_level_amount = 0.65f;
    float stereo_width = 0.75f;
    float chorus_notch_depth = 0.78f;
    float chorus_stereo_focus = 0.55f;
    float mono_compat = 0.60f;
};

enum class LfoShape : uint8_t {
    Sine = 0,
    TriangleSmooth,
    BulbAsym,
};

enum class FeedbackProfile : uint8_t {
    ClassicFeedback = 0,
    ModernFeedback,
};

enum class VibeProfile : uint8_t {
    Classic = 0,
    Modern,
};

enum class VibeQualityMode : uint8_t {
    Eco = 0,
    Standard,
    High,
};

enum class ProcessingVariant : uint8_t {
    Studio = 0,
    Reference,
};

struct FeedbackProfileCoefs {
    float hp_fc_hz;
    float lp_fc_hz;
    float dry;
    float mid;
    float high;
};

static inline FeedbackProfileCoefs feedback_profile_coefs(FeedbackProfile profile) {
    switch (profile) {
        case FeedbackProfile::ModernFeedback:
            return {520.0f, 1550.0f, 0.78f, 0.40f, 0.18f};
        case FeedbackProfile::ClassicFeedback:
        default:
            return {330.0f, 1320.0f, 0.92f, 0.26f, 0.08f};
    }
}

enum class VibeVoicing : uint8_t {
    ClassicChorus = 0,
    ClassicVibrato,
    DeepThrob,
    ModernWide,
    VintageUniVibeChorus,
    DeepHendrixSwirl,
    TrowerLead,
    GentleCleanVibe,
    WideStereoDream,
    VintageVibrato,
    ShallowAlwaysOn,
    PsychedelicSlowSweep,
    FastRotaryVibe,
    BassSynthFriendly,
    LoFiLampDrift,
    ModernHiFiPhaseVibe,
};

static constexpr uint32_t kVibeVoicingCount = static_cast<uint32_t>(VibeVoicing::ModernHiFiPhaseVibe) + 1u;

struct VibePreset {
    VibeVoicing voicing = VibeVoicing::ClassicChorus;
    VibeProfile profile = VibeProfile::Classic;
    VibeUserParams user{};
    VibeTuningParams tuning{};
    VibeMusicalParams musical{};
    bool chorus_mode = true;
    LfoShape lfo_shape = LfoShape::Sine;
    FeedbackProfile feedback_profile = FeedbackProfile::ClassicFeedback;
    bool legacy_saturation = false;
};

struct VibeParams {
    VibeUserParams user;
    VibeTuningParams tuning;
    VibeMusicalParams musical;
    VibeProfile profile = VibeProfile::Classic;
    LfoShape lfo_shape = LfoShape::Sine;
    FeedbackProfile feedback_profile = FeedbackProfile::ClassicFeedback;
    bool legacy_saturation = false;
    VibeVoicing voicing = VibeVoicing::ClassicChorus;
};

enum class VibeParamId : uint8_t {
    Depth = 0,
    Feedback,
    Mix,
    InputDrive,
    OutputGain,
    SweepMin,
    SweepMax,
    LfoRateHz,
    DriftAmount,
    DriftRateHz,
    PreHpfHz,
    ToneTilt,
    SatAsymmetry,
    SatOutTrim,
    StereoWidth,
    LampLag,
    TempoSync,
    TempoBpm,
    TempoDivisionBeats,
    NoiseAmount,
};

struct VibeParamSpec {
    float min_value;
    float max_value;
    float default_value;
};

enum VibeParamFlags : uint8_t {
    VibeParamFlagNone = 0u,
    VibeParamFlagBoolean = 1u << 0u,
    VibeParamFlagLogScale = 1u << 1u,
    VibeParamFlagTempo = 1u << 2u,
    VibeParamFlagOutput = 1u << 3u,
};

struct VibeParamMetadata {
    const char *stable_name;
    const char *label;
    const char *unit;
    uint8_t flags;
};

static inline uint32_t vibe_param_count() {
    return static_cast<uint32_t>(VibeParamId::NoiseAmount) + 1u;
}

static inline VibeParamMetadata vibe_param_metadata(VibeParamId id) {
    switch (id) {
        case VibeParamId::Depth:              return {"depth", "Depth", "ratio", VibeParamFlagNone};
        case VibeParamId::Feedback:           return {"feedback", "Feedback", "ratio", VibeParamFlagNone};
        case VibeParamId::Mix:                return {"mix", "Mix", "ratio", VibeParamFlagNone};
        case VibeParamId::InputDrive:         return {"input_drive", "Input Drive", "x", VibeParamFlagNone};
        case VibeParamId::OutputGain:         return {"output_gain", "Output Gain", "x", VibeParamFlagOutput};
        case VibeParamId::SweepMin:           return {"sweep_min", "Sweep Min", "ratio", VibeParamFlagNone};
        case VibeParamId::SweepMax:           return {"sweep_max", "Sweep Max", "ratio", VibeParamFlagNone};
        case VibeParamId::LfoRateHz:          return {"lfo_rate_hz", "Rate", "Hz", VibeParamFlagLogScale};
        case VibeParamId::DriftAmount:        return {"drift_amount", "Drift Amount", "ratio", VibeParamFlagNone};
        case VibeParamId::DriftRateHz:        return {"drift_rate_hz", "Drift Rate", "Hz", VibeParamFlagLogScale};
        case VibeParamId::PreHpfHz:           return {"pre_hpf_hz", "Pre HPF", "Hz", VibeParamFlagLogScale};
        case VibeParamId::ToneTilt:           return {"tone_tilt", "Tone Tilt", "signed_ratio", VibeParamFlagNone};
        case VibeParamId::SatAsymmetry:       return {"sat_asymmetry", "Saturation Asymmetry", "signed_ratio", VibeParamFlagNone};
        case VibeParamId::SatOutTrim:         return {"sat_out_trim", "Saturation Trim", "x", VibeParamFlagOutput};
        case VibeParamId::StereoWidth:        return {"stereo_width", "Stereo Width", "ratio", VibeParamFlagNone};
        case VibeParamId::LampLag:            return {"lamp_lag", "Lamp Lag", "x", VibeParamFlagNone};
        case VibeParamId::TempoSync:          return {"tempo_sync", "Tempo Sync", "switch", static_cast<uint8_t>(VibeParamFlagBoolean | VibeParamFlagTempo)};
        case VibeParamId::TempoBpm:           return {"tempo_bpm", "Tempo BPM", "BPM", VibeParamFlagTempo};
        case VibeParamId::TempoDivisionBeats: return {"tempo_division_beats", "Tempo Division", "beats", VibeParamFlagTempo};
        case VibeParamId::NoiseAmount:        return {"noise_amount", "Noise", "ratio", VibeParamFlagNone};
        default:                              return {"unknown", "Unknown", "", VibeParamFlagNone};
    }
}

static inline VibeParamSpec vibe_param_spec(VibeParamId id) {
    switch (id) {
        case VibeParamId::Depth:      return {0.0f, 1.0f, 0.85f};
        case VibeParamId::Feedback:   return {0.0f, 0.65f, 0.30f};
        case VibeParamId::Mix:        return {0.0f, 1.0f, 0.50f};
        case VibeParamId::InputDrive: return {0.5f, 6.0f, 1.65f};
        case VibeParamId::OutputGain: return {0.25f, 2.0f, 1.0f};
        case VibeParamId::SweepMin:   return {0.0f, 1.0f, 0.58f};
        case VibeParamId::SweepMax:   return {0.0f, 1.0f, 0.98f};
        case VibeParamId::LfoRateHz:  return {kLfoRateMinHz, kLfoRateMaxHz, 1.20f};
        case VibeParamId::DriftAmount:return {0.0f, 0.05f, 0.018f};
        case VibeParamId::DriftRateHz:return {0.005f, 0.5f, 0.08f};
        case VibeParamId::PreHpfHz:   return {8.0f, 160.0f, 22.0f};
        case VibeParamId::ToneTilt:   return {-1.0f, 1.0f, 0.0f};
        case VibeParamId::SatAsymmetry:return {-0.25f, 0.25f, 0.04f};
        case VibeParamId::SatOutTrim: return {0.60f, 1.20f, 0.82f};
        case VibeParamId::StereoWidth:return {0.0f, 1.35f, 0.75f};
        case VibeParamId::LampLag:    return {0.35f, 2.50f, 1.0f};
        case VibeParamId::TempoSync:  return {0.0f, 1.0f, 0.0f};
        case VibeParamId::TempoBpm:   return {30.0f, 300.0f, 120.0f};
        case VibeParamId::TempoDivisionBeats:return {0.25f, 16.0f, 1.0f};
        case VibeParamId::NoiseAmount:return {0.0f, 1.0f, 0.0f};
        default:                      return {0.0f, 1.0f, 0.0f};
    }
}

static inline float *vibe_param_slot(VibeUserParams &params, VibeParamId id) {
    switch (id) {
        case VibeParamId::Depth:       return &params.depth;
        case VibeParamId::Feedback:    return &params.feedback;
        case VibeParamId::Mix:         return &params.mix;
        case VibeParamId::InputDrive:  return &params.input_drive;
        case VibeParamId::OutputGain:  return &params.output_gain;
        case VibeParamId::SweepMin:    return &params.sweep_min;
        case VibeParamId::SweepMax:    return &params.sweep_max;
        case VibeParamId::LfoRateHz:   return &params.lfo_rate_hz;
        case VibeParamId::DriftAmount: return &params.drift_amount;
        case VibeParamId::DriftRateHz: return &params.drift_rate_hz;
        case VibeParamId::NoiseAmount: return &params.noise_amount;
        case VibeParamId::PreHpfHz:    return &params.pre_hpf_hz;
        case VibeParamId::ToneTilt:    return &params.tone_tilt;
        case VibeParamId::SatAsymmetry:return &params.sat_asymmetry;
        case VibeParamId::SatOutTrim:  return &params.sat_out_trim;
        case VibeParamId::StereoWidth: return &params.stereo_width;
        case VibeParamId::LampLag:     return &params.lamp_lag;
        case VibeParamId::TempoSync:   return &params.tempo_sync;
        case VibeParamId::TempoBpm:    return &params.tempo_bpm;
        case VibeParamId::TempoDivisionBeats:return &params.tempo_division_beats;
        default:                       return nullptr;
    }
}

static inline const float *vibe_param_slot(const VibeUserParams &params, VibeParamId id) {
    switch (id) {
        case VibeParamId::Depth:       return &params.depth;
        case VibeParamId::Feedback:    return &params.feedback;
        case VibeParamId::Mix:         return &params.mix;
        case VibeParamId::InputDrive:  return &params.input_drive;
        case VibeParamId::OutputGain:  return &params.output_gain;
        case VibeParamId::SweepMin:    return &params.sweep_min;
        case VibeParamId::SweepMax:    return &params.sweep_max;
        case VibeParamId::LfoRateHz:   return &params.lfo_rate_hz;
        case VibeParamId::DriftAmount: return &params.drift_amount;
        case VibeParamId::DriftRateHz: return &params.drift_rate_hz;
        case VibeParamId::NoiseAmount: return &params.noise_amount;
        case VibeParamId::PreHpfHz:    return &params.pre_hpf_hz;
        case VibeParamId::ToneTilt:    return &params.tone_tilt;
        case VibeParamId::SatAsymmetry:return &params.sat_asymmetry;
        case VibeParamId::SatOutTrim:  return &params.sat_out_trim;
        case VibeParamId::StereoWidth: return &params.stereo_width;
        case VibeParamId::LampLag:     return &params.lamp_lag;
        case VibeParamId::TempoSync:   return &params.tempo_sync;
        case VibeParamId::TempoBpm:    return &params.tempo_bpm;
        case VibeParamId::TempoDivisionBeats:return &params.tempo_division_beats;
        default:                       return nullptr;
    }
}

static inline void sanitize_user_params(VibeUserParams *params) {
    params->depth = clampf(params->depth, 0.0f, 1.0f);
    params->feedback = clampf(params->feedback, 0.0f, 0.65f);
    params->mix = clampf(params->mix, 0.0f, 1.0f);
    params->input_drive = clampf(params->input_drive, 0.5f, 6.0f);
    params->output_gain = clampf(params->output_gain, 0.25f, 2.0f);
    params->stereo_width = clampf(params->stereo_width, 0.0f, 1.35f);
    params->sweep_min = clampf(params->sweep_min, 0.0f, 1.0f);
    // Clamp independently so sequential automation never discards a valid target;
    // optical evaluators clamp effective span >= 0 at runtime.
    params->sweep_max = clampf(params->sweep_max, 0.0f, 1.0f);
    params->lfo_rate_hz = clampf(params->lfo_rate_hz, kLfoRateMinHz, kLfoRateMaxHz);
    params->drift_amount = clampf(params->drift_amount, 0.0f, 0.05f);
    params->drift_rate_hz = clampf(params->drift_rate_hz, 0.005f, 0.5f);
    params->noise_amount = clampf(params->noise_amount, 0.0f, 1.0f);
    params->lamp_lag = clampf(params->lamp_lag, 0.35f, 2.50f);
    params->tempo_sync = clampf(params->tempo_sync, 0.0f, 1.0f);
    params->tempo_bpm = clampf(params->tempo_bpm, 30.0f, 300.0f);
    params->tempo_division_beats = clampf(params->tempo_division_beats, 0.25f, 16.0f);
    params->pre_hpf_hz = clampf(params->pre_hpf_hz, 8.0f, 160.0f);
    params->tone_tilt = clampf(params->tone_tilt, -1.0f, 1.0f);
    params->sat_asymmetry = clampf(params->sat_asymmetry, -0.25f, 0.25f);
    params->sat_out_trim = clampf(params->sat_out_trim, 0.60f, 1.20f);
}

static inline void apply_profile_to_preset(VibePreset *preset) {
    if (!preset) {
        return;
    }

    if (preset->profile == VibeProfile::Modern) {
        // Modern: cleaner sweep, lower irregularity, wider image, more stable spectral response.
        preset->tuning.stereo_phase_offset *= 1.08f;
        preset->tuning.lamp_attack_sec *= 0.86f;
        preset->tuning.lamp_release_sec *= 0.90f;
        preset->tuning.lamp_hysteresis *= 0.80f;
        preset->tuning.stage_time_spread *= 0.72f;
        preset->user.drift_amount *= 0.72f;
        preset->feedback_profile = FeedbackProfile::ModernFeedback;
    } else {
        // Classic: tighter stereo center, more lamp inertia, a touch more mismatch/time spread.
        preset->tuning.stereo_phase_offset *= 0.86f;
        preset->tuning.lamp_attack_sec *= 1.20f;
        preset->tuning.lamp_release_sec *= 1.24f;
        preset->tuning.lamp_hysteresis *= 1.16f;
        preset->tuning.stage_time_spread *= 1.20f;
        preset->user.drift_amount *= 1.10f;
        preset->feedback_profile = FeedbackProfile::ClassicFeedback;
    }
}

static VibePreset make_vibe_preset(VibeVoicing voicing) {
    VibePreset preset;
    preset.voicing = voicing;
    preset.user = VibeUserParams{};
    preset.tuning = VibeTuningParams{};
    preset.musical = VibeMusicalParams{};

    switch (voicing) {
        case VibeVoicing::ClassicVibrato:
            preset.profile = VibeProfile::Classic;
            preset.chorus_mode = false;
            preset.user.mix = 1.0f;
            preset.user.depth = 0.72f;
            preset.user.feedback = 0.25f;
            preset.user.lfo_rate_hz = 1.10f;
            preset.musical.auto_level_amount = 0.30f;
            preset.musical.stereo_width = 0.55f;
            preset.musical.chorus_notch_depth = 0.0f;
            preset.musical.chorus_stereo_focus = 0.0f;
            preset.lfo_shape = LfoShape::BulbAsym;
            break;
        case VibeVoicing::DeepThrob:
            preset.profile = VibeProfile::Classic;
            preset.chorus_mode = true;
            preset.user.depth = 0.95f;
            preset.user.feedback = 0.46f;
            preset.user.mix = 0.55f;
            preset.user.lfo_rate_hz = 0.65f;
            preset.user.sweep_min = 0.50f;
            preset.user.sweep_max = 1.0f;
            preset.user.pre_hpf_hz = 28.0f;
            preset.tuning.lamp_hysteresis = 0.032f;
            preset.feedback_profile = FeedbackProfile::ClassicFeedback;
            preset.musical.auto_level_amount = 0.30f;
            preset.musical.stereo_width = 0.62f;
            preset.musical.chorus_notch_depth = 1.05f;
            preset.musical.chorus_stereo_focus = 0.46f;
            preset.lfo_shape = LfoShape::BulbAsym;
            break;
        case VibeVoicing::ModernWide:
            preset.profile = VibeProfile::Modern;
            preset.chorus_mode = true;
            preset.user.depth = 0.82f;
            preset.user.feedback = 0.30f;
            preset.user.mix = 0.58f;
            preset.user.input_drive = 2.9f;
            preset.user.pre_hpf_hz = 35.0f;
            preset.user.tone_tilt = 0.14f;
            preset.user.sat_asymmetry = 0.12f;
            preset.user.lfo_rate_hz = 1.20f;
            preset.user.drift_amount = 0.022f;
            preset.tuning.stereo_phase_offset = 0.31f;
            preset.musical.auto_level_amount = 0.70f;
            preset.musical.stereo_width = 1.18f;
            preset.musical.chorus_notch_depth = 0.72f;
            preset.musical.chorus_stereo_focus = 0.88f;
            preset.musical.mono_compat = 0.84f;
            preset.feedback_profile = FeedbackProfile::ModernFeedback;
            preset.lfo_shape = LfoShape::Sine;
            break;

        case VibeVoicing::VintageUniVibeChorus:
            // Warm liquid chorus: classic mono-ish Uni-Vibe chew with softened highs.
            preset.profile = VibeProfile::Classic;
            preset.chorus_mode = true;
            preset.user.mix = 0.54f;
            preset.user.depth = 0.74f;
            preset.user.feedback = 0.30f;
            preset.user.input_drive = 1.70f;
            preset.user.output_gain = 0.98f;
            preset.user.sweep_min = 0.55f;
            preset.user.sweep_max = 0.96f;
            preset.user.lfo_rate_hz = 1.25f;
            preset.user.pre_hpf_hz = 20.0f;
            preset.user.tone_tilt = -0.16f;
            preset.user.sat_asymmetry = 0.045f;
            preset.user.sat_out_trim = 0.94f;
            preset.tuning.lamp_hysteresis = 0.026f;
            preset.musical.auto_level_amount = 0.38f;
            preset.musical.stereo_width = 0.42f;
            preset.musical.chorus_notch_depth = 0.88f;
            preset.musical.chorus_stereo_focus = 0.32f;
            preset.lfo_shape = LfoShape::BulbAsym;
            break;
        case VibeVoicing::DeepHendrixSwirl:
            // Deep vocal swirl with slow lamp memory and stable feedback chew.
            preset.profile = VibeProfile::Classic;
            preset.chorus_mode = true;
            preset.user.mix = 0.64f;
            preset.user.depth = 0.90f;
            preset.user.feedback = 0.48f;
            preset.user.input_drive = 2.15f;
            preset.user.output_gain = 0.92f;
            preset.user.sweep_min = 0.47f;
            preset.user.sweep_max = 1.0f;
            preset.user.lfo_rate_hz = 0.95f;
            preset.user.pre_hpf_hz = 24.0f;
            preset.user.tone_tilt = -0.20f;
            preset.user.sat_asymmetry = 0.075f;
            preset.user.sat_out_trim = 0.88f;
            preset.tuning.lamp_attack_sec = 0.014f;
            preset.tuning.lamp_release_sec = 0.058f;
            preset.tuning.lamp_hysteresis = 0.036f;
            preset.tuning.feedback_sat = 0.66f;
            preset.musical.auto_level_amount = 0.34f;
            preset.musical.stereo_width = 0.70f;
            preset.musical.chorus_notch_depth = 1.06f;
            preset.musical.chorus_stereo_focus = 0.52f;
            preset.lfo_shape = LfoShape::BulbAsym;
            break;
        case VibeVoicing::TrowerLead:
            // Lead voice: forward mids, controlled top and wet blend that keeps pick attack.
            preset.profile = VibeProfile::Classic;
            preset.chorus_mode = true;
            preset.user.mix = 0.50f;
            preset.user.depth = 0.80f;
            preset.user.feedback = 0.40f;
            preset.user.input_drive = 2.45f;
            preset.user.output_gain = 0.93f;
            preset.user.sweep_min = 0.52f;
            preset.user.sweep_max = 0.98f;
            preset.user.lfo_rate_hz = 1.55f;
            preset.user.pre_hpf_hz = 30.0f;
            preset.user.tone_tilt = -0.08f;
            preset.user.sat_asymmetry = 0.10f;
            preset.user.sat_out_trim = 0.86f;
            preset.tuning.tilt_hz = 720.0f;
            preset.tuning.feedback_sat = 0.62f;
            preset.musical.auto_level_amount = 0.45f;
            preset.musical.stereo_width = 0.50f;
            preset.musical.chorus_notch_depth = 0.90f;
            preset.musical.chorus_stereo_focus = 0.38f;
            preset.lfo_shape = LfoShape::BulbAsym;
            break;
        case VibeVoicing::GentleCleanVibe:
            // Subtle clean arpeggio wash with low feedback and gentle pitch movement.
            preset.profile = VibeProfile::Modern;
            preset.chorus_mode = true;
            preset.user.mix = 0.32f;
            preset.user.depth = 0.46f;
            preset.user.feedback = 0.10f;
            preset.user.input_drive = 1.05f;
            preset.user.output_gain = 1.0f;
            preset.user.sweep_min = 0.60f;
            preset.user.sweep_max = 0.88f;
            preset.user.lfo_rate_hz = 0.62f;
            preset.user.pre_hpf_hz = 18.0f;
            preset.user.tone_tilt = -0.04f;
            preset.user.sat_asymmetry = 0.015f;
            preset.user.sat_out_trim = 1.0f;
            preset.musical.auto_level_amount = 0.58f;
            preset.musical.stereo_width = 0.44f;
            preset.musical.chorus_notch_depth = 0.34f;
            preset.musical.chorus_stereo_focus = 0.30f;
            preset.lfo_shape = LfoShape::Sine;
            break;
        case VibeVoicing::WideStereoDream:
            // Wide complementary L/R sweep for pads and recording, kept mono-compatible by moderate feedback.
            preset.profile = VibeProfile::Modern;
            preset.chorus_mode = true;
            preset.user.mix = 0.60f;
            preset.user.depth = 0.66f;
            preset.user.feedback = 0.20f;
            preset.user.input_drive = 1.35f;
            preset.user.output_gain = 0.96f;
            preset.user.sweep_min = 0.55f;
            preset.user.sweep_max = 0.94f;
            preset.user.lfo_rate_hz = 0.42f;
            preset.user.pre_hpf_hz = 18.0f;
            preset.user.tone_tilt = 0.06f;
            preset.user.drift_amount = 0.012f;
            preset.tuning.stereo_phase_offset = 0.38f;
            preset.musical.auto_level_amount = 0.72f;
            preset.musical.stereo_width = 1.22f;
            preset.musical.chorus_notch_depth = 0.70f;
            preset.musical.chorus_stereo_focus = 0.92f;
            preset.musical.mono_compat = 0.88f;
            preset.lfo_shape = LfoShape::Sine;
            break;
        case VibeVoicing::VintageVibrato:
            // Wet vibrato with vintage lamp lag; obvious wobble without seasick depth.
            preset.profile = VibeProfile::Classic;
            preset.chorus_mode = false;
            preset.user.mix = 1.0f;
            preset.user.depth = 0.58f;
            preset.user.feedback = 0.18f;
            preset.user.input_drive = 1.45f;
            preset.user.output_gain = 0.96f;
            preset.user.sweep_min = 0.56f;
            preset.user.sweep_max = 0.93f;
            preset.user.lfo_rate_hz = 2.20f;
            preset.user.pre_hpf_hz = 20.0f;
            preset.user.tone_tilt = -0.18f;
            preset.user.sat_asymmetry = 0.04f;
            preset.musical.auto_level_amount = 0.28f;
            preset.musical.stereo_width = 0.35f;
            preset.musical.chorus_notch_depth = 0.0f;
            preset.musical.chorus_stereo_focus = 0.0f;
            preset.lfo_shape = LfoShape::BulbAsym;
            break;
        case VibeVoicing::ShallowAlwaysOn:
            // Almost invisible animation: unity-ish level, neutral tone and very low feedback.
            preset.profile = VibeProfile::Modern;
            preset.chorus_mode = true;
            preset.user.mix = 0.22f;
            preset.user.depth = 0.26f;
            preset.user.feedback = 0.06f;
            preset.user.input_drive = 0.85f;
            preset.user.output_gain = 1.0f;
            preset.user.sweep_min = 0.62f;
            preset.user.sweep_max = 0.82f;
            preset.user.lfo_rate_hz = 0.85f;
            preset.user.pre_hpf_hz = 16.0f;
            preset.user.tone_tilt = 0.0f;
            preset.user.drift_amount = 0.006f;
            preset.user.sat_asymmetry = 0.0f;
            preset.user.sat_out_trim = 1.0f;
            preset.musical.auto_level_amount = 0.50f;
            preset.musical.stereo_width = 0.32f;
            preset.musical.chorus_notch_depth = 0.24f;
            preset.musical.chorus_stereo_focus = 0.24f;
            preset.lfo_shape = LfoShape::Sine;
            break;
        case VibeVoicing::PsychedelicSlowSweep:
            // Very slow deep sweep for sustained chords and texture; feedback below runaway.
            preset.profile = VibeProfile::Classic;
            preset.chorus_mode = true;
            preset.user.mix = 0.68f;
            preset.user.depth = 0.94f;
            preset.user.feedback = 0.54f;
            preset.user.input_drive = 1.85f;
            preset.user.output_gain = 0.88f;
            preset.user.sweep_min = 0.44f;
            preset.user.sweep_max = 1.0f;
            preset.user.lfo_rate_hz = 0.18f;
            preset.user.pre_hpf_hz = 24.0f;
            preset.user.tone_tilt = -0.22f;
            preset.user.sat_asymmetry = 0.06f;
            preset.user.sat_out_trim = 0.86f;
            preset.tuning.lamp_attack_sec = 0.018f;
            preset.tuning.lamp_release_sec = 0.075f;
            preset.tuning.lamp_hysteresis = 0.040f;
            preset.tuning.feedback_sat = 0.70f;
            preset.musical.auto_level_amount = 0.32f;
            preset.musical.stereo_width = 0.76f;
            preset.musical.chorus_notch_depth = 1.08f;
            preset.musical.chorus_stereo_focus = 0.56f;
            preset.lfo_shape = LfoShape::BulbAsym;
            break;
        case VibeVoicing::FastRotaryVibe:
            // Fast rotary-ish shimmer with moderate depth and extra smoothing against zipper noise.
            preset.profile = VibeProfile::Modern;
            preset.chorus_mode = true;
            preset.user.mix = 0.44f;
            preset.user.depth = 0.48f;
            preset.user.feedback = 0.16f;
            preset.user.input_drive = 1.55f;
            preset.user.output_gain = 0.97f;
            preset.user.sweep_min = 0.58f;
            preset.user.sweep_max = 0.90f;
            preset.user.lfo_rate_hz = 5.20f;
            preset.user.pre_hpf_hz = 26.0f;
            preset.user.tone_tilt = 0.04f;
            preset.user.sat_out_trim = 0.96f;
            preset.tuning.lfo_shape_smoothing = 0.36f;
            preset.tuning.control_smoothing_hz = 26.0f;
            preset.musical.auto_level_amount = 0.68f;
            preset.musical.stereo_width = 0.68f;
            preset.musical.chorus_notch_depth = 0.48f;
            preset.musical.chorus_stereo_focus = 0.62f;
            preset.musical.mono_compat = 0.72f;
            preset.lfo_shape = LfoShape::Sine;
            break;
        case VibeVoicing::BassSynthFriendly:
            // Low-end-safe chorus with low HPF, low feedback and extra headroom.
            preset.profile = VibeProfile::Modern;
            preset.chorus_mode = true;
            preset.user.mix = 0.34f;
            preset.user.depth = 0.52f;
            preset.user.feedback = 0.08f;
            preset.user.input_drive = 1.05f;
            preset.user.output_gain = 0.92f;
            preset.user.sweep_min = 0.60f;
            preset.user.sweep_max = 0.92f;
            preset.user.lfo_rate_hz = 0.90f;
            preset.user.pre_hpf_hz = 8.0f;
            preset.user.tone_tilt = -0.06f;
            preset.user.sat_asymmetry = 0.01f;
            preset.user.sat_out_trim = 0.96f;
            preset.tuning.pre_hpf_hz_min = 8.0f;
            preset.tuning.stereo_phase_offset = 0.18f;
            preset.musical.auto_level_amount = 0.62f;
            preset.musical.stereo_width = 0.36f;
            preset.musical.chorus_notch_depth = 0.30f;
            preset.musical.chorus_stereo_focus = 0.26f;
            preset.musical.mono_compat = 0.86f;
            preset.lfo_shape = LfoShape::Sine;
            break;
        case VibeVoicing::LoFiLampDrift:
            // Organic lamp drift: asymmetric LFO and mild saturation without adding noise.
            preset.profile = VibeProfile::Classic;
            preset.chorus_mode = true;
            preset.user.mix = 0.56f;
            preset.user.depth = 0.68f;
            preset.user.feedback = 0.26f;
            preset.user.input_drive = 2.05f;
            preset.user.output_gain = 0.94f;
            preset.user.sweep_min = 0.54f;
            preset.user.sweep_max = 0.96f;
            preset.user.lfo_rate_hz = 0.70f;
            preset.user.drift_amount = 0.034f;
            preset.user.drift_rate_hz = 0.045f;
            preset.user.pre_hpf_hz = 22.0f;
            preset.user.tone_tilt = -0.12f;
            preset.user.sat_asymmetry = 0.13f;
            preset.user.sat_out_trim = 0.90f;
            preset.tuning.lamp_hysteresis = 0.034f;
            preset.tuning.stage_time_spread = 0.026f;
            preset.tuning.lfo_shape_smoothing = 0.16f;
            preset.musical.auto_level_amount = 0.36f;
            preset.musical.stereo_width = 0.58f;
            preset.musical.chorus_notch_depth = 0.76f;
            preset.musical.chorus_stereo_focus = 0.44f;
            preset.lfo_shape = LfoShape::BulbAsym;
            break;
        case VibeVoicing::ModernHiFiPhaseVibe:
            // Clean production voice: defined sweep, low saturation and controlled stereo.
            preset.profile = VibeProfile::Modern;
            preset.chorus_mode = true;
            preset.user.mix = 0.48f;
            preset.user.depth = 0.62f;
            preset.user.feedback = 0.18f;
            preset.user.input_drive = 0.95f;
            preset.user.output_gain = 1.0f;
            preset.user.sweep_min = 0.56f;
            preset.user.sweep_max = 0.93f;
            preset.user.lfo_rate_hz = 1.25f;
            preset.user.pre_hpf_hz = 24.0f;
            preset.user.tone_tilt = 0.12f;
            preset.user.drift_amount = 0.004f;
            preset.user.sat_asymmetry = 0.0f;
            preset.user.sat_out_trim = 1.0f;
            preset.tuning.stage_time_spread = 0.006f;
            preset.tuning.lamp_hysteresis = 0.012f;
            preset.tuning.feedback_sat = 0.35f;
            preset.musical.auto_level_amount = 0.78f;
            preset.musical.stereo_width = 0.82f;
            preset.musical.chorus_notch_depth = 0.66f;
            preset.musical.chorus_stereo_focus = 0.72f;
            preset.musical.mono_compat = 0.78f;
            preset.lfo_shape = LfoShape::Sine;
            break;
        case VibeVoicing::ClassicChorus:
        default:
            preset.profile = VibeProfile::Classic;
            preset.chorus_mode = true;
            preset.user.mix = 0.52f;
            preset.user.depth = 0.86f;
            preset.user.feedback = 0.18f;
            preset.user.input_drive = 1.55f;
            preset.user.sat_asymmetry = 0.035f;
            preset.user.sat_out_trim = 0.96f;
            preset.user.lfo_rate_hz = 0.85f;
            preset.user.tone_tilt = 0.0f;
            preset.musical.auto_level_amount = 0.35f;
            preset.musical.stereo_width = 0.62f;
            preset.feedback_profile = FeedbackProfile::ClassicFeedback;
            preset.lfo_shape = LfoShape::BulbAsym;
            break;
    }

    apply_profile_to_preset(&preset);
    preset.user.stereo_width = preset.musical.stereo_width;
    sanitize_user_params(&preset.user);
    return preset;
}

// ============================================================================
// LFO
// ============================================================================

class EffectLFO {
private:
    float phase = 0.0f;
    uint32_t reference_phase_ticks = 0;
    float right_phase = 0.0f;
    float shape_state_l = 0.0f;
    float shape_state_r = 0.0f;
    float drift_state = 0.0f;
    uint32_t drift_rng = 0xA341316Cu;
    float drift_lfo_phase = 0.0f;
#if VIBE_ENABLE_HOST_PHASE_LOCK
    bool host_phase_locked = false;
    double host_base_phase = 0.0;
    double host_phase_inc = 0.0;
    double host_phase_corr_residual = 0.0;
    double host_phase_corr_alpha = 0.0;
    float drift_phase_offset = 0.0f;

    static double wrap01(double x) {
        if (!std::isfinite(x)) return 0.0;
        double w = x - std::floor(x);
        if (w < 0.0 || w >= 1.0) w = 0.0;
        return w;
    }
#endif

    static float shape_triangle_smooth(float p) {
        const float tri = (p < 0.5f) ? (p * 2.0f) : (2.0f - p * 2.0f);
        return tri * tri * (3.0f - 2.0f * tri);
    }

    static float shape_bulb_asym(float p) {
        p = clampf(p, 0.0f, 1.0f);
        constexpr float attack_end = 0.42f;
        constexpr float inv_attack_end = 1.0f / attack_end;
        constexpr float inv_decay_len = 1.0f / (1.0f - attack_end);
        if (p < attack_end) {
            const float t = p * inv_attack_end;
            const float eased = t * t * (3.0f - 2.0f * t);
            return eased;
        }
        const float t = (p - attack_end) * inv_decay_len;
        const float eased = t * t * (3.0f - 2.0f * t);
        return 1.0f - eased;
    }

    static float apply_shape(LfoShape shape, float phase_v) {
        switch (shape) {
            case LfoShape::TriangleSmooth: return shape_triangle_smooth(phase_v);
            case LfoShape::BulbAsym:       return shape_bulb_asym(phase_v);
            case LfoShape::Sine:
            default:                       return 0.5f + 0.5f * sinf(2.0f * kPi * (phase_v - 0.25f));
        }
    }

public:
    float phase_left() const { return phase; }
    float phase_right() const { return right_phase; }
    static float reference_excitation(float p) {
        static constexpr float lut[257] = {
        0.0f, 0.000150590652f, 0.000602271897f, 0.00135477166f, 0.00240763666f, 0.0037602327f, 0.00541174502f, 0.00736117881f,
        0.0096073598f, 0.012148935f, 0.0149843734f, 0.0181119671f, 0.0215298321f, 0.0252359097f, 0.0292279674f, 0.0335036006f,
        0.0380602337f, 0.0428951221f, 0.0480053534f, 0.0533878494f, 0.0590393678f, 0.0649565044f, 0.071135695f, 0.0775732174f,
        0.0842651938f, 0.0912075934f, 0.0983962343f, 0.105826786f, 0.113494773f, 0.121395577f, 0.129524437f, 0.137876459f,
        0.146446609f, 0.155229728f, 0.164220523f, 0.173413579f, 0.182803358f, 0.192384205f, 0.202150348f, 0.212095904f,
        0.222214883f, 0.23250119f, 0.242948628f, 0.253550904f, 0.264301632f, 0.275194335f, 0.286222453f, 0.297379343f,
        0.308658284f, 0.320052482f, 0.331555073f, 0.34315913f, 0.354857661f, 0.366643621f, 0.37850991f, 0.39044938f,
        0.402454839f, 0.414519056f, 0.426634763f, 0.438794662f, 0.45099143f, 0.463217718f, 0.475466163f, 0.487729386f,
        0.5f, 0.512270614f, 0.524533837f, 0.536782282f, 0.54900857f, 0.561205338f, 0.573365237f, 0.585480944f,
        0.597545161f, 0.60955062f, 0.62149009f, 0.633356379f, 0.645142339f, 0.65684087f, 0.668444927f, 0.679947518f,
        0.691341716f, 0.702620657f, 0.713777547f, 0.724805665f, 0.735698368f, 0.746449096f, 0.757051372f, 0.76749881f,
        0.777785117f, 0.787904096f, 0.797849652f, 0.807615795f, 0.817196642f, 0.826586421f, 0.835779477f, 0.844770272f,
        0.853553391f, 0.862123541f, 0.870475563f, 0.878604423f, 0.886505227f, 0.894173214f, 0.901603766f, 0.908792407f,
        0.915734806f, 0.922426783f, 0.928864305f, 0.935043496f, 0.940960632f, 0.946612151f, 0.951994647f, 0.957104878f,
        0.961939766f, 0.966496399f, 0.970772033f, 0.97476409f, 0.978470168f, 0.981888033f, 0.985015627f, 0.987851065f,
        0.99039264f, 0.992638821f, 0.994588255f, 0.996239767f, 0.997592363f, 0.998645228f, 0.999397728f, 0.999849409f,
        1.0f, 0.999849409f, 0.999397728f, 0.998645228f, 0.997592363f, 0.996239767f, 0.994588255f, 0.992638821f,
        0.99039264f, 0.987851065f, 0.985015627f, 0.981888033f, 0.978470168f, 0.97476409f, 0.970772033f, 0.966496399f,
        0.961939766f, 0.957104878f, 0.951994647f, 0.946612151f, 0.940960632f, 0.935043496f, 0.928864305f, 0.922426783f,
        0.915734806f, 0.908792407f, 0.901603766f, 0.894173214f, 0.886505227f, 0.878604423f, 0.870475563f, 0.862123541f,
        0.853553391f, 0.844770272f, 0.835779477f, 0.826586421f, 0.817196642f, 0.807615795f, 0.797849652f, 0.787904096f,
        0.777785117f, 0.76749881f, 0.757051372f, 0.746449096f, 0.735698368f, 0.724805665f, 0.713777547f, 0.702620657f,
        0.691341716f, 0.679947518f, 0.668444927f, 0.65684087f, 0.645142339f, 0.633356379f, 0.62149009f, 0.60955062f,
        0.597545161f, 0.585480944f, 0.573365237f, 0.561205338f, 0.54900857f, 0.536782282f, 0.524533837f, 0.512270614f,
        0.5f, 0.487729386f, 0.475466163f, 0.463217718f, 0.45099143f, 0.438794662f, 0.426634763f, 0.414519056f,
        0.402454839f, 0.39044938f, 0.37850991f, 0.366643621f, 0.354857661f, 0.34315913f, 0.331555073f, 0.320052482f,
        0.308658284f, 0.297379343f, 0.286222453f, 0.275194335f, 0.264301632f, 0.253550904f, 0.242948628f, 0.23250119f,
        0.222214883f, 0.212095904f, 0.202150348f, 0.192384205f, 0.182803358f, 0.173413579f, 0.164220523f, 0.155229728f,
        0.146446609f, 0.137876459f, 0.129524437f, 0.121395577f, 0.113494773f, 0.105826786f, 0.0983962343f, 0.0912075934f,
        0.0842651938f, 0.0775732174f, 0.071135695f, 0.0649565044f, 0.0590393678f, 0.0533878494f, 0.0480053534f, 0.0428951221f,
        0.0380602337f, 0.0335036006f, 0.0292279674f, 0.0252359097f, 0.0215298321f, 0.0181119671f, 0.0149843734f, 0.012148935f,
        0.0096073598f, 0.00736117881f, 0.00541174502f, 0.0037602327f, 0.00240763666f, 0.00135477166f, 0.000602271897f, 0.000150590652f,
        0.0f
        };
        p -= floorf(p);
        float pos = p * 256;
        int i = (int)pos;
        return lerpf(lut[i], lut[i+1], pos-i);
    }
    void setPhase(float normalized_phase) {
        if (!std::isfinite(normalized_phase)) {
            phase = 0.0f;
            reference_phase_ticks = 0u;
            return;
        }
        phase = normalized_phase - floorf(normalized_phase);
        if (phase < 0.0f || phase >= 1.0f) phase = 0.0f;
        const float clamped = (phase >= 0.99999994f) ? 0.0f : phase;
        reference_phase_ticks = static_cast<uint32_t>(clamped * 4294967296.0f);
    }

#if VIBE_ENABLE_HOST_PHASE_LOCK
    void setHostPhaseLock(bool enabled,
                          double base_phase,
                          double phase_inc_per_sample,
                          bool snap_phase,
                          double phase_corr_residual = 0.0,
                          double phase_corr_alpha = 0.0) {
        if (!enabled) {
            host_phase_locked = false;
            host_phase_corr_residual = 0.0;
            return;
        }
        host_phase_inc = (std::isfinite(phase_inc_per_sample) && phase_inc_per_sample >= 0.0)
            ? phase_inc_per_sample : 0.0;
        host_phase_corr_alpha = (std::isfinite(phase_corr_alpha) && phase_corr_alpha >= 0.0 && phase_corr_alpha <= 1.0)
            ? phase_corr_alpha : 0.0;
        if (snap_phase || !host_phase_locked) {
            host_base_phase = wrap01(base_phase);
            host_phase_corr_residual = 0.0;
            drift_phase_offset = 0.0f;
        } else {
            double r = std::isfinite(phase_corr_residual) ? phase_corr_residual : 0.0;
            if (r > 0.5) r = 0.5;
            else if (r < -0.5) r = -0.5;
            host_phase_corr_residual = (std::fabs(r) < 1.0e-12) ? 0.0 : r;
        }
        host_phase_locked = true;
    }
    double hostBasePhase() const { return host_base_phase; }
    bool isHostPhaseLocked() const { return host_phase_locked; }
    double hostPhaseCorrResidual() const { return host_phase_corr_residual; }
    double hostPhaseCorrAlpha() const { return host_phase_corr_alpha; }
    float driftPhaseOffset() const { return drift_phase_offset; }
    void setDriftPhaseOffset(float offset) { drift_phase_offset = clampf(offset, -0.10f, 0.10f); }
#endif

    void reseed(uint32_t seed) {
        drift_rng = seed ? seed : 0xA341316Cu;
        drift_state = 0.0f;
        phase = 0.0f;
        reference_phase_ticks = 0;
        shape_state_l = 0.0f;
        shape_state_r = 0.0f;
        drift_lfo_phase = 0.0f;
#if VIBE_ENABLE_HOST_PHASE_LOCK
        host_phase_locked = false;
        host_base_phase = 0.0;
        host_phase_inc = 0.0;
        host_phase_corr_residual = 0.0;
        host_phase_corr_alpha = 0.0;
        drift_phase_offset = 0.0f;
#endif
    }

    void processSample(float *l, float *r, const VibeUserParams &user, const VibeTuningParams &tuning, LfoShape shape, VibeProfile profile, float drift_alpha, float smoothing, float inv_sample_rate, bool reference = false) {
        const float freq = tempo_synced_lfo_rate_hz(user.lfo_rate_hz, user.tempo_sync, user.tempo_bpm, user.tempo_division_beats);
        const float drift_amount = clampf(user.drift_amount, 0.0f, 0.05f);
        const float drift_rate_hz = clampf(user.drift_rate_hz, 0.005f, 0.5f);

        drift_state += drift_alpha * (noise_bipolar(drift_rng) - drift_state);
        drift_state = clampf(drift_state, -1.0f, 1.0f);

        drift_lfo_phase += drift_rate_hz * inv_sample_rate;
        if (drift_lfo_phase >= 1.0f) drift_lfo_phase -= 1.0f;
        const float profile_drift_scale = (profile == VibeProfile::Modern) ? 0.82f : 1.08f;
        const float drift_mod = (drift_amount * profile_drift_scale) * (0.65f * drift_state + 0.35f * (reference ? (2.0f * reference_excitation(drift_lfo_phase + 0.25f) - 1.0f) : sinf(2.0f * kPi * drift_lfo_phase)));

#if VIBE_ENABLE_HOST_PHASE_LOCK
        if (host_phase_locked) {
            if (drift_amount > 0.0f) {
                drift_phase_offset = clampf(
                    drift_phase_offset + (freq * drift_mod - 2.0f * drift_phase_offset) * inv_sample_rate,
                    -0.10f, 0.10f);
            } else {
                drift_phase_offset = 0.0f;
            }
            const double effective = wrap01(host_base_phase + static_cast<double>(drift_phase_offset));
            phase = static_cast<float>(effective);
            if (phase >= 1.0f) phase = 0.0f;
            reference_phase_ticks = static_cast<uint32_t>(
                static_cast<uint64_t>(effective * 4294967296.0) & 0xFFFFFFFFull);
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
        } else
#endif
        {
            const float drift = 1.0f + drift_mod;
            if (reference) {
                // Integer accumulator avoids float addition losing low-rate phase
                // increments at 192 kHz. Overflow wraps without a software double.
                const uint32_t step = static_cast<uint32_t>(freq * drift * (4294967296.0f * inv_sample_rate) + 0.5f);
                reference_phase_ticks += step;
                phase = float(reference_phase_ticks >> 8) * (1.0f / 16777216.0f);
            } else {
                phase += freq * drift * inv_sample_rate;
                if (phase >= 1.0f) phase -= 1.0f;
            }
        }

        const float stereo_scale = (profile == VibeProfile::Modern) ? 1.06f : 0.92f;
        const float width = clampf(user.stereo_width, 0.0f, 1.35f);
        float p_r = phase + clampf(tuning.stereo_phase_offset * stereo_scale * width, -0.5f, 0.5f);
        if (p_r < 0.0f) p_r += 1.0f;
        if (p_r >= 1.0f) p_r -= 1.0f;

        right_phase = p_r;
        if (reference) {
            *l = reference_excitation(phase);
            *r = reference_excitation(p_r);
            return;
        }
        const float raw_l = apply_shape(shape, phase);
        const float raw_r = apply_shape(shape, p_r);

        shape_state_l += smoothing * (raw_l - shape_state_l);
        shape_state_r += smoothing * (raw_r - shape_state_r);

        *l = clampf(shape_state_l, 0.0f, 1.0f);
        *r = clampf(shape_state_r, 0.0f, 1.0f);
    }
};

struct fparams {
    float x1 = 0.0f, y1 = 0.0f, n0 = 0.0f, n1 = 0.0f, d0 = 0.0f, d1 = 0.0f;
};

struct PhaseStage {
    fparams vc, vcvo, ecvc, vevo;
    float oldcvolt = 0.0f;
    float ldr_mismatch = 1.0f;
};

struct FeedbackMidState {
    float hp_x1 = 0.0f;
    float hp_y1 = 0.0f;
    float lp_y1 = 0.0f;
};

struct VibeOversampleState {
    float x1 = 0.0f;
    float y1 = 0.0f;
    float lp = 0.0f;
    bool primed = false;

    void reset() {
        x1 = 0.0f;
        y1 = 0.0f;
        lp = 0.0f;
        primed = false;
    }
};

// One phase cell from the DAFx-19 grey-box derivation. Unlike an ideal
// all-pass, the real transistor stage has unequal collector/emitter gains and
// a finite DC blocking capacitor. The resulting moving high shelf is an
// important part of the characteristic Uni-Vibe "throb" in chorus mode.
struct GreyBoxStageCoefficients {
    float b0 = 0.0f;
    float b1 = 0.0f;
    float a1 = 0.0f;
};

struct GreyBoxStage {
    float x1 = 0.0f;
    float y1 = 0.0f;

    float process(float x, const GreyBoxStageCoefficients &c) {
        const float y = c.b0 * x + c.b1 * x1 - c.a1 * y1;
        x1 = zap_denormal(x);
        y1 = zap_denormal(y);
        return y1;
    }
};

static inline float vibe_fast_tan(float x) {
    // Pade approximation used only for coefficient updates. The corner is
    // clamped below Nyquist, keeping this accurate and inexpensive on RP2350.
    const float x2 = x * x;
    return x / fmaxf(0.20f, 1.0f - x2 * 0.33333333f);
}

static inline GreyBoxStageCoefficients greybox_stage_coefficients(float series_resistance_ohms,
                                                                  float phase_cap_f,
                                                                  float dc_block_cap_f,
                                                                  float emitter_gain,
                                                                  float collector_gain,
                                                                  float sample_rate_hz) {
    const float sr = clampf(sample_rate_hz, kMinVibeSampleRateHz, kMaxVibeSampleRateHz);
    const float cp = fmaxf(phase_cap_f, 100.0e-12f);
    const float cdc = fmaxf(dc_block_cap_f, 0.10e-6f);
    const float r = fmaxf(series_resistance_ohms, 100.0f);
    const float c_eq = (cp * cdc) / (cp + cdc);
    const float fc = clampf(1.0f / (2.0f * kPi * r * c_eq), 20.0f, fminf(12000.0f, sr * 0.45f));
    const float t = vibe_fast_tan(kPi * fc / sr);
    const float kc = cp / (cp + cdc);
    const float ke = cdc / (cp + cdc);
    const float inv_den = 1.0f / (1.0f + t);

    GreyBoxStageCoefficients c;
    c.b0 = (emitter_gain * ke * t - collector_gain * (kc * t + 1.0f)) * inv_den;
    c.b1 = (emitter_gain * ke * t - collector_gain * (kc * t - 1.0f)) * inv_den;
    c.a1 = clampf((t - 1.0f) * inv_den, -0.9995f, 0.9995f);
    return c;
}

// ============================================================================
// Univibe
// ============================================================================

class Vibe {
public:
    Vibe(float *efxoutl_, float *efxoutr_);
    void prepare(float sample_rate_hz);
    float sample_rate() const { return sample_rate_hz; }
    void out(float *smpsl, float *smpsr, int frames = PERIOD);
    void set_lfo_phase(float normalized_phase) { lfo.setPhase(normalized_phase); }
    float lfo_phase() const { return lfo.phase_left(); }
#if VIBE_ENABLE_HOST_PHASE_LOCK
    void set_host_phase_lock(bool enabled,
                             double base_phase,
                             double phase_inc_per_sample,
                             bool snap_phase,
                             double phase_corr_residual = 0.0,
                             double phase_corr_alpha = 0.0) {
        lfo.setHostPhaseLock(enabled, base_phase, phase_inc_per_sample, snap_phase,
                             phase_corr_residual, phase_corr_alpha);
    }
    double host_locked_phase() const { return lfo.hostBasePhase(); }
    bool is_host_phase_locked() const { return lfo.isHostPhaseLocked(); }
    double host_phase_corr_residual() const { return lfo.hostPhaseCorrResidual(); }
    double host_phase_corr_alpha() const { return lfo.hostPhaseCorrAlpha(); }
    float host_drift_phase_offset() const { return lfo.driftPhaseOffset(); }
    void set_host_drift_phase_offset(float offset) { lfo.setDriftPhaseOffset(offset); }
#endif
    void snap_smoothed_params();
    void clear_audio_history_keep_modulation();
    void init_vibes();
    void reseed(uint32_t seed);
    void set_user_params(const VibeUserParams &user);
    void set_param(VibeParamId id, float value);
    void set_param_normalized(VibeParamId id, float normalized);
    float get_param(VibeParamId id) const;
    float get_param_normalized(VibeParamId id) const;
    void set_voicing(VibeVoicing voicing);
    VibeVoicing voicing() const { return params.voicing; }
    void set_quality_mode(VibeQualityMode mode);
    VibeQualityMode quality_mode() const { return quality; }

    // Internal topology & variant selection: production defaults to creative Studio stereo.
    void set_processing_variant(ProcessingVariant variant) {
        processing_variant = variant;
        init_vibes();
        reset_audio_state(true);
    }
    ProcessingVariant get_processing_variant() const { return processing_variant; }
    void set_nominal_components(bool nominal) {
        nominal_components = nominal;
        init_vibes();
        reset_audio_state(true);
    }
    bool is_nominal_components() const { return nominal_components; }
    void set_optical_calibration(const OpticalCalibration &cal) {
        custom_optical_calibration = true;
        custom_optical_tolerance = cal.tolerance;
        OpticalCalibration effective = nominal_components ? OpticalModel::make_nominal(cal) : cal;
        for (int lane = 0; lane < 2; ++lane) {
            OpticalModel &lamp = (lane == 0) ? reference_lamp : studio_lamp;
            lamp.prepare(sample_rate_hz);
            lamp.configure(effective, rng_seed);
            lamp.set_lag(params.user.lamp_lag);
            lamp.reset();
            optical_frames[lane] = lamp.frame();
        }
        modulate_allpass(mod_res_l, mod_res_r);
        modulate_legacy_network(mod_res_l, mod_res_r);
        for (int i = 0; i < 8; ++i) {
            greybox_coefs[i] = greybox_targets[i];
        }
    }
    void clear_optical_calibration() {
        custom_optical_calibration = false;
        init_vibes();
        reset_audio_state(false);
    }
    const OpticalCalibration &optical_calibration() const { return reference_lamp.calibration(); }

    void set_optical_topology(OpticalTopology topology) { optical_topology = topology; reset_audio_state(true); }
    OpticalTopology get_optical_topology() const { return optical_topology; }
    void set_optical_mode(OpticalMode mode) { optical_mode = mode; reset_audio_state(true); }
    OpticalMode get_optical_mode() const { return optical_mode; }
    const OpticalFrame& optical_frame(int lane = 0) const { return optical_frames[lane == 0 ? 0 : 1]; }

    const VibeUserParams &user_params() const { return params.user; }
    const VibeUserParams &smoothed_user_params() const { return smoothed_user; }
    VibeTuningParams &tuning_params() { return params.tuning; }

#if defined(VIBE_DESKTOP_ANALYSIS)
    void analysis_set_nonlinear_aa(NonlinearAA input, NonlinearAA feedback, NonlinearAA output) {
        analysis_aa_modes[0]=input;analysis_aa_modes[1]=feedback;analysis_aa_modes[2]=output;
        analysis_aa_override=true;reset_audio_state(false);
    }
    // Desktop characterization switches: numerical/feedback clamps stay active.
    void analysis_disable_auto_level(bool disable) { analysis_no_auto_level = disable; }
    void analysis_disable_wet_compensation(bool disable) { analysis_no_wet_comp = disable; }
    void analysis_set_freeze_modulation(bool freeze) { analysis_freeze_modulation = freeze; }
    bool analysis_is_modulation_frozen() const { return analysis_freeze_modulation; }
    void analysis_settle_greybox_coefficients() {
        for (int i = 0; i < 8; ++i) {
            greybox_coefs[i] = greybox_targets[i];
        }
    }
    GreyBoxStageCoefficients analysis_greybox_target(int i) const { return greybox_targets[i & 7]; }
    GreyBoxStageCoefficients analysis_greybox_effective(int i) const { return greybox_coefs[i & 7]; }
    float analysis_lamp_temperature(int lane = 0) const {
        return (lane == 0) ? reference_lamp.temperature() : studio_lamp.temperature();
    }
    float analysis_stage_cap(int i) const { return C1[i & 7]; }
    const VibeParams& analysis_vibe_params() const { return params; }
    float analysis_nonlinear_sample(float x, float drive, bool limiter, VibeOversampleState& state) {
        return limiter ? soft_clip_cubic_midpoint(x, state) : bjt_shape_midpoint(x, drive, state);
    }
#endif

    bool mode_chorus = true;

private:
    // DSP invariants / technical checklist:
    // 1) New filters/states must be plain float members (or fixed-size arrays), never heap allocated.
    // 2) Parameter smoothing/updates happen per block (outside the tight ISR sample loop).
    // 3) Inner-loop trig/exp usage must stay minimal; prefer precomputed coefficients when possible.
    // 4) Runtime NaN/Inf guards are desktop-only (see desktop_tools/src/processor.cpp).
    float *efxoutl;
    float *efxoutr;
    float sample_rate_hz = kDefaultVibeSampleRateHz;
    float inv_sample_rate = 1.0f / kDefaultVibeSampleRateHz;
    float lpanning = 1.0f, rpanning = 1.0f;
    VibeParams params;
    VibeQualityMode quality = VibeQualityMode::Standard;
    // Preserve historical static/startup renders; activate sample-clock control
    // smoothing when a nonlinear control changes during an active stream.
#if defined(VIBE_DESKTOP_ANALYSIS)
    bool analysis_aa_override=false;
    NonlinearAA analysis_aa_modes[3]{};
    VibeAAState analysis_aa_states[6];
#endif
    bool nonlinear_automation_active = false;
    ProcessingVariant processing_variant = ProcessingVariant::Studio;
    bool nominal_components = false;
    bool custom_optical_calibration = false;
    float custom_optical_tolerance = 0.012f;
    float nonlinear_targets[4] = {};
#if defined(VIBE_DESKTOP_ANALYSIS)
    bool analysis_no_auto_level = false, analysis_no_wet_comp = false;
    bool analysis_freeze_modulation = false;
#endif

    EffectLFO lfo;
    OpticalMode optical_mode = OpticalMode::ReferenceOptical;
    OpticalTopology optical_topology = OpticalTopology::StudioStereo;
    OpticalModel reference_lamp; // one physical lamp and four photocells
    OpticalModel studio_lamp;    // phase-offset creative extension
    OpticalFrame optical_frames[2];
    VibeUserParams optical_user;
    void process_legacy_optical(float lfol, float lfor, float depth, float sweep_min, float sweep_max, float ldr_curve_scale, float ldr_coeff_alpha);

    float lamp_state_l = 0.0f, lamp_state_r = 0.0f;
    float lamp_attack, lamp_release;
    float mod_res_l = 1000000.0f, mod_res_r = 1000000.0f;
    float min_stage_res[8] = {0};

    PhaseStage stage[8];
    GreyBoxStage greybox_stage[8];
    GreyBoxStageCoefficients greybox_coefs[8]{};
    GreyBoxStageCoefficients greybox_targets[8]{};

    float fbr = 0.0f, fbl = 0.0f;
    float gain_bjt = 0.0f, k = 0.0f, R1 = 0.0f, C2 = 0.0f, C1[8] = {0}, beta = 0.0f;
    float cn0[8], cn1[8], cd0[8], cd1[8];
    float en0[8], en1[8], ed0[8], ed1[8];
    float ecn0[8], ecn1[8], ecd0[8], ecd1[8];
    float on0[8], on1[8], od0[8], od1[8];
    uint32_t rng_seed = 0x13579BDFu;
    uint32_t noise_rng = 0xC0FFEE23u;
    uint32_t processed_sample_count = 0u;
    VibeUserParams smoothed_user;
    // Studio histories: adaptive gain, wet energy, tone and optional texture.
    float output_trim_smoothed = 1.0f;
    float pre_hpf_x1_l = 0.0f, pre_hpf_y1_l = 0.0f;
    float pre_hpf_x1_r = 0.0f, pre_hpf_y1_r = 0.0f;
    FeedbackMidState fb_mid_l{};
    FeedbackMidState fb_mid_r{};
    float fb_env_l = 0.0f, fb_env_r = 0.0f;
    float input_env_l = 0.0f, input_env_r = 0.0f;
    float wet_env_l = 0.0f, wet_env_r = 0.0f;
    float tone_lp_l = 0.0f, tone_lp_r = 0.0f;
    float noise_color_l = 0.0f, noise_color_r = 0.0f;
    float wet_smooth_l = 0.0f, wet_smooth_r = 0.0f;
    float lamp_memory_l = 0.0f, lamp_memory_r = 0.0f;
    float channel_lamp_slew_l = 1.0f, channel_lamp_slew_r = 1.0f;
    float wet_comp_l_raw_state = 1.0f, wet_comp_r_raw_state = 1.0f;
    VibeOversampleState input_sat_os_l{}, input_sat_os_r{};
    VibeOversampleState output_sat_os_l{}, output_sat_os_r{};
    VibeOversampleState feedback_sat_os_l{}, feedback_sat_os_r{};
    ParamRamp depth_ramp, fb_ramp, mix_ramp, drive_ramp, gain_ramp, sweep_min_ramp, sweep_max_ramp;
    ParamRamp pre_hpf_ramp, tone_tilt_ramp, sat_asym_ramp, sat_trim_ramp;

    float vibefilter(float data, fparams *ftype);
    void modulate(float res_l, float res_r);
    void modulate_allpass(float res_l, float res_r);
    void modulate_legacy_network(float res_l, float res_r);
    void reset_audio_state(bool reset_lfo);
    void update_time_constants();
    void update_smoothed_user_params(int frames);
    float bjt_shape_core(float data, float drive);
    float bjt_shape(float data, float drive);
    float bjt_shape_midpoint(float data, float drive, VibeOversampleState &state);
    float soft_clip_cubic_midpoint(float data, VibeOversampleState &state);
    float greybox_phase_network_process(float x, int first_stage, float coeff_slew);
    float hp_pre(float x, float hz, float &x1, float &y1);
    float feedback_profile_process(float x, FeedbackProfile profile, VibeProfile vibe_profile, FeedbackMidState &mid_state);
    void set_filter_coefs(fparams &target, float n0, float n1, float d1);
    // Studio additions; circuit/optical network remains in out() and greybox processing.
    float studio_output_gain(float input_drive, float feedback, float mix, float auto_level, float output_gain);
    void studio_process_wet(float &wet_l, float &wet_r, float stereo_width, float mono_compat,
                            float chorus_stereo_focus, float notch_focus, float classic_stereo_reduction,
                            float depth, float mix_center, float mix, float wet_env_attack,
                            float wet_env_release, float auto_level, uint32_t sample_index);
    float tone_tilt_process(float x, float tilt, float &lp);
    float wet_antialias_process(float x, float coeff, float &state);
};

#if USER_INTERFACE
class Ky040Encoder {
public:
    void init(uint pin_a_, uint pin_b_, bool reverse_) {
        pin_a = pin_a_;
        pin_b = pin_b_;
        reverse = reverse_;

        gpio_init(pin_a);
        gpio_set_dir(pin_a, GPIO_IN);
        gpio_pull_up(pin_a);

        gpio_init(pin_b);
        gpio_set_dir(pin_b, GPIO_IN);
        gpio_pull_up(pin_b);

        state = read_state();
        transition_state = R_START;
    }

    int poll() {
        const uint8_t pin_state = read_state();
        transition_state = kStateTable[transition_state & 0x0Fu][pin_state];

        int delta = 0;
        if (transition_state & DIR_CW) {
            delta = 1;
        } else if (transition_state & DIR_CCW) {
            delta = -1;
        }

        return reverse ? -delta : delta;
    }

private:
    enum : uint8_t {
        R_START = 0x0,
        R_CW_FINAL = 0x1,
        R_CW_BEGIN = 0x2,
        R_CW_NEXT = 0x3,
        R_CCW_BEGIN = 0x4,
        R_CCW_FINAL = 0x5,
        R_CCW_NEXT = 0x6,
        DIR_NONE = 0x00,
        DIR_CW = 0x10,
        DIR_CCW = 0x20,
    };

    static constexpr uint8_t kStateTable[7][4] = {
        {R_START,    R_CW_BEGIN,  R_CCW_BEGIN, R_START},
        {R_CW_NEXT,  R_START,     R_CW_FINAL,  R_START | DIR_CW},
        {R_CW_NEXT,  R_CW_BEGIN,  R_START,     R_START},
        {R_CW_NEXT,  R_CW_BEGIN,  R_CW_FINAL,  R_START},
        {R_CCW_NEXT, R_START,     R_CCW_BEGIN, R_START},
        {R_CCW_NEXT, R_CCW_FINAL, R_START,     R_START | DIR_CCW},
        {R_CCW_NEXT, R_CCW_FINAL, R_CCW_BEGIN, R_START},
    };

    uint pin_a = 0;
    uint pin_b = 0;
    bool reverse = false;
    uint8_t state = 0;
    uint8_t transition_state = R_START;

    uint8_t read_state() {
        const uint8_t a = gpio_get(pin_a) ? 1u : 0u;
        const uint8_t b = gpio_get(pin_b) ? 1u : 0u;
        state = (a << 1) | b;
        return state;
    }
};

class UiButton {
public:
    void init(uint pin_) {
        pin = pin_;
        gpio_init(pin);
        gpio_set_dir(pin, GPIO_IN);
        gpio_pull_up(pin);

        const bool raw = raw_pressed();
        stable_pressed = raw;
        last_raw = raw;
        last_change_us = time_us_32();
    }

    struct Events {
        bool pressed = false;
        bool released = false;
        bool stable_down = false;
    };

    Events poll(uint32_t now_us) {
        const bool raw = raw_pressed();
        if (raw != last_raw) {
            last_raw = raw;
            last_change_us = now_us;
        }

        Events events;
        if ((raw != stable_pressed) && ((uint32_t)(now_us - last_change_us) >= kDebounceUs)) {
            stable_pressed = raw;
            events.pressed = stable_pressed;
            events.released = !stable_pressed;
        }

        events.stable_down = stable_pressed;
        return events;
    }

private:
    static constexpr uint32_t kDebounceUs = 15000u;

    uint pin = 0;
    bool stable_pressed = false;
    bool last_raw = false;
    uint32_t last_change_us = 0;

    bool raw_pressed() const {
        return gpio_get(pin) == 0;
    }
};

class VibeUi {
public:
    void init(Vibe *effect_) {
        effect = effect_;
        mode_is_depth = false;
        long_press_handled = false;
        press_started_us = 0;
        last_encoder_event_us = 0;
        led_param.base_on = false;
        led_mode.base_on = false;

        encoder.init(UI_PIN_ENC_A, UI_PIN_ENC_B, UI_ENCODER_REVERSE != 0);
        button.init(UI_PIN_ENC_SW);

        gpio_init(UI_PIN_LED_PARAM);
        gpio_set_dir(UI_PIN_LED_PARAM, GPIO_OUT);

        gpio_init(UI_PIN_LED_MODE);
        gpio_set_dir(UI_PIN_LED_MODE, GPIO_OUT);

        sync_leds(time_us_32());
    }

    void poll() {
        if (!effect) {
            return;
        }

        const uint32_t now_us = time_us_32();
        const int delta = encoder.poll();
        if (delta != 0) {
            apply_encoder_delta(delta, now_us);
        }

        const UiButton::Events button_events = button.poll(now_us);

        if (button_events.pressed) {
            press_started_us = now_us;
            long_press_handled = false;
        }

        if (button_events.stable_down && !long_press_handled &&
            ((uint32_t)(now_us - press_started_us) >= kLongPressUs)) {
            effect->mode_chorus = !effect->mode_chorus;
            long_press_handled = true;
            start_blink(led_mode, now_us, effect->mode_chorus ? 1 : 2);
            sync_leds(now_us);
        }

        if (button_events.released && !long_press_handled) {
            mode_is_depth = !mode_is_depth;
            start_blink(led_param, now_us, 1);
            sync_leds(now_us);
        }

        update_leds(now_us);
    }

private:
    struct LedBlinkState {
        bool base_on = false;
        bool blink_on = false;
        uint8_t toggles_remaining = 0;
        uint32_t next_toggle_us = 0;
    };

    static constexpr uint32_t kLongPressUs = 700000u;
    static constexpr uint32_t kBlinkHalfPeriodUs = 80000u;

    Vibe *effect = nullptr;
    Ky040Encoder encoder;
    UiButton button;
    bool mode_is_depth = false;
    bool long_press_handled = false;
    uint32_t press_started_us = 0;
    uint32_t last_encoder_event_us = 0;
    LedBlinkState led_param;
    LedBlinkState led_mode;

    static float normalized_shape(float x) {
        x = clampf(x, 0.0f, 1.0f);
        return x * x * (3.0f - 2.0f * x);
    }

    static float encoder_acceleration(uint32_t dt_us) {
        if (dt_us == 0u) return 1.0f;
        if (dt_us < 12000u) return 4.0f;
        if (dt_us < 22000u) return 3.0f;
        if (dt_us < 45000u) return 2.0f;
        if (dt_us < 80000u) return 1.4f;
        return 1.0f;
    }

    void apply_encoder_delta(int delta, uint32_t now_us) {
        const uint32_t dt_us = (last_encoder_event_us == 0u) ? 0u : (uint32_t)(now_us - last_encoder_event_us);
        last_encoder_event_us = now_us;
        const float accel = encoder_acceleration(dt_us);

        if (mode_is_depth) {
            const float normalized = effect->get_param_normalized(VibeParamId::Depth);
            const float base_step = 0.010f + 0.010f * normalized_shape(normalized);
            const float next = effect->get_param(VibeParamId::Depth) + delta * base_step * (1.0f + 0.35f * (accel - 1.0f));
            effect->set_param(VibeParamId::Depth, next);
        } else {
            const float normalized = effect->get_param_normalized(VibeParamId::LfoRateHz);
            const float curved = normalized_shape(normalized);
            // Log-rate control gives finer resolution in the classic 0.2-1.5 Hz range.
            const float base_step = 0.0045f + 0.0055f * curved;
            effect->set_param_normalized(VibeParamId::LfoRateHz, normalized + delta * base_step * accel);
        }
    }

    void start_blink(LedBlinkState &led, uint32_t now_us, uint8_t flashes) {
        if (flashes == 0) {
            return;
        }

        led.blink_on = !led.base_on;
        led.toggles_remaining = (uint8_t)(flashes * 2u - 1u);
        led.next_toggle_us = now_us + kBlinkHalfPeriodUs;
    }

    void update_leds(uint32_t now_us) {
        step_led(led_param, UI_PIN_LED_PARAM, now_us);
        step_led(led_mode, UI_PIN_LED_MODE, now_us);
    }

    void step_led(LedBlinkState &led, uint pin, uint32_t now_us) {
        if (led.toggles_remaining > 0u && (int32_t)(now_us - led.next_toggle_us) >= 0) {
            led.blink_on = !led.blink_on;
            led.toggles_remaining--;
            led.next_toggle_us += kBlinkHalfPeriodUs;
        }

        const bool out = (led.toggles_remaining > 0u) ? led.blink_on : led.base_on;
        gpio_put(pin, out ? 1 : 0);
    }

    void sync_leds(uint32_t now_us) {
        // Param LED: off = speed, on = depth.
        led_param.base_on = mode_is_depth;
        // Mode LED: off = chorus, on = vibrato.
        led_mode.base_on = effect && !effect->mode_chorus;
        update_leds(now_us);
    }
};
#endif

inline Vibe::Vibe(float *efxoutl_, float *efxoutr_) : efxoutl(efxoutl_), efxoutr(efxoutr_) {
    set_voicing(VibeVoicing::ClassicChorus);
    smoothed_user = params.user;
    lfo.reseed(rng_seed ^ 0xA511E9B3u);
    update_time_constants();
}

inline void Vibe::prepare(float new_sample_rate_hz) {
    sample_rate_hz = clampf(new_sample_rate_hz, kMinVibeSampleRateHz, kMaxVibeSampleRateHz);
    inv_sample_rate = 1.0f / sample_rate_hz;
    update_time_constants();
    init_vibes();
    reset_audio_state(false);
}

inline float Vibe::vibefilter(float data, fparams *ftype) {
    const float y0_raw = data * ftype->n0 + ftype->x1 * ftype->n1 - ftype->y1 * ftype->d1;
    const float y0 = zap_denormal(y0_raw);
    ftype->y1 = y0;
    ftype->x1 = zap_denormal(data);
    return y0;
}

inline void Vibe::update_time_constants() {
    const float lag = clampf(smoothed_user.lamp_lag, 0.35f, 2.50f);
    const float attack_sec = clampf(params.tuning.lamp_attack_sec * lag, 0.001f, 0.250f);
    const float release_sec = clampf(params.tuning.lamp_release_sec * lag, 0.001f, 0.500f);

    lamp_attack = 1.0f - expf(-inv_sample_rate / attack_sec);
    lamp_release = 1.0f - expf(-inv_sample_rate / release_sec);
}

inline void Vibe::reseed(uint32_t seed) {
    rng_seed = seed ? seed : 0x13579BDFu;
    sanitize_user_params(&params.user);
    smoothed_user = params.user;
    update_time_constants();
    init_vibes();
    reset_audio_state(true);
}

inline void Vibe::set_user_params(const VibeUserParams &user) {
    params.user = user;
    sanitize_user_params(&params.user);
}

// Standalone callers receive useful model defaults. Wrappers must apply their
// authoritative user parameters afterwards; this is a character profile, not
// a host factory program or a second persistent project state.
inline void Vibe::set_voicing(VibeVoicing voicing_id) {
    const VibePreset preset = make_vibe_preset(voicing_id);
    params.user = preset.user;
    params.tuning = preset.tuning;
    params.musical = preset.musical;
    params.profile = preset.profile;
    params.lfo_shape = preset.lfo_shape;
    params.feedback_profile = preset.feedback_profile;
    params.legacy_saturation = preset.legacy_saturation;
    params.voicing = voicing_id;
    mode_chorus = preset.chorus_mode;
    sanitize_user_params(&params.user);
    smoothed_user = params.user;
    update_time_constants();
    init_vibes();
    reset_audio_state(false);
}

inline void Vibe::set_quality_mode(VibeQualityMode mode) {
    VibeQualityMode next = VibeQualityMode::Standard;
    switch (mode) {
        case VibeQualityMode::Eco:
        case VibeQualityMode::Standard:
        case VibeQualityMode::High:
            next = mode;
            break;
        default:
            next = VibeQualityMode::Standard;
            break;
    }
    if (next == quality) {
        return;
    }
    if (quality == VibeQualityMode::High || next == VibeQualityMode::High) {
        input_sat_os_l.reset();
        input_sat_os_r.reset();
        output_sat_os_l.reset();
        output_sat_os_r.reset();
        feedback_sat_os_l.reset();
        feedback_sat_os_r.reset();
    }
    quality = next;
}

inline void Vibe::snap_smoothed_params() {
    sanitize_user_params(&params.user);
    smoothed_user = params.user;
    optical_user = params.user;
    nonlinear_targets[0] = params.user.input_drive;
    nonlinear_targets[1] = params.user.feedback;
    nonlinear_targets[2] = params.user.sat_asymmetry;
    nonlinear_targets[3] = params.user.sat_out_trim;
    nonlinear_automation_active = false;
    update_time_constants();
    reference_lamp.set_lag(optical_user.lamp_lag);
    studio_lamp.set_lag(optical_user.lamp_lag);
}

inline void Vibe::clear_audio_history_keep_modulation() {
    fbl = 0.0f;
    fbr = 0.0f;
    fb_mid_l = {};
    fb_mid_r = {};
    fb_env_l = 0.0f;
    fb_env_r = 0.0f;
    input_env_l = 0.0f;
    input_env_r = 0.0f;
    wet_env_l = 0.0f;
    wet_env_r = 0.0f;
    wet_smooth_l = 0.0f;
    wet_smooth_r = 0.0f;
    tone_lp_l = 0.0f;
    tone_lp_r = 0.0f;
    noise_color_l = 0.0f;
    noise_color_r = 0.0f;
    pre_hpf_x1_l = 0.0f;
    pre_hpf_y1_l = 0.0f;
    pre_hpf_x1_r = 0.0f;
    pre_hpf_y1_r = 0.0f;
    output_trim_smoothed = 1.0f;
    wet_comp_l_raw_state = 1.0f;
    wet_comp_r_raw_state = 1.0f;
    input_sat_os_l.reset();
    input_sat_os_r.reset();
    output_sat_os_l.reset();
    output_sat_os_r.reset();
    feedback_sat_os_l.reset();
    feedback_sat_os_r.reset();
    for (int i = 0; i < 8; ++i) {
        stage[i].vc = {};
        stage[i].vcvo = {};
        stage[i].ecvc = {};
        stage[i].vevo = {};
        stage[i].oldcvolt = 0.0f;
        greybox_stage[i] = {};
    }
}

inline void Vibe::set_param(VibeParamId id, float value) {
    float *slot = vibe_param_slot(params.user, id);
    if (!slot) {
        return;
    }

    const VibeParamSpec spec = vibe_param_spec(id);
    *slot = clampf(value, spec.min_value, spec.max_value);
    sanitize_user_params(&params.user);
}

inline void Vibe::set_param_normalized(VibeParamId id, float normalized) {
    const VibeParamSpec spec = vibe_param_spec(id);
    const float t = clampf(normalized, 0.0f, 1.0f);
    if (id == VibeParamId::LfoRateHz) {
        set_param(id, map_lfo_rate_normalized(t));
        return;
    }
    set_param(id, spec.min_value + t * (spec.max_value - spec.min_value));
}

inline float Vibe::get_param(VibeParamId id) const {
    const float *slot = vibe_param_slot(params.user, id);
    return slot ? *slot : 0.0f;
}

inline float Vibe::get_param_normalized(VibeParamId id) const {
    const VibeParamSpec spec = vibe_param_spec(id);
    const float value = get_param(id);
    if (id == VibeParamId::LfoRateHz) {
        return unmap_lfo_rate_normalized(value);
    }
    const float span = spec.max_value - spec.min_value;
    return (span > 0.0f) ? clampf((value - spec.min_value) / span, 0.0f, 1.0f) : 0.0f;
}

inline void Vibe::update_smoothed_user_params(int frames) {
    sanitize_user_params(&params.user);

    const float block_time = (float)frames / sample_rate_hz;
    const float smooth_hz = clampf(params.tuning.control_smoothing_hz, 1.0f, 80.0f);
    const float alpha = 1.0f - expf(-2.0f * kPi * smooth_hz * block_time);

    auto smooth_to_target = [alpha](float &current, float target) {
        current += alpha * (target - current);
    };

    // Encoder-facing controls are smoothed per block to avoid zipper noise and coefficient jumps.
    smooth_to_target(smoothed_user.depth, params.user.depth);
    if (!nonlinear_automation_active) smooth_to_target(smoothed_user.feedback, params.user.feedback);
    smooth_to_target(smoothed_user.mix, params.user.mix);
    if (!nonlinear_automation_active) smooth_to_target(smoothed_user.input_drive, params.user.input_drive);
    smooth_to_target(smoothed_user.output_gain, params.user.output_gain);
    smooth_to_target(smoothed_user.stereo_width, params.user.stereo_width);
    smooth_to_target(smoothed_user.sweep_min, params.user.sweep_min);
    smooth_to_target(smoothed_user.sweep_max, params.user.sweep_max);
    smooth_to_target(smoothed_user.lfo_rate_hz, params.user.lfo_rate_hz);
    smooth_to_target(smoothed_user.drift_amount, params.user.drift_amount);
    smooth_to_target(smoothed_user.drift_rate_hz, params.user.drift_rate_hz);
    smooth_to_target(smoothed_user.noise_amount, params.user.noise_amount);
    smooth_to_target(smoothed_user.lamp_lag, params.user.lamp_lag);
    smooth_to_target(smoothed_user.tempo_sync, params.user.tempo_sync);
    smooth_to_target(smoothed_user.tempo_bpm, params.user.tempo_bpm);
    smooth_to_target(smoothed_user.tempo_division_beats, params.user.tempo_division_beats);
    smooth_to_target(smoothed_user.pre_hpf_hz, params.user.pre_hpf_hz);
    smooth_to_target(smoothed_user.tone_tilt, params.user.tone_tilt);
    // Nonlinear controls advance per sample in out(), independent of callbacks.
    if (!nonlinear_automation_active) {
        smooth_to_target(smoothed_user.sat_asymmetry, params.user.sat_asymmetry);
        smooth_to_target(smoothed_user.sat_out_trim, params.user.sat_out_trim);
    }
    sanitize_user_params(&smoothed_user);
}

inline float Vibe::bjt_shape_core(float data, float drive) {
    if (params.legacy_saturation) {
        // Legacy path kept only for A/B comparison with historical behavior.
        return fast_soft_clip(data * drive) * params.tuning.bjt_gain_trim;
    }
    // Circuit-inspired musical transfer; High uses lightweight midpoint smoothing.
    return vibe_bjt_transfer(data, drive, smoothed_user.sat_asymmetry,
                             params.tuning.bjt_gain_trim, smoothed_user.sat_out_trim);
}

inline float Vibe::bjt_shape(float data, float drive) {
    return bjt_shape_core(data, drive);
}

inline float Vibe::bjt_shape_midpoint(float data, float drive, VibeOversampleState &state) {
    bool midpoint_enabled = quality == VibeQualityMode::High;
#if defined(VIBE_DESKTOP_ANALYSIS)
    if(analysis_aa_override && !params.legacy_saturation) {
        const int location=(&state==&output_sat_os_l || &state==&output_sat_os_r) ? 2:0;
        const int lane=(&state==&input_sat_os_r || &state==&output_sat_os_r) ? 1:0;
        const auto mode=analysis_aa_modes[location];
        if(mode!=NonlinearAA::MidpointLegacy) {
            const double a=.84*double(drive), b=double(smoothed_user.sat_asymmetry)*drive;
            const double g=double(params.tuning.bjt_gain_trim)*smoothed_user.sat_out_trim;
            return analysis_aa_states[location*2+lane].process(data,mode,
                [&](float x){return bjt_shape_core(x,drive);},[&](double x){
                    const double bias=b*(27+b*b)/(27+9*b*b);
                    return g*((VibeAAState::primitive(a*x+b)-VibeAAState::primitive(b))/a-bias*x);
                });
        }
    }
    if (analysis_aa_override) midpoint_enabled = true;
#endif
    if (!midpoint_enabled || params.legacy_saturation) {
        return bjt_shape_core(data, drive);
    }
    const float y_cur = bjt_shape_core(data, drive);
    if (!state.primed) {
        state.x1 = data;
        state.y1 = y_cur;
        state.lp = y_cur;
        state.primed = true;
        return zap_denormal(y_cur);
    }
    const float mid = 0.5f * (state.x1 + data);
    const float y_mid = bjt_shape_core(mid, drive);
    const float y = 0.25f * state.y1 + 0.5f * y_mid + 0.25f * y_cur;
    state.x1 = data;
    state.y1 = y_cur;
    state.lp += 0.72f * (y - state.lp);
    return zap_denormal(state.lp);
}

inline float Vibe::soft_clip_cubic_midpoint(float data, VibeOversampleState &state) {
    bool midpoint_enabled = quality == VibeQualityMode::High;
#if defined(VIBE_DESKTOP_ANALYSIS)
    if(analysis_aa_override && !params.legacy_saturation && analysis_aa_modes[1]!=NonlinearAA::MidpointLegacy) {
        const int lane=(&state==&feedback_sat_os_r) ? 1:0;
        return analysis_aa_states[2+lane].process(data,analysis_aa_modes[1],soft_clip_cubic,VibeAAState::primitive);
    }
    if (analysis_aa_override) midpoint_enabled = true;
#endif
    if (!midpoint_enabled || params.legacy_saturation) {
        return soft_clip_cubic(data);
    }
    const float y_cur = soft_clip_cubic(data);
    if (!state.primed) {
        state.x1 = data;
        state.y1 = y_cur;
        state.lp = y_cur;
        state.primed = true;
        return zap_denormal(y_cur);
    }
    const float mid = 0.5f * (state.x1 + data);
    const float y_mid = soft_clip_cubic(mid);
    const float y = 0.25f * state.y1 + 0.5f * y_mid + 0.25f * y_cur;
    state.x1 = data;
    state.y1 = y_cur;
    state.lp += 0.72f * (y - state.lp);
    return zap_denormal(state.lp);
}
inline float Vibe::hp_pre(float x, float hz, float &x1, float &y1) {
    const float h = clampf(hz, params.tuning.pre_hpf_hz_min, params.tuning.pre_hpf_hz_max);
    const float a = expf(-2.0f * kPi * h * inv_sample_rate);
    const float y = a * (y1 + x - x1);
    x1 = zap_denormal(x);
    y1 = zap_denormal(y);
    return y;
}

inline float Vibe::feedback_profile_process(float x, FeedbackProfile profile, VibeProfile vibe_profile, FeedbackMidState &mid_state) {
    const FeedbackProfileCoefs coefs = feedback_profile_coefs(profile);
    const float hp_fc = clampf(coefs.hp_fc_hz, 250.0f, 700.0f);
    const float lp_fc = clampf(coefs.lp_fc_hz, 1000.0f, 1800.0f);
    const float hp_a = expf(-2.0f * kPi * hp_fc * inv_sample_rate);
    const float lp_profile_scale = (vibe_profile == VibeProfile::Modern) ? 1.08f : 0.84f;
    const float lp_a = 1.0f - expf(-2.0f * kPi * (lp_fc * lp_profile_scale) * inv_sample_rate);

    // Cascaded 1-pole HP + 1-pole LP yields a lightweight mid band around ~700-1.2 kHz.
    const float hp_y = hp_a * (mid_state.hp_y1 + x - mid_state.hp_x1);
    mid_state.hp_x1 = zap_denormal(x);
    mid_state.hp_y1 = zap_denormal(hp_y);

    mid_state.lp_y1 = zap_denormal(mid_state.lp_y1 + lp_a * (hp_y - mid_state.lp_y1));
    const float mid = mid_state.lp_y1;
    const float high = hp_y - mid;
    const float shaped = coefs.dry * x + coefs.mid * mid + coefs.high * high;
    if (vibe_profile == VibeProfile::Classic) {
        const float mid_grit = soft_clip_cubic(mid * 1.6f) * 0.08f;
        return clampf(shaped + mid_grit, -1.25f, 1.25f);
    }
    return clampf(shaped, -1.25f, 1.25f);
}

inline float Vibe::wet_antialias_process(float x, float coeff, float &state) {
    state = zap_denormal(state + coeff * (x - state));
    return state;
}

inline float Vibe::tone_tilt_process(float x, float tilt, float &lp) {
    const float fc = clampf(params.tuning.tilt_hz, 350.0f, 2600.0f);
    const float a = 1.0f - expf(-2.0f * kPi * fc * inv_sample_rate);
    lp = zap_denormal(lp + a * (x - lp));
    const float high = x - lp;
    const float amt = clampf(tilt, -1.0f, 1.0f);
    return x + amt * (0.85f * high - 0.65f * lp);
}

inline void Vibe::init_vibes() {
    k = 2.0f * sample_rate_hz;
    R1 = 4700.0f;
    C2 = 1e-6f;
    beta = 150.0f;
    gain_bjt = -beta / (beta + 1.0f);

    float base_C1[8] = {
        0.015e-6f, 0.22e-6f, 470e-12f, 0.0047e-6f,
        0.015e-6f, 0.22e-6f, 470e-12f, 0.0047e-6f
    };

    mod_res_l = clampf(mod_res_l, params.tuning.ldr_min_ohms, params.tuning.ldr_max_ohms);
    mod_res_r = clampf(mod_res_r, params.tuning.ldr_min_ohms, params.tuning.ldr_max_ohms);

    uint32_t component_rng = rng_seed ^ 0x51F15EEDu;
    if (nominal_components) {
        channel_lamp_slew_l = 1.0f;
        channel_lamp_slew_r = 1.0f;
    } else {
        channel_lamp_slew_l = clampf(1.0f + params.tuning.stage_time_spread * noise_bipolar(component_rng), 0.85f, 1.15f);
        channel_lamp_slew_r = clampf(1.0f + params.tuning.stage_time_spread * noise_bipolar(component_rng), 0.85f, 1.15f);
    }
    for (int i = 0; i < 8; i++) {
        const float mismatch_scale = (params.profile == VibeProfile::Modern) ? 0.75f : 1.15f;
        // The measured capacitor sequence establishes the double-beat. Keep
        // unit-to-unit tolerance subtle enough that it does not erase it.
        const float cap_tolerance = (params.profile == VibeProfile::Modern) ? 0.010f : 0.025f;
        float cap_var = nominal_components ? 1.0f : (1.0f + cap_tolerance * noise_bipolar(component_rng));
        C1[i] = base_C1[i] * cap_var;
        // Table 1 average LDR measurements, normalized to stage 3. This keeps
        // the four cells optically distinct instead of using random mismatch
        // alone, while the small random term still represents unit variance.
        static constexpr float kMeasuredLdrMeanScale[4] = {
            0.405f / 0.290f, 0.233f / 0.290f, 1.0f, 0.240f / 0.290f
        };
        const float measured_ldr_amount = (params.profile == VibeProfile::Classic || processing_variant == ProcessingVariant::Reference) ? 1.0f : 0.45f;
        stage[i].ldr_mismatch = lerpf(1.0f, kMeasuredLdrMeanScale[i & 3], measured_ldr_amount)
                                * (nominal_components ? 1.0f : (1.0f + (0.012f * mismatch_scale) * noise_bipolar(component_rng)));
        // Channel lamp slew (not per-stage) gives mild optical inertia mismatch between L/R.
        stage[i].oldcvolt = 0.0f;
        en1[i] = k * R1 * C1[i];
        en0[i] = 1.0f;
        stage[i].vc = {};
        stage[i].vcvo = {};
        stage[i].ecvc = {};
        stage[i].vevo = {};
        greybox_stage[i] = {};
        greybox_coefs[i] = {};
        greybox_targets[i] = {};
#if VIBE_LIMIT_470PF_STAGE
        if (C1[i] < 1.0e-9f) {
            const float max_corner_hz = clampf(VIBE_470PF_MAX_CORNER_HZ, 6000.0f, 22000.0f);
            const float min_total_r = 1.0f / (2.0f * kPi * max_corner_hz * C1[i]);
            min_stage_res[i] = fmaxf(0.0f, min_total_r - 4700.0f);
        } else {
            min_stage_res[i] = 0.0f;
        }
#else
        min_stage_res[i] = 0.0f;
#endif
    }
    for (int lane = 0; lane < 2; ++lane) {
        OpticalCalibration c = custom_optical_calibration ? reference_lamp.calibration() : OpticalCalibration{};
        if (custom_optical_calibration) {
            c.tolerance = custom_optical_tolerance;
        } else {
            c.lampAttack = params.tuning.lamp_attack_sec * 2.4f;
            c.lampRelease = params.tuning.lamp_release_sec * 1.75f;
            c.ldrCurve = 1.2f * clampf(params.tuning.ldr_curve / 7.6009f, 0.5f, 2.0f);
            // Absolute cells carry their own statistics; do not apply Legacy's
            // relative mean scaling a second time. Both lanes use one cell identity.
            c.tolerance = 0.012f;
        }
        if (nominal_components) {
            c.tolerance = 0.0f;
        }
        (lane == 0 ? reference_lamp : studio_lamp).prepare(sample_rate_hz);
        (lane == 0 ? reference_lamp : studio_lamp).configure(c, rng_seed);
        (lane == 0 ? reference_lamp : studio_lamp).set_lag(params.user.lamp_lag);
        (lane == 0 ? reference_lamp : studio_lamp).reset();
        optical_frames[lane] = (lane == 0 ? reference_lamp : studio_lamp).frame();
    }
    // Prime both engines so debug/desktop code can flip legacy_saturation while
    // modulation is frozen without leaving the inactive coefficient set at zero.
    modulate_allpass(mod_res_l, mod_res_r);
    modulate_legacy_network(mod_res_l, mod_res_r);
    for (int i = 0; i < 8; ++i) {
        greybox_coefs[i] = greybox_targets[i];
    }
}

inline void Vibe::set_filter_coefs(fparams &target, float n0, float n1, float d1) {
    target.n0 = clampf(n0, -8.0f, 8.0f);
    target.n1 = clampf(n1, -8.0f, 8.0f);
    // Keep the single-pole sections strictly inside the unit circle while coefficients move.
    target.d1 = clampf(d1, -0.9995f, 0.9995f);
}

inline void Vibe::reset_audio_state(bool reset_lfo) {
    optical_user = params.user;
    for (int lane = 0; lane < 2; ++lane) {
        (lane == 0 ? reference_lamp : studio_lamp).reset();
        optical_frames[lane] = (lane == 0 ? reference_lamp : studio_lamp).frame();
    }
    lamp_state_l = 0.0f;
    lamp_state_r = 0.0f;
    lamp_memory_l = 0.0f;
    lamp_memory_r = 0.0f;
    mod_res_l = params.tuning.ldr_dark_ohms;
    mod_res_r = params.tuning.ldr_dark_ohms;
    fbl = 0.0f;
    fbr = 0.0f;
    fb_mid_l = {};
    fb_mid_r = {};
    fb_env_l = 0.0f;
    fb_env_r = 0.0f;
    input_env_l = 0.0f;
    input_env_r = 0.0f;
    wet_env_l = 0.0f;
    wet_env_r = 0.0f;
    wet_smooth_l = 0.0f;
    wet_smooth_r = 0.0f;
    tone_lp_l = 0.0f;
    tone_lp_r = 0.0f;
    noise_color_l = 0.0f;
    noise_color_r = 0.0f;
    noise_rng = rng_seed ^ 0x9E3779B9u;
    processed_sample_count = 0u;
    nonlinear_automation_active = false;
    pre_hpf_x1_l = 0.0f;
    pre_hpf_y1_l = 0.0f;
    pre_hpf_x1_r = 0.0f;
    pre_hpf_y1_r = 0.0f;
    output_trim_smoothed = 1.0f;
    wet_comp_l_raw_state = 1.0f;
    wet_comp_r_raw_state = 1.0f;
#if defined(VIBE_DESKTOP_ANALYSIS)
    for(auto& s:analysis_aa_states) s.reset();
#endif
    input_sat_os_l.reset();
    input_sat_os_r.reset();
    output_sat_os_l.reset();
    output_sat_os_r.reset();
    feedback_sat_os_l.reset();
    feedback_sat_os_r.reset();

    for (int i = 0; i < 8; ++i) {
        stage[i].vc = {};
        stage[i].vcvo = {};
        stage[i].ecvc = {};
        stage[i].vevo = {};
        stage[i].oldcvolt = 0.0f;
        greybox_stage[i] = {};
        greybox_coefs[i] = {};
        greybox_targets[i] = {};
    }

    if (reset_lfo) {
        lfo.reseed(rng_seed ^ 0xA511E9B3u);
#if defined(VIBE_DESKTOP_ANALYSIS)
        analysis_freeze_modulation = false;
#endif
    }

    // Reset should land on the static filter positions, not slew audibly from 0.
    modulate_allpass(mod_res_l, mod_res_r);
    modulate_legacy_network(mod_res_l, mod_res_r);
    for (int i = 0; i < 8; ++i) {
        greybox_coefs[i] = greybox_targets[i];
    }
}

inline void Vibe::modulate_allpass(float res_l, float res_r) {
    // Measured on the original unit used in the DAFx-19 study (Table 1).
    static constexpr float kEmitterGain[4] = {1.01f, 0.98f, 0.97f, 0.95f};
    static constexpr float kCollectorGain[4] = {1.11f, 1.09f, 1.10f, 1.09f};
    constexpr float kDcBlockCap = 1.0e-6f;
    const bool reference_variant = (processing_variant == ProcessingVariant::Reference);
    const bool use_reference_optical = reference_variant || (optical_mode == OpticalMode::ReferenceOptical);
    for (int i = 0; i < 8; i++) {
        const float base_res = (i < 4) ? res_l : res_r;
        float min_stage_res_val = params.tuning.ldr_min_ohms;
#if VIBE_LIMIT_470PF_STAGE
        min_stage_res_val = fmaxf(min_stage_res_val, min_stage_res[i]);
#endif
        const int lane_idx = reference_variant ? 0 : (i / 4);
        const float stage_res = clampf(use_reference_optical ? optical_frames[lane_idx].resistance[i&3] : base_res * stage[i].ldr_mismatch,
                                       use_reference_optical ? fmaxf(min_stage_res[i], reference_lamp.cell_min(i&3)) : min_stage_res_val,
                                       use_reference_optical ? reference_lamp.cell_max(i&3) : params.tuning.ldr_max_ohms);
        const float currentRv = 4700.0f + stage_res;
        const int cell = i & 3;
        const float model_amount = (reference_variant || params.profile == VibeProfile::Classic) ? 1.0f : 0.45f;
        const float emitter_gain = lerpf(1.0f, kEmitterGain[cell], model_amount);
        const float collector_gain = lerpf(1.0f, kCollectorGain[cell], model_amount);
        const float effective_dc_cap = kDcBlockCap / fmaxf(model_amount, 0.001f);
        greybox_targets[i] = greybox_stage_coefficients(currentRv, C1[i], effective_dc_cap,
                                                        emitter_gain, collector_gain, sample_rate_hz);
    }
}

inline void Vibe::modulate_legacy_network(float res_l, float res_r) {
    for (int i = 0; i < 8; i++) {
        const float base_res = (i < 4) ? res_l : res_r;
        // Clamp the stage LDR emulation after mismatch so the network never sees non-physical extremes.
        float min_stage_res_val = params.tuning.ldr_min_ohms;
#if VIBE_LIMIT_470PF_STAGE
        min_stage_res_val = fmaxf(min_stage_res_val, min_stage_res[i]);
#endif
        const float stage_res = clampf(optical_mode == OpticalMode::ReferenceOptical ? optical_frames[i/4].resistance[i&3] : base_res * stage[i].ldr_mismatch,
                                       optical_mode == OpticalMode::ReferenceOptical ? fmaxf(min_stage_res[i], reference_lamp.cell_min(i&3)) : min_stage_res_val,
                                       optical_mode == OpticalMode::ReferenceOptical ? reference_lamp.cell_max(i&3) : params.tuning.ldr_max_ohms);
        const float currentRv = 4700.0f + stage_res;
        const float R1pRv = R1 + currentRv;
        const float C2pC1 = C2 + C1[i];

        const float cd1_val  = k * R1pRv * C1[i];
        const float cn1_val  = k * gain_bjt * currentRv * C1[i];
        const float ecd1_val = k * cd1_val * C2 / C2pC1;
        const float ecn1_val = k * gain_bjt * R1 * cd1_val * C2 / (currentRv * C2pC1);
        const float on1_val  = k * currentRv * C2;

        const float cd0_val  = 1.0f + C1[i] / C2;
        const float ecd0_val = 1.0f;
        const float od0_val  = 1.0f + C2 / C1[i];
        const float ed0_val  = 1.0f + C1[i] / C2;
        const float cn0_val  = gain_bjt * (1.0f + C1[i] / C2);
        const float on0_val  = 1.0f;
        const float ecn0_val = 0.0f;

        float tmp = 1.0f / (cd1_val + cd0_val);
        set_filter_coefs(stage[i].vc, tmp * (cn1_val + cn0_val), tmp * (cn0_val - cn1_val), tmp * (cd0_val - cd1_val));

        tmp = 1.0f / (ecd1_val + ecd0_val);
        set_filter_coefs(stage[i].ecvc, tmp * (ecn1_val + ecn0_val), tmp * (ecn0_val - ecn1_val), tmp * (ecd0_val - ecd1_val));

        tmp = 1.0f / (on1_val + od0_val);
        set_filter_coefs(stage[i].vcvo, tmp * (on1_val + on0_val), tmp * (on0_val - on1_val), tmp * (od0_val - on1_val));

        const float ed1_val = k * R1pRv * C1[i];
        tmp = 1.0f / (ed1_val + ed0_val);
        set_filter_coefs(stage[i].vevo, tmp * (en1[i] + en0[i]), tmp * (en0[i] - en1[i]), tmp * (ed0_val - ed1_val));
    }
}

inline void Vibe::modulate(float res_l, float res_r) {
    if (params.legacy_saturation) {
        modulate_legacy_network(res_l, res_r);
    } else {
        modulate_allpass(res_l, res_r);
    }
}


inline float Vibe::greybox_phase_network_process(float x, int first_stage, float coeff_slew) {
    float y = x;
    const int end = first_stage + 4;
    for (int j = first_stage; j < end; ++j) {
        GreyBoxStageCoefficients &c = greybox_coefs[j];
        const GreyBoxStageCoefficients &target = greybox_targets[j];
        c.b0 += coeff_slew * (target.b0 - c.b0);
        c.b1 += coeff_slew * (target.b1 - c.b1);
        c.a1 += coeff_slew * (target.a1 - c.a1);
        c.a1 = clampf(c.a1, -0.9995f, 0.9995f);
        y = greybox_stage[j].process(y, c);
    }
    return y;
}

inline float Vibe::studio_output_gain(float input_drive, float feedback, float mix, float auto_level, float output_gain) {
    const float stress = 0.55f * clampf((input_drive - 0.5f) / 5.5f, 0.0f, 1.0f)
                       + 0.18f * clampf(feedback / 0.70f, 0.0f, 1.0f)
                       + 0.27f * mix * mix;
    const float auto_trim = (1.0f / (1.0f + 0.35f * stress)) * (1.0f - params.tuning.gain_comp_depth * (mix - 0.5f));
    float target_trim = 1.0f + (auto_trim - 1.0f) * auto_level;
#if defined(VIBE_DESKTOP_ANALYSIS)
    if (analysis_no_auto_level) target_trim = 1.0f;
#endif
    output_trim_smoothed += (0.018f + 0.042f * auto_level) * (target_trim - output_trim_smoothed);
    return output_gain * output_trim_smoothed;
}

inline void Vibe::studio_process_wet(float &wet_l, float &wet_r, float stereo_width, float mono_compat,
                         float chorus_stereo_focus, float notch_focus, float classic_stereo_reduction,
                         float depth, float mix_center, float mix, float wet_env_attack,
                         float wet_env_release, float auto_level, uint32_t sample_index) {
    constexpr float wet_env_floor = 1.0e-4f;
    constexpr float wet_comp_min = 0.84140f; // -1.5 dB
    constexpr float wet_comp_max = 1.18850f; // +1.5 dB
    // Wet-only mid/side focus adds width while keeping wide voices useful in mono.
    const float wet_mid = 0.5f * (wet_l + wet_r);
    const float wet_side_raw = 0.5f * (wet_l - wet_r);
    const float wide_voice = clampf((stereo_width - 0.70f) * (1.0f / 0.55f), 0.0f, 1.0f);
    const float guard_amount = mono_compat * wide_voice * (0.45f + 0.55f * chorus_stereo_focus);
    const float guarded_focus = 1.0f - 0.35f * guard_amount;
    const float side_focus = 1.0f + 0.13f * chorus_stereo_focus * notch_focus * clampf(guarded_focus, 0.55f, 1.0f);
    const float wet_side_width = clampf(classic_stereo_reduction * side_focus * (1.0f - 0.16f * guard_amount * depth), 0.0f, 1.22f);
    const float wet_side = wet_side_raw * wet_side_width;
    const float wet_mid_anchor = 1.0f + depth * ((0.045f * chorus_stereo_focus * (0.55f + 0.45f * mix_center))
                                                 + (0.035f * mono_compat * wide_voice));
    wet_l = wet_mid * wet_mid_anchor + wet_side;
    wet_r = wet_mid * wet_mid_anchor - wet_side;

    // Cheap one-pole wet energy estimator + bounded wet compensation driven by depth.
    const float wet_energy_l = wet_l * wet_l;
    const float wet_energy_r = wet_r * wet_r;
    wet_env_l += ((wet_energy_l > wet_env_l) ? wet_env_attack : wet_env_release) * (wet_energy_l - wet_env_l);
    wet_env_r += ((wet_energy_r > wet_env_r) ? wet_env_attack : wet_env_release) * (wet_energy_r - wet_env_r);
    wet_env_l = clampf(wet_env_l, 0.0f, 64.0f);
    wet_env_r = clampf(wet_env_r, 0.0f, 64.0f);

    const float wet_ref = 0.12f + 0.22f * clampf(depth, 0.0f, 1.0f);
    const float inv_env_l = wet_ref / fmaxf(wet_env_l, wet_env_floor);
    const float inv_env_r = wet_ref / fmaxf(wet_env_r, wet_env_floor);
    const float depth_comp_amt = clampf(depth * (0.55f + 0.45f * mix), 0.0f, 1.0f);
    if ((sample_index & 0x3u) == 0u) {
        wet_comp_l_raw_state = clampf(powf(inv_env_l, 0.20f), wet_comp_min, wet_comp_max);
        wet_comp_r_raw_state = clampf(powf(inv_env_r, 0.20f), wet_comp_min, wet_comp_max);
    }
    float wet_comp_l = 1.0f + (wet_comp_l_raw_state - 1.0f) * depth_comp_amt * auto_level;
    float wet_comp_r = 1.0f + (wet_comp_r_raw_state - 1.0f) * depth_comp_amt * auto_level;
#if defined(VIBE_DESKTOP_ANALYSIS)
    if (analysis_no_wet_comp) wet_comp_l = wet_comp_r = 1.0f;
#endif

    // The measured grey-box cells attenuate more below their moving shelf
    // than ideal all-passes. Keep vibrato near unity without flattening
    // that spectral motion or applying a fast, audible level follower.
    const float vibrato_trim = clampf(1.015f - 0.025f * (1.0f - auto_level) * depth * depth,
                                      0.98f, 1.015f);
    const float wet_mode_trim = mode_chorus ? 1.0f : vibrato_trim;
    wet_l *= wet_comp_l * wet_mode_trim;
    wet_r *= wet_comp_r * wet_mode_trim;

}

inline void Vibe::out(float *smpsl, float *smpsr, int frames) {
    frames = (frames < 0) ? 0 : ((frames > PERIOD) ? PERIOD : frames);
    if (frames == 0) return;

    const float targets[4] = {params.user.input_drive, params.user.feedback,
                             params.user.sat_asymmetry, params.user.sat_out_trim};
    for (int control = 0; control < 4; ++control) {
        if (processed_sample_count && targets[control] != nonlinear_targets[control])
            nonlinear_automation_active = true;
        nonlinear_targets[control] = targets[control];
    }

    const VibeUserParams prev = smoothed_user;
    update_smoothed_user_params(frames);
    update_time_constants();
    // Invariant: stage integrator state is always bounded by tuning to avoid runaway poles.
    const float stage_limit = clampf(params.tuning.stage_state_limit, 2.0f, 12.0f);
    // Invariant: per-sample coefficients below are block constants; avoid recomputing transcendental math.
    const float fb_env_attack = 1.0f - expf(-2.0f * kPi * 320.0f * inv_sample_rate);
    const float fb_env_release = 1.0f - expf(-2.0f * kPi * 48.0f * inv_sample_rate);
    const float wet_env_attack = 1.0f - expf(-2.0f * kPi * 45.0f * inv_sample_rate);
    const float wet_env_release = 1.0f - expf(-2.0f * kPi * 6.0f * inv_sample_rate);
    const float input_env_attack = 1.0f - expf(-2.0f * kPi * 180.0f * inv_sample_rate);
    const float input_env_release = 1.0f - expf(-2.0f * kPi * 16.0f * inv_sample_rate);

    depth_ramp.begin(prev.depth, smoothed_user.depth, frames);
    fb_ramp.begin(prev.feedback, smoothed_user.feedback, frames);
    mix_ramp.begin(prev.mix, smoothed_user.mix, frames);
    drive_ramp.begin(prev.input_drive, smoothed_user.input_drive, frames);
    gain_ramp.begin(prev.output_gain, smoothed_user.output_gain, frames);
    sweep_min_ramp.begin(prev.sweep_min, smoothed_user.sweep_min, frames);
    sweep_max_ramp.begin(prev.sweep_max, smoothed_user.sweep_max, frames);
    pre_hpf_ramp.begin(prev.pre_hpf_hz, smoothed_user.pre_hpf_hz, frames);
    tone_tilt_ramp.begin(prev.tone_tilt, smoothed_user.tone_tilt, frames);
    sat_asym_ramp.begin(prev.sat_asymmetry, smoothed_user.sat_asymmetry, frames);
    sat_trim_ramp.begin(prev.sat_out_trim, smoothed_user.sat_out_trim, frames);
    const float nonlinear_control_alpha = -expm1f(-2.0f * kPi *
        clampf(params.tuning.control_smoothing_hz, 1.0f, 80.0f) * inv_sample_rate);

    const float optical_control_alpha = -expm1f(-2.0f * kPi * clampf(params.tuning.control_smoothing_hz, 1.0f, 100.0f) * inv_sample_rate);
    const float drift_alpha = 1.0f - expf(-2.0f * kPi * clampf(smoothed_user.drift_rate_hz, 0.005f, 0.5f) * inv_sample_rate);
    const float profile_smooth_scale = (params.profile == VibeProfile::Modern) ? 1.12f : 0.92f;
    const float smooth_hz = (4.0f + 120.0f * clampf(params.tuning.lfo_shape_smoothing, 0.01f, 1.0f)) * profile_smooth_scale;
    const float lfo_smoothing = 1.0f - expf(-2.0f * kPi * smooth_hz * inv_sample_rate);
    const float auto_level = clampf(params.musical.auto_level_amount, 0.0f, 1.0f);
    const float chorus_notch_depth = mode_chorus ? clampf(params.musical.chorus_notch_depth, 0.0f, 1.25f) : 0.0f;
    const float chorus_stereo_focus = mode_chorus ? clampf(params.musical.chorus_stereo_focus, 0.0f, 1.0f) : 0.0f;
    const float mono_compat = mode_chorus ? clampf(params.musical.mono_compat, 0.0f, 1.0f) : 0.0f;
    const float noise_amount = clampf(smoothed_user.noise_amount, 0.0f, 1.0f);
    const float noise_gain_base = noise_amount * noise_amount * 0.0019f;
    constexpr float kInvDefaultLdrCurve = 1.0f / 7.6009f;
    const float ldr_curve_scale = clampf(params.tuning.ldr_curve, 0.1f, 24.0f) * kInvDefaultLdrCurve;
    const float fb_lim_threshold = 0.78f + 0.06f * (1.0f - auto_level);
    const float fb_lim_floor = 0.30f - 0.08f * (1.0f - auto_level);
    constexpr float dyn_k1 = 1.05f; // input envelope weight
    constexpr float dyn_k2 = 0.92f; // feedback weight
    constexpr float dyn_k3 = 0.36f; // depth weight
    constexpr float dyn_min = 0.75f;
    constexpr float dyn_max = 3.10f;
    const bool classic_profile = (params.profile == VibeProfile::Classic);
    const bool classic_chorus_profile = mode_chorus && classic_profile && (params.voicing == VibeVoicing::ClassicChorus);
    const float profile_stereo_reduction = classic_chorus_profile ? 0.88f : (classic_profile ? 0.93f : 1.06f);
    const float stereo_width = clampf(smoothed_user.stereo_width, 0.0f, 1.35f);
    const float classic_stereo_reduction = clampf(profile_stereo_reduction * stereo_width, 0.0f, 1.35f);
    // The ideal all-pass path had unity worst-case gain. The measured
    // collector legs do not, so normalize only the optional feedback loop by
    // the four-stage high-frequency gain. The audible wet-path shelf remains.
    const float phase_feedback_trim = (params.profile == VibeProfile::Classic) ? 0.69f : 0.84f;
    const float ldr_coeff_alpha = 1.0f - expf(-inv_sample_rate / clampf(VIBE_LDR_COEFF_SMOOTH_TAU_SEC, 0.0005f, 0.005f));
    const float wet_smooth_base_hz = (params.profile == VibeProfile::Modern) ? 7200.0f : 5400.0f;
    const float quality_smooth_scale = (quality == VibeQualityMode::High) ? 1.18f : ((quality == VibeQualityMode::Eco) ? 0.76f : 1.0f);
    const float wet_smooth_coeff = 1.0f - expf(-2.0f * kPi * wet_smooth_base_hz * quality_smooth_scale * inv_sample_rate);
    const int coeff_update_period = (quality == VibeQualityMode::High) ? 1 : ((quality == VibeQualityMode::Eco) ? 8 : 4);
#if VIBE_DIAG_FREEZE_MODULATION || VIBE_COEFF_UPDATE_PER_SAMPLE
    (void)coeff_update_period;
#endif
    const bool reference_variant = (processing_variant == ProcessingVariant::Reference);

    for (int i = 0; i < frames; i++) {
        const uint32_t sample_index = processed_sample_count++;
        if (nonlinear_automation_active) {
            smoothed_user.sat_asymmetry += nonlinear_control_alpha * (params.user.sat_asymmetry - smoothed_user.sat_asymmetry);
            smoothed_user.sat_out_trim += nonlinear_control_alpha * (params.user.sat_out_trim - smoothed_user.sat_out_trim);
            smoothed_user.input_drive += nonlinear_control_alpha * (params.user.input_drive - smoothed_user.input_drive);
            smoothed_user.feedback += nonlinear_control_alpha * (params.user.feedback - smoothed_user.feedback);
        } else {
            smoothed_user.sat_asymmetry = sat_asym_ramp.tick();
            smoothed_user.sat_out_trim = sat_trim_ramp.tick();
        }

        const float depth = depth_ramp.tick();
        const float sweep_min = sweep_min_ramp.tick();
        const float sweep_max = sweep_max_ramp.tick();
#if defined(VIBE_DESKTOP_ANALYSIS)
        if (!analysis_freeze_modulation)
#endif
        {
            float lfol = 0.0f, lfor = 0.0f;
            // Optional drift embellishment stays in the LFO call to preserve RNG/order.
            const bool reference = reference_variant || (optical_mode == OpticalMode::ReferenceOptical);
            const OpticalTopology eff_topology = reference_variant ? OpticalTopology::SingleLampReference : optical_topology;
            if (reference) {
                const float a = optical_control_alpha;
                optical_user.depth += a * (params.user.depth - optical_user.depth);
                optical_user.lfo_rate_hz += a * (params.user.lfo_rate_hz - optical_user.lfo_rate_hz);
                optical_user.lamp_lag += a * (params.user.lamp_lag - optical_user.lamp_lag);
                optical_user.sweep_min += a * (params.user.sweep_min - optical_user.sweep_min);
                optical_user.sweep_max += a * (params.user.sweep_max - optical_user.sweep_max);
                optical_user.stereo_width += a * (params.user.stereo_width - optical_user.stereo_width);
                optical_user.drift_amount += a * (params.user.drift_amount - optical_user.drift_amount);
                optical_user.drift_rate_hz += a * (params.user.drift_rate_hz - optical_user.drift_rate_hz);
                optical_user.tempo_sync = params.user.tempo_sync;
                optical_user.tempo_bpm = params.user.tempo_bpm;
                optical_user.tempo_division_beats = params.user.tempo_division_beats;
                if ((sample_index % 32u) == 0u) {
                    reference_lamp.set_lag(optical_user.lamp_lag);
                    studio_lamp.set_lag(optical_user.lamp_lag);
                }
            }
            auto reference_lfo_user = optical_user;
            if (eff_topology == OpticalTopology::SingleLampReference) {
                reference_lfo_user.stereo_width = 0.0f;
                reference_lfo_user.drift_amount = 0.0f;
            }
            lfo.processSample(&lfol, &lfor, reference ? reference_lfo_user : smoothed_user, params.tuning,
                              reference_variant ? LfoShape::Sine : params.lfo_shape, params.profile,
                              drift_alpha, lfo_smoothing, inv_sample_rate, reference);

            if (!reference_variant && optical_mode == OpticalMode::LegacyOptical) {
                process_legacy_optical(lfol, lfor, depth, sweep_min, sweep_max, ldr_curve_scale, ldr_coeff_alpha);
            } else {
                optical_frames[0] = reference_lamp.process_sample(lfo.phase_left(), lfol, optical_user.depth, optical_user.sweep_min, optical_user.sweep_max);
                optical_frames[1] = eff_topology == OpticalTopology::SingleLampReference
                    ? optical_frames[0]
                    : studio_lamp.process_sample(lfo.phase_right(), lfor, optical_user.depth, optical_user.sweep_min, optical_user.sweep_max);
                lamp_state_l = reference_lamp.temperature();
                lamp_state_r = eff_topology == OpticalTopology::SingleLampReference ? lamp_state_l : studio_lamp.temperature();
            }
#if !VIBE_DIAG_FREEZE_MODULATION
#if VIBE_COEFF_UPDATE_PER_SAMPLE
            modulate(mod_res_l, mod_res_r);
#else
            if (coeff_update_period == 1 || (sample_index % (uint32_t)coeff_update_period) == 0u) {
                modulate(mod_res_l, mod_res_r);
            }
#endif
#endif
        }

        const float feedback_knob = nonlinear_automation_active ? smoothed_user.feedback : fb_ramp.tick();
#if VIBE_DIAG_DISABLE_FEEDBACK
        const float feedback = 0.0f;
#else
        const float feedback = clampf(feedback_musical_gain(feedback_knob), 0.0f, 0.70f);
#endif
        const float input_drive = nonlinear_automation_active ? smoothed_user.input_drive : drive_ramp.tick();
        const float mix = mix_ramp.tick();
        const float output_gain = gain_ramp.tick();
        const float pre_hpf_hz = pre_hpf_ramp.tick();
        const float tone_tilt = tone_tilt_ramp.tick();

        if (reference_variant) {
            // Physically oriented Reference path: single lamp, four asymmetric grey-box
            // stages, no global feedback loop, and no creative Studio sweetening/comp.
            fbl = 0.0f;
            fbr = 0.0f;
            const float dry_raw_l = smpsl[i];
            const float dry_raw_r = smpsr ? smpsr[i] : smpsl[i];
            const float proc_l = hp_pre(dry_raw_l, pre_hpf_hz, pre_hpf_x1_l, pre_hpf_y1_l);
            const float proc_r = hp_pre(dry_raw_r, pre_hpf_hz, pre_hpf_x1_r, pre_hpf_y1_r);
            const float wet_l = clampf(greybox_phase_network_process(proc_l, 0, ldr_coeff_alpha), -8.0f, 8.0f);
            const float wet_r = clampf(greybox_phase_network_process(proc_r, 4, ldr_coeff_alpha), -8.0f, 8.0f);
            const float mixed_l = mode_chorus ? (dry_raw_l * (1.0f - mix) + wet_l * mix) : wet_l;
            const float mixed_r = mode_chorus ? (dry_raw_r * (1.0f - mix) + wet_r * mix) : wet_r;
            efxoutl[i] = output_gain * lpanning * mixed_l;
            efxoutr[i] = output_gain * rpanning * mixed_r;
            continue;
        }
        const float mix_center = 4.0f * mix * (1.0f - mix);
        const float notch_mix_window = 0.20f + 0.80f * mix_center;
        const float notch_focus = clampf(chorus_notch_depth * depth * notch_mix_window, 0.0f, 1.20f);
        const float wet_gain_raw = fast_sqrt01(mix) * (1.0f + 0.22f * notch_focus * (0.70f + 0.30f * chorus_stereo_focus));
        const float dry_gain_raw = fast_sqrt01(1.0f - mix) * (1.0f - 0.070f * notch_focus * (0.35f + 0.65f * mix));
        const float mix_power_norm = mode_chorus ? (1.0f / sqrtf(fmaxf(0.20f, dry_gain_raw * dry_gain_raw + wet_gain_raw * wet_gain_raw))) : 1.0f;
        const float wet_gain = wet_gain_raw * mix_power_norm;
        const float dry_gain = dry_gain_raw * mix_power_norm;
        const float final_gain = studio_output_gain(input_drive, feedback, mix, auto_level, output_gain);
        const float hi_fb = clampf((feedback_knob - 0.42f) * (1.0f / 0.23f), 0.0f, 1.0f);
        const float clarity_boost = hi_fb * (0.70f + 0.30f * (1.0f - mix));
        const float lamp_hot = 0.5f * (lamp_state_l + lamp_state_r);
        const float bulb_fb_drive = 1.0f + 0.8f * lamp_hot + 0.4f * feedback;
        const float fb_sat_drive = clampf((1.0f + params.tuning.feedback_sat) * bulb_fb_drive * (1.0f - 0.30f * clarity_boost), 0.75f, 2.80f);
        const float wet_core_blend = 0.14f * clarity_boost;
        const float wet_makeup = clampf(1.0f / fmaxf(0.25f, params.tuning.bjt_gain_trim * smoothed_user.sat_out_trim), 1.0f, 3.6f);
        const float emitterfb_l = params.legacy_saturation ? clampf(params.tuning.emitter_fb_scale / mod_res_l, params.tuning.emitter_fb_min, params.tuning.emitter_fb_max) : 0.0f;
        const float emitterfb_r = params.legacy_saturation ? clampf(params.tuning.emitter_fb_scale / mod_res_r, params.tuning.emitter_fb_min, params.tuning.emitter_fb_max) : 0.0f;
        // Adaptive drive base follows input drive; other coefficients are block constants.
        const float dyn_base = clampf(0.80f + 0.34f * input_drive, 0.80f, 2.20f);

        const float dry_raw_l = smpsl[i];
        const float dry_raw_r = smpsr ? smpsr[i] : smpsl[i];
        const float proc_l = hp_pre(dry_raw_l, pre_hpf_hz, pre_hpf_x1_l, pre_hpf_y1_l);
        const float proc_r = hp_pre(dry_raw_r, pre_hpf_hz, pre_hpf_x1_r, pre_hpf_y1_r);
        const float fb_in_l = feedback_profile_process(fbl, params.feedback_profile, params.profile, fb_mid_l);
        const float in_probe_l = fabsf(fb_in_l + proc_l);
        input_env_l += ((in_probe_l > input_env_l) ? input_env_attack : input_env_release) * (in_probe_l - input_env_l);
        const float dynamic_drive_l = clampf(dyn_base + dyn_k1 * input_env_l + dyn_k2 * feedback + dyn_k3 * depth, dyn_min, dyn_max);
        const float driven_l = params.legacy_saturation ? bjt_shape(fb_in_l + proc_l, dynamic_drive_l)
                                           : bjt_shape_midpoint(fb_in_l + proc_l, dynamic_drive_l, input_sat_os_l);
        float wet_phase_l = driven_l;
        if (params.legacy_saturation) {
            for (int j = 0; j < 4; j++) {
                float cvolt = vibefilter(wet_phase_l, &stage[j].ecvc) +
                              vibefilter(wet_phase_l + emitterfb_l * stage[j].oldcvolt, &stage[j].vc);
                cvolt = clampf(cvolt, -stage_limit, stage_limit);
                float ocvolt = clampf(vibefilter(cvolt, &stage[j].vcvo), -stage_limit, stage_limit);
                stage[j].oldcvolt = ocvolt;
                wet_phase_l = bjt_shape(ocvolt + vibefilter(wet_phase_l, &stage[j].vevo), dynamic_drive_l);
            }
        } else {
            wet_phase_l = greybox_phase_network_process(wet_phase_l, 0, ldr_coeff_alpha);
            stage[3].oldcvolt = clampf(wet_phase_l, -stage_limit, stage_limit);
        }

        float fb_raw_l = clampf(wet_phase_l * feedback * phase_feedback_trim, -1.20f, 1.20f);
        float fb_sat_l = soft_clip_cubic_midpoint(fb_raw_l * fb_sat_drive, feedback_sat_os_l);
        fb_sat_l = clampf(fb_sat_l, -1.15f, 1.15f);
        const float fb_abs_l = fabsf(fb_sat_l);
        fb_env_l += ((fb_abs_l > fb_env_l) ? fb_env_attack : fb_env_release) * (fb_abs_l - fb_env_l);
        const float fb_gain_l = (fb_env_l > fb_lim_threshold)
                                ? clampf(fb_lim_threshold / (fb_env_l + 1e-9f), fb_lim_floor, 1.0f)
                                : 1.0f;
        // Invariant: feedback state is bounded to keep stereo lanes numerically stable.
        fbl = zap_denormal(clampf(fb_sat_l * fb_gain_l, -0.95f, 0.95f));
        const float output_drive_l = clampf(0.82f + 0.18f * dynamic_drive_l, 0.85f, 1.35f);
        const float wet_shaped_l = params.legacy_saturation ? wet_phase_l : bjt_shape_midpoint(wet_phase_l, output_drive_l, output_sat_os_l);
        const float wet_core_l = params.legacy_saturation
                                 ? wet_shaped_l
                                 : clampf(wet_shaped_l * wet_makeup, -1.35f, 1.35f);
        // Studio tone/clarity shaping, retained in lane order for numerical parity.
        const float wet_air_l = tone_tilt_process(wet_core_l, tone_tilt, tone_lp_l);
        float wet_l = wet_air_l + wet_core_blend * wet_core_l;
        wet_l = wet_antialias_process(wet_l, wet_smooth_coeff, wet_smooth_l);

        const float fb_in_r = feedback_profile_process(fbr, params.feedback_profile, params.profile, fb_mid_r);
        const float in_probe_r = fabsf(fb_in_r + proc_r);
        input_env_r += ((in_probe_r > input_env_r) ? input_env_attack : input_env_release) * (in_probe_r - input_env_r);
        const float dynamic_drive_r = clampf(dyn_base + dyn_k1 * input_env_r + dyn_k2 * feedback + dyn_k3 * depth, dyn_min, dyn_max);
        const float driven_r = params.legacy_saturation ? bjt_shape(fb_in_r + proc_r, dynamic_drive_r)
                                           : bjt_shape_midpoint(fb_in_r + proc_r, dynamic_drive_r, input_sat_os_r);
        float wet_phase_r = driven_r;
        if (params.legacy_saturation) {
            for (int j = 4; j < 8; j++) {
                float cvolt = vibefilter(wet_phase_r, &stage[j].ecvc) +
                              vibefilter(wet_phase_r + emitterfb_r * stage[j].oldcvolt, &stage[j].vc);
                cvolt = clampf(cvolt, -stage_limit, stage_limit);
                float ocvolt = clampf(vibefilter(cvolt, &stage[j].vcvo), -stage_limit, stage_limit);
                stage[j].oldcvolt = ocvolt;
                wet_phase_r = bjt_shape(ocvolt + vibefilter(wet_phase_r, &stage[j].vevo), dynamic_drive_r);
            }
        } else {
            wet_phase_r = greybox_phase_network_process(wet_phase_r, 4, ldr_coeff_alpha);
            stage[7].oldcvolt = clampf(wet_phase_r, -stage_limit, stage_limit);
        }

        float fb_raw_r = clampf(wet_phase_r * feedback * phase_feedback_trim, -1.20f, 1.20f);
        float fb_sat_r = soft_clip_cubic_midpoint(fb_raw_r * fb_sat_drive, feedback_sat_os_r);
        fb_sat_r = clampf(fb_sat_r, -1.15f, 1.15f);
        const float fb_abs_r = fabsf(fb_sat_r);
        fb_env_r += ((fb_abs_r > fb_env_r) ? fb_env_attack : fb_env_release) * (fb_abs_r - fb_env_r);
        const float fb_gain_r = (fb_env_r > fb_lim_threshold)
                                ? clampf(fb_lim_threshold / (fb_env_r + 1e-9f), fb_lim_floor, 1.0f)
                                : 1.0f;
        // Invariant: mirrored bound for right feedback state.
        fbr = zap_denormal(clampf(fb_sat_r * fb_gain_r, -0.95f, 0.95f));
        const float output_drive_r = clampf(0.82f + 0.18f * dynamic_drive_r, 0.85f, 1.35f);
        const float wet_shaped_r = params.legacy_saturation ? wet_phase_r : bjt_shape_midpoint(wet_phase_r, output_drive_r, output_sat_os_r);
        const float wet_core_r = params.legacy_saturation
                                 ? wet_shaped_r
                                 : clampf(wet_shaped_r * wet_makeup, -1.35f, 1.35f);
        const float wet_air_r = tone_tilt_process(wet_core_r, tone_tilt, tone_lp_r);
        float wet_r = wet_air_r + wet_core_blend * wet_core_r;
        wet_r = wet_antialias_process(wet_r, wet_smooth_coeff, wet_smooth_r);

        studio_process_wet(wet_l, wet_r, stereo_width, mono_compat, chorus_stereo_focus,
                           notch_focus, classic_stereo_reduction, depth, mix_center, mix,
                           wet_env_attack, wet_env_release, auto_level, sample_index);

        const float mixed_l = mode_chorus ? (dry_raw_l * dry_gain + wet_l * wet_gain) : wet_l;
        const float mixed_r = mode_chorus ? (dry_raw_r * dry_gain + wet_r * wet_gain) : wet_r;

        // Studio texture: optional colored noise, unrelated to PCM dither.
        float noise_l = 0.0f;
        float noise_r = 0.0f;
        if (noise_gain_base > 1.0e-9f) {
            const float white_l = noise_bipolar(noise_rng);
            const float white_r = 0.82f * noise_bipolar(noise_rng) + 0.18f * white_l;
            noise_color_l += 0.024f * (white_l - noise_color_l);
            noise_color_r += 0.024f * (white_r - noise_color_r);
            const float hiss_l = white_l - 0.68f * noise_color_l;
            const float hiss_r = white_r - 0.68f * noise_color_r;
            const float drive_noise = 0.72f + 0.28f * clampf((input_drive - 0.5f) * (1.0f / 5.5f), 0.0f, 1.0f);
            const float lamp_noise = 0.82f + 0.18f * lamp_hot;
            const float noise_gain = noise_gain_base * drive_noise * lamp_noise * (0.45f + 0.55f * mix);
            noise_l = noise_gain * (0.58f * noise_color_l + 0.42f * hiss_l);
            noise_r = noise_gain * (0.58f * noise_color_r + 0.42f * hiss_r);
        }

        efxoutl[i] = final_gain * lpanning * (mixed_l + noise_l);
        efxoutr[i] = final_gain * rpanning * (mixed_r + noise_r);
    }
}

// Exact M0/M1 optical arithmetic retained for offline regression.
inline void Vibe::process_legacy_optical(float lfol, float lfor, float depth, float sweep_min, float sweep_max, float ldr_curve_scale, float ldr_coeff_alpha) {
        const float sweep_span = clampf(sweep_max - sweep_min, 0.0f, 1.0f);
        const float target_l = sweep_min + depth * lfol * sweep_span;
        const float target_r = sweep_min + depth * lfor * sweep_span;
        const float hyst = clampf(params.tuning.lamp_hysteresis, 0.0f, 0.20f);
        const float profile_mem_scale = (params.profile == VibeProfile::Modern) ? 0.86f : 1.14f;
        const float mem_base = clampf((0.08f + 7.0f * hyst) * profile_mem_scale, 0.02f, 0.75f);

        const float mem_a_up_l = mem_base;
        const float mem_a_dn_l = mem_base * 0.58f;
        const float mem_a_up_r = mem_base;
        const float mem_a_dn_r = mem_base * 0.58f;
        lamp_memory_l += ((target_l > lamp_memory_l) ? mem_a_up_l : mem_a_dn_l) * (target_l - lamp_memory_l);
        lamp_memory_r += ((target_r > lamp_memory_r) ? mem_a_up_r : mem_a_dn_r) * (target_r - lamp_memory_r);
        // Invariant: lamp memory emulation stays physical [0..1] before non-linear shaping.
        lamp_memory_l = clampf(lamp_memory_l, 0.0f, 1.0f);
        lamp_memory_r = clampf(lamp_memory_r, 0.0f, 1.0f);

        const float target_l_h = 0.5f + 0.5f * tanhf((lamp_memory_l - 0.5f) * 2.3f);
        const float target_r_h = 0.5f + 0.5f * tanhf((lamp_memory_r - 0.5f) * 2.3f);

        const float stage_slew_l = channel_lamp_slew_l;
        const float stage_slew_r = channel_lamp_slew_r;
        const float atk_l = clampf(lamp_attack * stage_slew_l, 0.0001f, 1.0f);
        const float rel_l = clampf(lamp_release / stage_slew_l, 0.0001f, 1.0f);
        const float atk_r = clampf(lamp_attack * stage_slew_r, 0.0001f, 1.0f);
        const float rel_r = clampf(lamp_release / stage_slew_r, 0.0001f, 1.0f);
        lamp_state_l += ((target_l_h > lamp_state_l) ? atk_l : rel_l) * (target_l_h - lamp_state_l);
        lamp_state_r += ((target_r_h > lamp_state_r) ? atk_r : rel_r) * (target_r_h - lamp_state_r);
        // Invariant: optical lamp state clamp avoids invalid LDR exponent input.
        lamp_state_l = clampf(lamp_state_l, 0.0f, 1.0f);
        lamp_state_r = clampf(lamp_state_r, 0.0f, 1.0f);

        const float bright_l = lamp_state_l * sqrtf(lamp_state_l);
        const float bright_r = lamp_state_r * sqrtf(lamp_state_r);
        const float res_l = ldr_resistance_from_brightness(bright_l, params.tuning, ldr_curve_scale);
        const float res_r = ldr_resistance_from_brightness(bright_r, params.tuning, ldr_curve_scale);
        (void)res_l; (void)res_r; (void)ldr_coeff_alpha;
        #if !VIBE_DIAG_FREEZE_MODULATION
        mod_res_l += ldr_coeff_alpha * (res_l - mod_res_l);
        mod_res_r += ldr_coeff_alpha * (res_r - mod_res_r);
        mod_res_l = clampf(mod_res_l, params.tuning.ldr_min_ohms, params.tuning.ldr_max_ohms);
        mod_res_r = clampf(mod_res_r, params.tuning.ldr_min_ohms, params.tuning.ldr_max_ohms);
        #endif
        for (int lane = 0; lane < 2; ++lane) {
            auto& f = optical_frames[lane];
            f.phase = lane ? lfo.phase_right() : lfo.phase_left();
            f.drive = lane ? target_r : target_l;
            f.brightness = lane ? bright_r : bright_l;
            float base = lane ? mod_res_r : mod_res_l;
            for (int cell = 0; cell < 4; ++cell)
                f.resistance[cell] = clampf(base * stage[lane*4+cell].ldr_mismatch, params.tuning.ldr_min_ohms, params.tuning.ldr_max_ohms);
        }
}
