// The single-note search space (note_patch_space.h): vector ↔ synth note, random vectors, the benchmark notes.
#include "ai/data/note_patch_space.h"

#include <algorithm>
#include <cmath>

using namespace subsynth;

namespace ai {

namespace {
constexpr int FX(int effectParameter) { return FX_FIRST + effectParameter; }
const NoteDimensionInfo DIMENSIONS[NOTE_DIMENSIONS] = {
    {"wave", O1_WAVE, SINE, PULSE, false, true},
    {"pulse width", O1_WIDTH, 0.05, 0.95, false, false},
    {"cutoff", subsynth::CUTOFF, 80, 18000, true, false},
    {"resonance", RESO, 0, 0.85, false, false},
    {"filter envelope", F_ENV, 0, 1, false, false},
    {"filter decay", E2_D, 0.02, 3, true, false},
    {"attack", E1_A, 0.001, 0.8, true, false},
    {"decay", E1_D, 0.02, 3, true, false},
    {"sustain", E1_S, 0, 1, false, false},
    {"release", E1_R, 0.01, 1.5, true, false},
    {"unison", UNISON, 1, 7, false, true},
    {"spread", SPREAD, 0, 50, false, false},
    {"distortion", FX(fx::FX_DISTORTION_DRIVE), 0, 36, false, false},
    {"reverb", FX(fx::FX_REVERB_MIX), 0, 60, false, false},
    {"velocity", -1, 20, 127, false, true},
    {"length", -1, 0.08, 1.6, false, false},
};
constexpr double EFFECT_ON_AT = 2;  // the distortion's drive (dB) and the reverb's mix (%) from which they are on
}  // namespace

// one dimension's description
const NoteDimensionInfo& noteDimensionInfo(int dimension) { return DIMENSIONS[std::clamp(dimension, 0, NOTE_DIMENSIONS - 1)]; }

// a 0…1 number as the dimension's value
double dimensionValue(int dimension, float normalisedValue) {
    const NoteDimensionInfo& d = noteDimensionInfo(dimension);
    double n = std::clamp(std::isfinite(normalisedValue) ? (double)normalisedValue : 0.5, 0.0, 1.0);
    double value = d.logarithmic ? d.lowest * std::pow(d.highest / d.lowest, n) : d.lowest + n * (d.highest - d.lowest);
    return d.wholeNumber ? std::nearbyint(value) : value;
}

// the vector's patch (Init's, with the dimensions' controls set) and note
SynthNote synthNoteFromVector(const std::vector<float>& normalisedValues, double pitch) {
    SynthNote note;
    note.pitch = pitch;
    for (int d = 0; d < NOTE_DIMENSIONS; d++) {
        double value = dimensionValue(d, d < (int)normalisedValues.size() ? normalisedValues[(size_t)d] : 0.5f);
        if (DIMENSIONS[d].synthParameter >= 0) note.patch.v[DIMENSIONS[d].synthParameter] = clampValue(DIMENSIONS[d].synthParameter, value);
    }
    note.patch.v[E2_A] = 0.002, note.patch.v[E2_S] = 0;  // (Env 2: a plain decay, the filter's sweep)
    note.patch.v[FX(fx::FX_DISTORTION_ON)] = note.patch[FX(fx::FX_DISTORTION_DRIVE)] >= EFFECT_ON_AT;
    note.patch.v[FX(fx::FX_REVERB_ON)] = note.patch[FX(fx::FX_REVERB_MIX)] >= EFFECT_ON_AT;
    note.velocity = dimensionValue(VELOCITY, normalisedValues.size() > VELOCITY ? normalisedValues[VELOCITY] : 0.5f);
    note.lengthSeconds = dimensionValue(NOTE_LENGTH, normalisedValues.size() > NOTE_LENGTH ? normalisedValues[NOTE_LENGTH] : 0.5f);
    note.patch.name = "AI recreation";
    return note;
}

// uniform values, with the effects and unison switched off half of the time each
std::vector<float> randomNoteVector(std::mt19937& randomGenerator) {
    std::uniform_real_distribution<float> uniform(0.f, 1.f);
    std::vector<float> values(NOTE_DIMENSIONS);
    for (float& v : values) v = uniform(randomGenerator);
    for (int off : {UNISON_VOICES, DISTORTION_DRIVE, REVERB_MIX})
        if (uniform(randomGenerator) < 0.5f) values[(size_t)off] = 0;
    return values;
}

// "wave=Saw cutoff=1.20 kHz …" (the synth's own value texts)
std::string describeNoteVector(const std::vector<float>& normalisedValues) {
    std::string text;
    for (int d = 0; d < NOTE_DIMENSIONS && d < (int)normalisedValues.size(); d++) {
        double value = dimensionValue(d, normalisedValues[(size_t)d]);
        int parameter = DIMENSIONS[d].synthParameter;
        char number[32];
        snprintf(number, sizeof number, "%.3g", value);
        text += std::string(d ? " " : "") + DIMENSIONS[d].name + "=" + (parameter >= 0 ? valueText(parameter, value) : number);
    }
    return text;
}

// subsynth::render's stereo note, as mono, cut or padded to `seconds`
std::vector<float> renderSynthNoteMono(const SynthNote& note, int sampleRate, double seconds) {
    Note played;
    played.start = 0, played.end = note.lengthSeconds, played.pitch = note.pitch, played.velocity = note.velocity;
    AudioPtr stereo = render(note.patch, {played}, sampleRate, note.lengthSeconds);
    std::vector<float> mono((size_t)std::max(0.0, seconds * sampleRate), 0.f);
    const int64_t frames = std::min<int64_t>(stereo ? stereo->frames() : 0, (int64_t)mono.size());
    for (int64_t i = 0; i < frames; i++) mono[(size_t)i] = 0.5f * (stereo->frame(i)[0] + stereo->frame(i)[1]);
    return mono;
}

// a handful of everyday synth notes, each a different corner of the space
const std::vector<BenchmarkNote>& benchmarkNotes() {
    //                        wave  pw   cut  res  fenv fdec att  dec  sus  rel  uni  spr  dist rev  vel  len
    static const std::vector<BenchmarkNote> notes = {
        {"saw pluck",           {0.67f, .5f, .45f, .30f, .60f, .35f, .05f, .40f, .00f, .30f, .00f, .30f, .00f, .00f, .80f, .30f}, 57},
        {"square bass",         {1.0f, .35f, .30f, .20f, .30f, .30f, .02f, .50f, .70f, .20f, .00f, .30f, .00f, .00f, .90f, .40f}, 40},
        {"supersaw pad",        {0.67f, .5f, .60f, .10f, .00f, .50f, .70f, .70f, .80f, .70f, .70f, .40f, .00f, .40f, .60f, .80f}, 64},
        {"sine sub",            {0.0f, .5f, .70f, .00f, .00f, .50f, .10f, .60f, 1.0f, .30f, .00f, .30f, .00f, .00f, .70f, .50f}, 45},
        {"triangle lead",       {0.33f, .5f, .75f, .40f, .20f, .40f, .20f, .50f, .80f, .40f, .30f, .20f, .00f, .30f, .75f, .60f}, 69},
        {"distorted saw lead",  {0.67f, .5f, .55f, .50f, .40f, .30f, .10f, .40f, .60f, .30f, .00f, .30f, .50f, .00f, .85f, .45f}, 62},
    };
    return notes;
}

}  // namespace ai
