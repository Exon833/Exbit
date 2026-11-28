// The synth effects chain's controls (synth_effects.h): their table, and a value read safely from a patch.
#include <algorithm>
#include <cmath>

#include "audio/synth/filter_unit.h"
#include "audio/synth/synth_effects.h"

namespace subsynth::fx {

// a control's description (out of range: the first one's)
const ParamInfo& fxInfo(int fxParam) {
    using K = ParamInfo;
    static const std::vector<const char*> DISTORTION_TYPES = {"Soft clip", "Hard clip", "Tube",
                                                              "Fold",      "Bit crush", "Downsample"};
    // (the delay effect's synced lengths, effects/time.cpp, in its order; then Free)
    static const std::vector<const char*> DELAY_TIMES = {"1/16",       "1/8 triplet", "1/8", "dotted 1/8", "1/4",
                                                         "dotted 1/4", "1/2",         "1 bar", "Free"};
    static const std::vector<const char*> FILTER_MODEL_NAMES = [] {
        std::vector<const char*> names;
        for (int model = 0; model < FILTER_MODELS; model++) names.push_back(filterModelName(model));
        return names;
    }();
    static const std::vector<const char*> FILTER_TYPES = {"Low-pass", "High-pass", "Band-pass", "Notch"};
    static const ParamInfo TABLE[FX_PARAMS] = {
        {"fx_distortion_on", "On", "Distortion", K::Toggle, 0, 1, 0, "", {}, false},
        {"fx_distortion_type", "Type", "Distortion", K::Choice, 0, 5, SOFT_CLIP, "", DISTORTION_TYPES, false},
        {"fx_distortion_drive", "Drive", "Distortion", K::Number, 0, 36, 12, "dB", {}, false},
        {"fx_distortion_mix", "Mix", "Distortion", K::Number, 0, 100, 100, "%", {}, false},
        {"fx_distortion_order", "Order", "Distortion", K::Int, 1, 9, 1, "", {}, false},
        {"fx_compressor_on", "On", "Compressor", K::Toggle, 0, 1, 0, "", {}, false},
        {"fx_compressor_amount", "Amount", "Compressor", K::Number, 0, 100, 50, "%", {}, false},
        {"fx_compressor_attack", "Attack", "Compressor", K::Log, 0.1, 100, 8, "ms", {}, false},
        {"fx_compressor_release", "Release", "Compressor", K::Log, 10, 1000, 150, "ms", {}, false},
        {"fx_compressor_gain", "Gain", "Compressor", K::Number, -24, 24, 0, "dB", {}, false},
        {"fx_compressor_order", "Order", "Compressor", K::Int, 1, 9, 2, "", {}, false},
        {"fx_eq_on", "On", "EQ", K::Toggle, 0, 1, 0, "", {}, false},
        {"fx_eq_low_gain", "Low gain", "EQ", K::Number, -18, 18, 0, "dB", {}, false},
        {"fx_eq_mid_freq", "Mid freq", "EQ", K::Log, 100, 10000, 1000, "Hz", {}, false},
        {"fx_eq_mid_gain", "Mid gain", "EQ", K::Number, -18, 18, 0, "dB", {}, false},
        {"fx_eq_high_gain", "High gain", "EQ", K::Number, -18, 18, 0, "dB", {}, false},
        {"fx_eq_order", "Order", "EQ", K::Int, 1, 9, 3, "", {}, false},
        {"fx_chorus_on", "On", "Chorus", K::Toggle, 0, 1, 0, "", {}, false},
        {"fx_chorus_rate", "Rate", "Chorus", K::Log, 0.05, 5, 0.8, "Hz", {}, false},
        {"fx_chorus_depth", "Depth", "Chorus", K::Number, 0, 8, 3, "ms", {}, false},
        {"fx_chorus_voices", "Voices", "Chorus", K::Int, 1, 3, 2, "", {}, false},
        {"fx_chorus_mix", "Mix", "Chorus", K::Number, 0, 100, 50, "%", {}, false},
        {"fx_chorus_order", "Order", "Chorus", K::Int, 1, 9, 4, "", {}, false},
        {"fx_phaser_on", "On", "Phaser", K::Toggle, 0, 1, 0, "", {}, false},
        {"fx_phaser_rate", "Rate", "Phaser", K::Log, 0.01, 10, 0.5, "Hz", {}, false},
        {"fx_phaser_depth", "Depth", "Phaser", K::Number, 0, 100, 70, "%", {}, false},
        {"fx_phaser_feedback", "Feedback", "Phaser", K::Number, -90, 90, 30, "%", {}, false},
        {"fx_phaser_mix", "Mix", "Phaser", K::Number, 0, 100, 100, "%", {}, false},
        {"fx_phaser_order", "Order", "Phaser", K::Int, 1, 9, 5, "", {}, false},
        {"fx_flanger_on", "On", "Flanger", K::Toggle, 0, 1, 0, "", {}, false},
        {"fx_flanger_rate", "Rate", "Flanger", K::Log, 0.01, 10, 0.25, "Hz", {}, false},
        {"fx_flanger_depth", "Depth", "Flanger", K::Number, 0, 100, 70, "%", {}, false},
        {"fx_flanger_feedback", "Feedback", "Flanger", K::Number, -90, 90, 50, "%", {}, false},
        {"fx_flanger_mix", "Mix", "Flanger", K::Number, 0, 100, 100, "%", {}, false},
        {"fx_flanger_order", "Order", "Flanger", K::Int, 1, 9, 6, "", {}, false},
        {"fx_delay_on", "On", "Delay", K::Toggle, 0, 1, 0, "", {}, false},
        {"fx_delay_sync", "Time", "Delay", K::Choice, 0, 8, 2, "", DELAY_TIMES, false},
        {"fx_delay_time", "Free time", "Delay", K::Log, 1, 2000, 250, "ms", {}, false},
        {"fx_delay_feedback", "Feedback", "Delay", K::Number, 0, 95, 40, "%", {}, false},
        {"fx_delay_pingpong", "Ping-pong", "Delay", K::Toggle, 0, 1, 0, "", {}, false},
        {"fx_delay_mix", "Mix", "Delay", K::Number, 0, 100, 25, "%", {}, false},
        {"fx_delay_order", "Order", "Delay", K::Int, 1, 9, 7, "", {}, false},
        {"fx_reverb_on", "On", "Reverb", K::Toggle, 0, 1, 0, "", {}, false},
        {"fx_reverb_size", "Size", "Reverb", K::Number, 0, 100, 60, "%", {}, false},
        {"fx_reverb_damping", "Damping", "Reverb", K::Number, 0, 100, 50, "%", {}, false},
        {"fx_reverb_predelay", "Pre-delay", "Reverb", K::Number, 0, 100, 10, "ms", {}, false},
        {"fx_reverb_mix", "Mix", "Reverb", K::Number, 0, 100, 25, "%", {}, false},
        {"fx_reverb_order", "Order", "Reverb", K::Int, 1, 9, 8, "", {}, false},
        {"fx_filter_on", "On", "Filter FX", K::Toggle, 0, 1, 0, "", {}, false},
        {"fx_filter_model", "Model", "Filter FX", K::Choice, 0, FILTER_MODELS - 1, DIGITAL, "", FILTER_MODEL_NAMES, false},
        {"fx_filter_type", "Type", "Filter FX", K::Choice, 0, 3, RESPONSE_LOWPASS, "", FILTER_TYPES, false},
        {"fx_filter_cutoff", "Cutoff", "Filter FX", K::Log, 20, 20000, 1000, "Hz", {}, false},
        {"fx_filter_resonance", "Resonance", "Filter FX", K::Number, 0, 100, 30, "%", {}, false},
        {"fx_filter_drive", "Drive", "Filter FX", K::Number, 0, 100, 0, "%", {}, false},
        {"fx_filter_morph", "Morph", "Filter FX", K::Number, 0, 100, 0, "%", {}, false},
        {"fx_filter_mix", "Mix", "Filter FX", K::Number, 0, 100, 100, "%", {}, false},
        {"fx_filter_order", "Order", "Filter FX", K::Int, 1, 9, 9, "", {}, false},
    };
    return TABLE[fxParam >= 0 && fxParam < FX_PARAMS ? fxParam : 0];
}

// a control's value from the values given, clamped to its range (null or not finite: its default)
double fxValue(const double* fxValues, int fxParam) {
    const ParamInfo& info = fxInfo(fxParam);
    if (!fxValues || fxParam < 0 || fxParam >= FX_PARAMS || !std::isfinite(fxValues[fxParam])) return info.def;
    double value = std::min(info.hi, std::max(info.lo, fxValues[fxParam]));
    bool whole = info.kind == ParamInfo::Int || info.kind == ParamInfo::Choice || info.kind == ParamInfo::Toggle;
    return whole ? std::nearbyint(value) : value;
}

}  // namespace subsynth::fx
