// The built-in synth's patch: its parameters, files, presets and live notes (synth_patch.h).
#include "audio/synth_patch.h"

#include <algorithm>
#include <cmath>
#include <deque>

#include "audio/live.h"
#include "audio/sampler.h"
#include "audio/file_io.h"
#include "audio/synth/custom_wavetable.h"
#include "audio/synth/filter_unit.h"
#include "audio/synth/sample_oscillator.h"
#include "audio/synth/tuning.h"
#include "audio/synth/lfo.h"
#include "audio/synth/lfo_line_shape.h"
#include "audio/synth/wavetable.h"
#include "core/format_marker.h"
#include "core/util.h"
#include "model/model.h"
#include "paths.h"
#include "platform/platform.h"

namespace subsynth {

namespace {
using K = ParamInfo;
const std::vector<const char*> SYNC_CHOICES = {"Free", "4 bars", "2 bars", "1 bar", "1/2", "1/4", "1/8",
                                               "1/16", "1/32", "1/4 T", "1/8 T", "1/4 dotted"};
const std::vector<const char*> DESTINATIONS = {"Filter 1", "Filter 2", "Both filters", "Direct"};
const std::vector<const char*> FILTER_TYPES = {"Low-pass", "High-pass", "Band-pass", "Notch"};
const std::vector<const char*> SLOPES = {"12 dB", "24 dB"};
const std::vector<const char*> STACKS = {"Unison", "Octave", "2 octaves", "Fifth", "Power chord", "Major",
                                         "Minor", "Harmonics", "Odd harmonics", "Center drop"};

// text kept for the table's keys and names made from a pattern ("osc2_frame"): never moved once made
const char* kept(const std::string& text) {
    static std::deque<std::string> texts;
    texts.push_back(text);
    return texts.back().c_str();
}
// names from a module's own list (the waves: the classic ones, then the wavetables)
std::vector<const char*> waveChoices() {
    std::vector<const char*> out = {"Sine", "Triangle", "Saw", "Pulse"};
    for (int t = 0; t < wavetable::TABLES; t++) out.push_back(wavetable::tableName(t));
    out.push_back("Custom");  // (its own: Patch::customTables)
    return out;
}
// an oscillator's warps: the phase warps, then FM and RM from each of the other two oscillators
std::vector<const char*> warpChoices(int osc) {
    std::vector<const char*> out;
    for (int w = 0; w < wavetable::PHASE_WARPS; w++) out.push_back(wavetable::warpName(w));
    for (const char* kind : {"FM", "RM"})
        for (int other = 0; other < OSCILLATORS; other++)
            if (other != osc) out.push_back(kept(std::string(kind) + " \xe2\x86\x90 Osc " + std::to_string(other + 1)));
    return out;
}
std::vector<const char*> namesOf(int count, const char* (*name)(int)) {
    std::vector<const char*> out;
    for (int i = 0; i < count; i++) out.push_back(name(i));
    return out;
}

// every control, in the enum's order (an oscillator, filter, envelope or LFO block from its pattern)
std::vector<ParamInfo> makeTable() {
    std::vector<ParamInfo> t;
    const std::vector<const char*> waves = waveChoices();
    const std::vector<const char*> morphs = namesOf(wavetable::MORPHS, wavetable::morphName);
    const std::vector<const char*> models = namesOf(FILTER_MODELS, filterModelName);
    const std::vector<const char*> shapes = namesOf(LFO_SHAPES, lfoShapeName);
    const std::vector<const char*> modes = namesOf(LFO_MODES, lfoModeName);
    for (int o = 0; o < OSCILLATORS; o++) {
        std::string k = "osc" + std::to_string(o + 1) + "_";
        const char* sec = kept("Osc " + std::to_string(o + 1));
        auto key = [&](const char* name) { return kept(k + name); };
        t.push_back({key("wave"), "Wave", sec, K::Choice, 0, (double)waves.size() - 1, SAW, "", waves, false});
        t.push_back({key("octave"), "Octave", sec, K::Int, -3, 3, 0, "", {}, false});
        t.push_back({key("semi"), "Semitones", sec, K::Int, -24, 24, 0, "st", {}, true});
        t.push_back({key("detune"), "Detune", sec, K::Number, -100, 100, o == 1 ? 7.0 : 0.0, "ct", {}, true});
        t.push_back({key("level"), "Level", sec, K::Number, 0, 1, o == 0 ? 1.0 : 0.0, "%", {}, true});
        t.push_back({key("width"), "Width", sec, K::Number, 0.05, 0.95, 0.5, "%", {}, true});
        t.push_back({key("frame"), "Frame", sec, K::Number, 0, 1, 0, "%", {}, true});
        std::vector<const char*> warps = warpChoices(o);
        t.push_back({key("warp"), "Warp", sec, K::Choice, 0, (double)warps.size() - 1, 0, "", warps, false});
        t.push_back({key("warp_amount"), "Warp amt", sec, K::Number, 0, 1, 0.5, "%", {}, true});
        t.push_back({key("morph"), "Morph", sec, K::Choice, 0, (double)morphs.size() - 1, 0, "", morphs, false});
        t.push_back({key("morph_amount"), "Morph amt", sec, K::Number, 0, 1, 0.5, "%", {}, true});
        t.push_back({key("pan"), "Pan", sec, K::Number, -1, 1, 0, "%", {}, true});
        t.push_back({key("dest"), "To", sec, K::Choice, 0, 3, TO_FILTER1, "", DESTINATIONS, false});
    }
    t.push_back({"noise", "Noise", "Noise", K::Number, 0, 1, 0, "%", {}, true});
    t.push_back({"noise_color", "Color", "Noise", K::Choice, 0, 2, 0, "", {"White", "Pink", "Brown"}, false});
    t.push_back({"noise_dest", "To", "Noise", K::Choice, 0, 3, TO_FILTER1, "", DESTINATIONS, false});
    t.push_back({"sample_level", "Level", "Sample", K::Number, 0, 1, 0, "%", {}, true});
    t.push_back({"sample_transpose", "Transpose", "Sample", K::Int, -48, 48, 0, "st", {}, true});
    t.push_back({"sample_tune", "Tune", "Sample", K::Number, -100, 100, 0, "ct", {}, true});
    t.push_back({"sample_pan", "Pan", "Sample", K::Number, -1, 1, 0, "%", {}, true});
    t.push_back({"sample_loop", "Loop", "Sample", K::Toggle, 0, 1, 1, "", {}, false});
    t.push_back({"sample_bounce", "Bounce", "Sample", K::Toggle, 0, 1, 0, "", {}, false});
    t.push_back({"sample_loop_start", "Loop from", "Sample", K::Number, 0, 1, 0, "%", {}, false});
    t.push_back({"sample_loop_end", "Loop to", "Sample", K::Number, 0, 1, 1, "%", {}, false});
    t.push_back({"sample_keytrack", "Key track", "Sample", K::Toggle, 0, 1, 1, "", {}, false});
    t.push_back({"sample_start", "Start", "Sample", K::Number, 0, 1, 0, "%", {}, false});
    t.push_back({"sample_random_start", "Random start", "Sample", K::Toggle, 0, 1, 0, "", {}, false});
    t.push_back({"sample_dest", "To", "Sample", K::Choice, 0, 3, TO_FILTER1, "", DESTINATIONS, false});
    t.push_back({"unison", "Voices", "Unison", K::Int, 1, MAX_UNISON, 1, "", {}, false});
    t.push_back({"spread", "Spread", "Unison", K::Number, 0, 100, 15, "ct", {}, true});
    t.push_back({"unison_shape", "Curve", "Unison", K::Number, -1, 1, 0, "%", {}, false});
    t.push_back({"unison_stack", "Stack", "Unison", K::Choice, 0, (double)STACKS.size() - 1, 0, "", STACKS, false});
    t.push_back({"unison_blend", "Blend", "Unison", K::Number, 0, 1, 1, "%", {}, true});
    t.push_back({"unison_width", "Width", "Unison", K::Number, 0, 1, 0.8, "%", {}, true});
    t.push_back({"unison_phase", "Phase", "Unison", K::Number, 0, 1, 1, "%", {}, false});
    for (int f = 0; f < FILTERS; f++) {
        std::string k = f == 0 ? "filter_" : "filter2_";
        const char* sec = f == 0 ? "Filter 1" : "Filter 2";
        auto key = [&](const char* name) { return kept(k + name); };
        if (f == 1) t.push_back({"filter2_on", "On", sec, K::Toggle, 0, 1, 0, "", {}, false});
        t.push_back({key("type"), "Type", sec, K::Choice, 0, 3, LOWPASS, "", FILTER_TYPES, false});
        t.push_back({f == 0 ? "cutoff" : "filter2_cutoff", "Cutoff", sec, K::Log, 20, 20000, 12000, "Hz", {}, true});
        t.push_back({f == 0 ? "resonance" : "filter2_resonance", "Resonance", sec, K::Number, 0, 1, 0, "%", {}, true});
        t.push_back({f == 0 ? "drive" : "filter2_drive", "Drive", sec, K::Number, 0, 1, 0, "%", {}, true});
        t.push_back({f == 0 ? "key_track" : "filter2_key_track", "Key track", sec, K::Number, 0, 1, 0, "%", {}, true});
        t.push_back({f == 0 ? "filter_env" : "filter2_env", "Env 2", sec, K::Number, -1, 1, 0, "%", {}, true});
        t.push_back({key("model"), "Model", sec, K::Choice, 0, FILTER_MODELS - 1, DIGITAL, "", models, false});
        t.push_back({key("slope"), "Slope", sec, K::Choice, 0, 1, 0, "", SLOPES, false});
        t.push_back({key("morph"), "Morph", sec, K::Number, 0, 1, 0, "%", {}, true});
        t.push_back({key("mix"), "Mix", sec, K::Number, 0, 1, 1, "%", {}, true});
    }
    t.push_back({"filter_routing", "Routing", "Filter 2", K::Choice, 0, 1, 0, "", {"Parallel", "Serial"}, false});
    const double envDefaults[ENVELOPES][4] = {{0.005, 0.3, 1, 0.15}, {0.005, 0.4, 0, 0.2}, {0.005, 0.4, 0, 0.2},
                                              {0.005, 0.4, 0, 0.2},  {0.005, 0.4, 0, 0.2}, {0.005, 0.4, 0, 0.2}};
    for (int e = 0; e < ENVELOPES; e++) {
        std::string k = "env" + std::to_string(e + 1) + "_";
        const char* sec = kept("Env " + std::to_string(e + 1));
        auto key = [&](const char* name) { return kept(k + name); };
        const double* d = envDefaults[e];
        t.push_back({key("attack"), "Attack", sec, K::Log, 0.001, 10, d[0], "s", {}, false});
        t.push_back({key("decay"), "Decay", sec, K::Log, 0.001, 10, d[1], "s", {}, false});
        t.push_back({key("sustain"), "Sustain", sec, K::Number, 0, 1, d[2], "%", {}, false});
        t.push_back({key("release"), "Release", sec, K::Log, 0.001, 10, d[3], "s", {}, false});
        t.push_back({key("delay"), "Delay", sec, K::Number, 0, 4, 0, "s", {}, false});
        t.push_back({key("hold"), "Hold", sec, K::Number, 0, 4, 0, "s", {}, false});
        t.push_back({key("attack_curve"), "Att. curve", sec, K::Number, -1, 1, 0, "%", {}, false});
        t.push_back({key("curve"), "Curve", sec, K::Number, 1, 10, 5, "", {}, false});
    }
    const double lfoRates[LFOS] = {2, 0.5, 6, 1, 3, 0.25, 4, 8};
    for (int l = 0; l < LFOS; l++) {
        std::string k = l == 0 ? "lfo_" : "lfo" + std::to_string(l + 1) + "_";
        const char* sec = kept("LFO " + std::to_string(l + 1));
        auto key = [&](const char* name) { return kept(k + name); };
        t.push_back({key("shape"), "Shape", sec, K::Choice, 0, LFO_SHAPES - 1, 0, "", shapes, false});
        t.push_back({key("rate"), "Rate", sec, K::Log, 0.05, 30, lfoRates[l], "Hz", {}, true});
        t.push_back({key("sync"), "Sync", sec, K::Choice, 0, 11, 0, "", SYNC_CHOICES, false});
        t.push_back({key("retrigger"), "Retrigger", sec, K::Toggle, 0, 1, 1, "", {}, false});
        t.push_back({key("phase"), "Phase", sec, K::Number, 0, 1, 0, "%", {}, false});
        t.push_back({key("fade"), "Fade in", sec, K::Number, 0, 10, 0, "s", {}, false});
        t.push_back({key("mode"), "Mode", sec, K::Choice, 0, LFO_MODES - 1, LFO_MODE_REPEAT, "", modes, false});
        t.push_back({key("loop_point"), "Loop point", sec, K::Number, 0, 1, 0.5, "%", {}, false});
    }
    for (int m = 0; m < MACROS; m++)
        t.push_back({kept("macro" + std::to_string(m + 1)), "Value", kept("Macro " + std::to_string(m + 1)), K::Number,
                     0, 1, 0, "%", {}, false});
    t.push_back({"glide", "Glide", "Voice", K::Number, 0, 2, 0, "s", {}, false});
    t.push_back({"mono", "Mode", "Voice", K::Choice, 0, 1, 0, "", {"Poly", "Mono"}, false});
    t.push_back({"drift", "Drift", "Voice", K::Number, 0, 1, 0, "%", {}, true});
    t.push_back({"output", "Output", "Voice", K::Number, -24, 12, 0, "dB", {}, true});
    t.push_back({"velocity_track", "Velocity", "Voice", K::Number, 0, 1, 1, "%", {}, false});
    t.push_back({"polyphony", "Voices", "Voice", K::Choice, 0, 10, 0, "",
                 {"Unlimited", "1", "2", "3", "4", "6", "8", "12", "16", "24", "32"}, false});
    t.push_back({"steal", "Steal", "Voice", K::Choice, 0, 2, STEAL_OLDEST, "", {"Oldest", "Lowest", "Highest"}, false});
    t.push_back({"glide_curve", "Glide curve", "Voice", K::Number, -1, 1, 0, "%", {}, false});
    t.push_back({"glide_per_octave", "Per octave", "Voice", K::Toggle, 0, 1, 0, "", {}, false});
    t.push_back({"glide_legato", "Legato glide", "Voice", K::Toggle, 0, 1, 0, "", {}, false});
    t.push_back({"quality", "Quality", "Voice", K::Choice, 0, 1, 0, "", {"Normal", "2x oversampled"}, false});
    t.push_back({"mpe", "MPE", "Voice", K::Toggle, 0, 1, 0, "", {}, false});
    t.push_back({"mpe_bend", "MPE bend", "Voice", K::Int, 1, 96, 48, "st", {}, false});
    for (int i = 0; i < fx::FX_PARAMS; i++) t.push_back(fx::fxInfo(i));
    if ((int)t.size() != PARAMS)  // (fail-safe: the enum and the table out of step would mislabel every control)
        util::debugf("synth: the parameter table has %zu controls, the enum %d: fix synth_patch.h\n", t.size(), PARAMS);
    return t;
}
const std::vector<ParamInfo>& table() {
    static const std::vector<ParamInfo> t = makeTable();
    return t;
}
}  // namespace

const int POLYPHONY_VOICES[] = {0, 1, 2, 3, 4, 6, 8, 12, 16, 24, 32};
const double SYNC_BEATS[] = {0, 16, 8, 4, 2, 1, 0.5, 0.25, 0.125, 2.0 / 3, 1.0 / 3, 1.5};
const std::vector<const char*> CATEGORIES = {"Bass", "Lead", "Pad", "Keys", "Pluck", "FX"};

const ParamInfo& info(int p) { return table()[(size_t)std::clamp(p, 0, std::min((int)PARAMS, (int)table().size()) - 1)]; }

int paramOf(const std::string& key) {
    for (int p = 0; p < PARAMS; p++)
        if (key == info(p).key) return p;
    return -1;
}

namespace {
const char* const SOURCE_NAMES[SOURCES] = {"Env 1", "Env 2", "Env 3", "Env 4", "Env 5", "Env 6", "LFO 1", "LFO 2",
                                           "LFO 3", "LFO 4", "LFO 5", "LFO 6", "LFO 7", "LFO 8", "Velocity", "Key",
                                           "Random", "Macro 1", "Macro 2", "Macro 3", "Macro 4", "Mod wheel",
                                           "Pitch bend", "Aftertouch", "Timbre"};
const char* const SOURCE_KEYS[SOURCES] = {"env1", "env2", "env3", "env4", "env5", "env6", "lfo", "lfo2", "lfo3",
                                          "lfo4", "lfo5", "lfo6", "lfo7", "lfo8", "velocity", "key", "random",
                                          "macro1", "macro2", "macro3", "macro4", "modwheel", "bend", "pressure",
                                          "timbre"};
}  // namespace
const char* sourceName(int s) { return SOURCE_NAMES[std::clamp(s, 0, SOURCES - 1)]; }
const char* sourceKey(int s) { return SOURCE_KEYS[std::clamp(s, 0, SOURCES - 1)]; }
int sourceOf(const std::string& key) {
    for (int s = 0; s < SOURCES; s++)
        if (key == sourceKey(s)) return s;
    return -1;
}

double clampValue(int p, double v) {
    const ParamInfo& i = info(p);
    if (!std::isfinite(v)) return i.def;
    v = std::clamp(v, i.lo, i.hi);
    if (i.kind == K::Int || i.kind == K::Choice || i.kind == K::Toggle) v = std::nearbyint(v);
    return v;
}

double toNorm(int p, double v) {
    const ParamInfo& i = info(p);
    v = std::clamp(std::isfinite(v) ? v : i.def, i.lo, i.hi);
    if (i.kind == K::Log) return std::log(v / i.lo) / std::log(i.hi / i.lo);
    return i.hi > i.lo ? (v - i.lo) / (i.hi - i.lo) : 0;
}

double fromNorm(int p, double n) {
    const ParamInfo& i = info(p);
    n = std::clamp(std::isfinite(n) ? n : 0.0, 0.0, 1.0);
    double v = i.kind == K::Log ? i.lo * std::pow(i.hi / i.lo, n) : i.lo + n * (i.hi - i.lo);
    return clampValue(p, v);
}

std::string valueText(int p, double v) {
    const ParamInfo& i = info(p);
    std::string unit = i.unit;
    switch (i.kind) {
    case K::Choice: return i.choices[(size_t)std::clamp((int)std::nearbyint(v), 0, (int)i.choices.size() - 1)];
    case K::Toggle: return v >= 0.5 ? "On" : "Off";
    case K::Int:
        return util::format(i.lo < 0 ? "%+d%s%s" : "%d%s%s", (int)std::nearbyint(v), unit.empty() ? "" : " ", unit.c_str());
    default: break;
    }
    if (unit == "%") return util::format("%.0f %%", i.hi > 1 ? v : v * 100);  // (0…1 as a share; 0…100 as it is)
    if (unit == "ms") return util::format(v < 10 ? "%.1f ms" : "%.0f ms", v);
    if (unit == "Hz") return v >= 1000 ? util::format("%.2f kHz", v / 1000) : util::format(v < 10 ? "%.2f Hz" : "%.0f Hz", v);
    if (unit == "s") return v < 1 ? util::format("%.0f ms", v * 1000) : util::format("%.2f s", v);
    if (unit == "dB") return util::format("%+.1f dB", v);
    if (unit.empty()) return util::format("%.1f", v);
    return util::format("%+.0f %s", v, unit.c_str());
}

Patch::Patch() {
    for (int p = 0; p < PARAMS; p++) v[p] = info(p).def;
}

bool Patch::operator==(const Patch& o) const {
    for (int p = 0; p < PARAMS; p++)
        if (v[p] != o.v[p]) return false;
    bool sameWave = drawn == o.drawn || (drawn && o.drawn && *drawn == *o.drawn);
    for (int k = 0; k < LFOS; k++) {
        const auto &a = lfoShapes[k], &b = o.lfoShapes[k];
        if (a != b && (!a || !b || lineShapeToJson(*a).dump() != lineShapeToJson(*b).dump())) return false;
    }
    for (int k = 0; k < OSCILLATORS; k++) {
        const auto &a = customTables[k], &b = o.customTables[k];
        if (a != b && (!a || !b || a->frames != b->frames)) return false;
    }
    if ((sample ? sample->clip : nullptr) != (o.sample ? o.sample->clip : nullptr)) return false;
    if (tuning != o.tuning && (!tuning || !o.tuning || tuning->name != o.tuning->name ||
                               tuning->scaleText != o.tuning->scaleText || tuning->mapText != o.tuning->mapText))
        return false;
    return sameWave && mods == o.mods && name == o.name && category == o.category;
}

std::vector<float> fitWave(const std::vector<float>& wave) {
    std::vector<float> out((size_t)WAVE_POINTS, 0.0f);
    size_t n = wave.size();
    if (n < 2) return out;
    for (int i = 0; i < WAVE_POINTS; i++) {  // (read as one cycle: the last point leads back to the first)
        double at = (double)i * n / WAVE_POINTS;
        size_t a = (size_t)at % n, b = (a + 1) % n;
        double f = at - std::floor(at);
        double v = wave[a] + (wave[b] - wave[a]) * f;
        out[(size_t)i] = std::isfinite(v) ? (float)std::clamp(v, -1.0, 1.0) : 0.0f;
    }
    return out;
}

Patch drawnPatch() {
    Patch p;
    p.name = "Drawn";
    std::vector<float> sine((size_t)WAVE_POINTS);
    for (int i = 0; i < WAVE_POINTS; i++) sine[(size_t)i] = (float)std::sin(2 * 3.14159265358979323846 * i / WAVE_POINTS);
    p.drawn = std::make_shared<const std::vector<float>>(std::move(sine));
    return p;
}

int customWave() { return TABLE_WAVES + wavetable::TABLES; }

std::shared_ptr<Clip> soundClip(const std::string& path, std::string& error) {
    AudioPtr data;
    int sr = 0;
    if (!file_io::loadAudio(path, data, sr, error)) return nullptr;
    auto clip = std::make_shared<Clip>();
    clip->kind = Kind::Audio;
    clip->name = util::baseName(path);
    clip->source = data;
    clip->sourceSr = sr;
    clip->sourcePath = path;
    return clip;
}

std::shared_ptr<const SampleSource> sampleSourceOf(const std::shared_ptr<Clip>& clip) {
    if (!clip) return nullptr;
    if (SampleSourcePtr made = makeSampleSource(clip)) return made;
    auto silent = std::make_shared<SampleSource>();  // (its sound missing: silent, the clip kept to be saved and found)
    silent->clip = clip, silent->sampleRate = 48000;
    return silent;
}

bool isBipolarSource(int source) { return (source >= LFO && source <= LFO8) || source == BEND; }

double routedValue(const Mod& mod, double v) {
    if (mod.flipped) v = isBipolarSource(mod.source) ? 0.5 + 0.5 * v : 2 * v - 1;
    if (mod.curve == 0) return v;
    double magnitude = std::min(1.0, std::fabs(v)), p = std::clamp(mod.curve, -10.0, 10.0);
    double bent = (std::exp(p * magnitude) - 1) / (std::exp(p) - 1);  // (Vital's power scale: 0 and 1 kept)
    return v < 0 ? -bent : bent;
}

const Mod* Patch::modOf(int source, int target) const {
    for (const Mod& m : mods)
        if (m.source == source && m.target == target) return &m;
    return nullptr;
}

void Patch::setMod(int source, int target, double depth) {
    depth = std::isfinite(depth) ? std::clamp(depth, -1.0, 1.0) : 0.0;
    for (size_t i = 0; i < mods.size(); i++)
        if (mods[i].source == source && mods[i].target == target) {
            if (depth == 0) mods.erase(mods.begin() + (long)i);
            else mods[i].depth = depth;
            return;
        }
    if (depth != 0 && source >= 0 && source < SOURCES && target >= 0 && target < PARAMS && info(target).mod)
        mods.push_back({source, target, depth});
}

Json toJson(const Patch& p, const std::function<std::string(const Clip&)>& sampleFile) {
    Json params = Json::object();
    for (int i = 0; i < PARAMS; i++) params.set(info(i).key, Json(p.v[i]));
    Json mods = Json::array();
    for (const Mod& m : p.mods)
    {
        Json mod = Json::object({{"source", Json(sourceKey(m.source))}, {"target", Json(info(m.target).key)},
                                 {"depth", Json(m.depth)}});
        if (m.flipped) mod.set("flipped", Json(true));  // (the options only when used: older files read the same)
        if (m.curve != 0) mod.set("curve", Json(m.curve));
        if (m.bypass) mod.set("bypass", Json(true));
        mods.push(mod);
    }
    Json out = Json::object({{"format", Json(FORMAT)}, {"version", Json(1)}, {"name", Json(p.name)},
                             {"category", Json(p.category)}, {"params", params}, {"mods", mods}});
    for (int k = 0; k < OSCILLATORS; k++)  // (each oscillator's own wavetable, only when it has one)
        if (p.customTables[k]) out.set("osc" + std::to_string(k + 1) + "_table", customTableToJson(*p.customTables[k]));
    for (int k = 0; k < LFOS; k++)  // (each LFO's drawn shape, only when it has one)
        if (p.lfoShapes[k]) out.set("lfo" + std::to_string(k + 1) + "_drawn", lineShapeToJson(*p.lfoShapes[k]));
    if (p.sample && p.sample->clip) {
        const Clip& clip = *p.sample->clip;
        out.set("sample", Json::object({{"file", Json(sampleFile ? sampleFile(clip) : clip.sourcePath)}, {"name", Json(clip.name)}}));
    }
    if (p.tuning)
        out.set("tuning", Json::object({{"name", Json(p.tuning->name)}, {"scale", Json(p.tuning->scaleText)},
                                        {"map", Json(p.tuning->mapText)}}));
    if (p.drawn) {
        Json wave = Json::array();
        for (float v : *p.drawn) wave.push(Json(std::round(v * 1e5) / 1e5));  // (5 decimals: far finer than drawn)
        out.set("drawn", wave);
    }
    return out;
}

Patch fromJson(const Json& j,
               const std::function<std::shared_ptr<Clip>(const std::string& file, const std::string& name)>& sampleClip) {
    Patch p;
    p.name = j.str("name", "Init");
    p.category = j.str("category");
    for (const auto& kv : j["params"].members()) {
        int i = paramOf(kv.first);
        if (i >= 0 && kv.second.isNumber()) p.v[i] = clampValue(i, kv.second.toDouble());
    }
    for (const Json& m : j["mods"].items()) {
        int s = sourceOf(m.str("source")), t = paramOf(m.str("target"));
        if (s < 0 || t < 0) continue;
        p.setMod(s, t, m.num("depth", 0));
        for (Mod& made : p.mods)
            if (made.source == s && made.target == t) {
                made.flipped = m.flag("flipped", false);
                double curve = m.num("curve", 0);
                made.curve = std::isfinite(curve) ? std::clamp(curve, -10.0, 10.0) : 0.0;
                made.bypass = m.flag("bypass", false);
            }
    }
    for (int k = 0; k < OSCILLATORS; k++) {
        std::string key = "osc" + std::to_string(k + 1) + "_table";
        if (j.has(key)) p.customTables[k] = customTableFromJson(j[key]);  // (damaged: none, the oscillator a saw)
    }
    for (int k = 0; k < LFOS; k++) {
        std::string key = "lfo" + std::to_string(k + 1) + "_drawn";
        if (j.has(key)) p.lfoShapes[k] = std::make_shared<const LineShape>(lineShapeFromJson(j[key]));
        // (1.1.0's "One shot" switch: the mode One shot now)
        std::string old = k == 0 ? "lfo_oneshot" : "lfo" + std::to_string(k + 1) + "_oneshot";
        const Json& params = j["params"];
        if (params[old].isNumber() && params[old].toDouble() >= 0.5 && !params.has(info(LFO_PARAMS[k].mode).key))
            p.v[LFO_PARAMS[k].mode] = LFO_MODE_ONE_SHOT;
    }
    if (const Json& s = j["sample"]; s.isObject() && !s.str("file").empty()) {
        std::string file = s.str("file"), name = s.str("name", util::baseName(file)), error;
        std::shared_ptr<Clip> clip = sampleClip ? sampleClip(file, name) : nullptr;
        if (!sampleClip && util::fileExists(file)) clip = soundClip(file, error);
        if (!clip) util::debugf("synth: the sample oscillator's sound %s can't be read%s%s\n", file.c_str(),
                                error.empty() ? "" : ": ", error.c_str());
        p.sample = sampleSourceOf(clip);
    }
    if (const Json& t = j["tuning"]; t.isObject()) {  // (read again from its files' text; damaged: none)
        Tuning tuning;
        std::string error;
        tuning.name = t.str("name");
        bool read = (t.str("scale").empty() || readScale(t.str("scale"), tuning, error)) &&
                    (t.str("map").empty() || readKeyboardMap(t.str("map"), tuning, error));
        if (read) p.tuning = std::make_shared<const Tuning>(std::move(tuning));
        else util::debugf("synth: the tuning %s can't be read (%s): equal temperament\n", tuning.name.c_str(), error.c_str());
    }
    if (j.has("drawn")) {  // a Drawn synth's: its wave as one cycle
        const Json& wave = j["drawn"];
        if (wave.isArray() && wave.items().size() >= 2) {
            std::vector<float> w;
            for (const Json& v : wave.items()) w.push_back(v.isNumber() ? (float)v.toDouble() : 0.0f);
            p.drawn = std::make_shared<const std::vector<float>>(fitWave(w));
        } else {  // (damaged: still the Drawn synth, its wave the sine it starts with, not another instrument)
            util::debugf("synth: a Drawn synth's wave was unreadable: the sine it starts with instead\n");
            p.drawn = drawnPatch().drawn;
        }
    }
    return p;
}

double tailS(const Patch& patch) { return std::min(MAX_TAIL_S, patch[E1_R]); }
double fxTailS(const Patch& patch, double beatS) { return fx::fxTailSeconds(&patch.v[FX_FIRST], beatS); }

bool plays(const Track& track) {
    return std::atomic_load(&track.synth) && !track.sampler && !track.padKit && !track.instrument && !track.usesRack &&
           !track.ext.on;
}

live::NoteRender noteRenderer(const Track& track) {
    PatchPtr patch = std::atomic_load(&track.synth);
    if (!patch || !plays(track)) return sampler::noteRenderer(track);
    wavetable::frameCount(0);  // (the wavetables built now, once, not with the first note: about 9 ms)
    TempoMapPtr map = clip_hooks::currentTempoMap();
    double beatS = map ? map->beatSAt(0) : 0.5;
    live::NoteRender r;
    r.render = [patch, beatS](int pitch, int velocity, double durationS, int sr) {
        return renderNote(*patch, pitch, velocity, durationS, sr, beatS);
    };
    r.channels = 2;
    r.period = [](int, int) { return -1.0; };  // (unison, drift and the LFO: no exact period; LOOP_S crossfaded)
    r.releaseS = tailS(*patch) + fxTailS(*patch, beatS);
    return r;
}

// --- presets ---

namespace {
std::string gShipped;
}

void setShippedFolder(const std::string& dir) { gShipped = dir; }
std::string shippedFolder() {
    return gShipped.empty() ? util::joinPath(util::joinPath(plat::dataDir(), "presets"), "synth") : gShipped;
}
std::string userFolder() { return util::joinPath(paths::dataDir("presets"), "synth"); }

std::vector<Preset> presets() {
    std::vector<Preset> out;
    for (int user = 0; user < 2; user++) {
        std::string root = user ? userFolder() : shippedFolder();
        std::vector<Preset> found;
        for (const auto& dir : util::listDir(root)) {
            if (!dir.isDir) continue;
            for (const auto& f : util::listDir(util::joinPath(root, dir.name)))
                if (!f.isDir && util::extension(f.name) == ".json")
                    found.push_back({util::stem(f.name), dir.name, util::joinPath(util::joinPath(root, dir.name), f.name),
                                     user == 1});
        }
        std::stable_sort(found.begin(), found.end(), [](const Preset& a, const Preset& b) {
            if (a.category != b.category) return util::compareNatural(a.category, b.category) < 0;
            return util::compareNatural(a.name, b.name) < 0;
        });
        out.insert(out.end(), found.begin(), found.end());
    }
    util::debugf("synth: %zu presets (%s, %s)\n", out.size(), shippedFolder().c_str(), userFolder().c_str());
    return out;
}

bool load(const std::string& path, Patch& out, std::string& error) {
    std::string text;
    if (!util::readFile(path, text)) {
        error = "Cannot read " + path;
        return false;
    }
    Json j = Json::parse(text, &error);
    if (!j.isObject() || !format_marker::isFormat(j.str("format"), FORMAT)) {
        if (error.empty()) error = path + " is not a synth preset";
        return false;
    }
    out = fromJson(j);
    if (out.name.empty() || out.name == "Init") out.name = util::stem(path);
    if (out.category.empty()) out.category = util::baseName(util::dirName(path));
    util::debugf("synth: preset \"%s\" (%s) loaded from %s, %zu modulations\n", out.name.c_str(), out.category.c_str(),
                 path.c_str(), out.mods.size());
    return true;
}

bool save(const Patch& patch, const std::string& name, const std::string& category, std::string& path,
          std::string& error) {
    auto safe = [](std::string s) {
        for (char& c : s)
            if (c == '/' || (unsigned char)c < 32) c = '_';
        s = util::trim(s);
        return s == "." || s == ".." ? std::string() : s;
    };
    std::string n = safe(name), c = safe(category.empty() ? "User" : category);
    if (n.empty() || c.empty()) {
        error = "The preset needs a name";
        return false;
    }
    std::string dir = util::joinPath(userFolder(), c);
    if (!util::makeDirs(dir)) {
        error = "Cannot make the folder " + dir;
        return false;
    }
    Patch p = patch;
    p.name = n, p.category = c;
    path = util::joinPath(dir, n + ".json");
    if (!util::writeFile(path, toJson(p).dump(2) + "\n")) {
        error = "Cannot write " + path;
        return false;
    }
    util::debugf("synth: preset \"%s\" saved to %s\n", n.c_str(), path.c_str());
    return true;
}

}  // namespace subsynth
