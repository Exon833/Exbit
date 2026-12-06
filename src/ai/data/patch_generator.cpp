// Random synth sounds for the AI: drawn, rendered and checked (patch_generator.h).
#include "ai/data/patch_generator.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <random>
#include <utility>

#include "audio/synth/custom_wavetable.h"
#include "audio/workers.h"
#include "core/util.h"

namespace ai {

using namespace subsynth;

namespace {

constexpr double FROM_PRESETS_SHARE = 0.85;      // preset prior: a value as a preset has it (the rest: its whole range)
constexpr double PRIOR_SPREAD = 0.03;            // …nudged by this much (0…1 of its range, one standard deviation)
constexpr double PERTURBED_SHARE = 0.25;         // perturbed preset: the share of numbers nudged…
constexpr double PERTURBED_SPREAD = 0.08;        // …by this much
constexpr double PERTURBED_CHOICE_SHARE = 0.05;  // …and of choices drawn anew
constexpr double SILENCE_PEAK = 0.001;           // -60 dBFS: quieter is silent
constexpr double BEAT_SECONDS = 0.5;             // a synced LFO's or delay's beat, as subsynth::render's default
constexpr int LOWEST_PITCH = 36, HIGHEST_PITCH = 84;
constexpr double SHORTEST_NOTE_SECONDS = 0.2, LONGEST_NOTE_SECONDS = 1.5;
constexpr int RANDOM_TABLE_HARMONICS = 24;

// random numbers from a seed, the same on every system (the standard library's distributions differ between them)
struct SeededRandom {
    std::mt19937_64 engine;
    explicit SeededRandom(uint64_t seed) : engine(seed) {}
    double uniform() { return (double)(engine() >> 11) * 0x1.0p-53; }
    double between(double low, double high) { return low + (high - low) * uniform(); }
    int index(int count) { return std::min(count - 1, (int)(uniform() * count)); }
    bool chance(double probability) { return uniform() < probability; }
    double gaussian() { return std::sqrt(-2 * std::log(1 - uniform())) * std::cos(2 * M_PI * uniform()); }
};

float clampedUnit(double value) { return (float)std::clamp(value, 0.0, 1.0); }

// each slot's curriculum level: the numbers', the choices', the sources' and the targets'
struct SlotLevels {
    std::vector<int> continuous, choice, source, target, oscillator, lfo;
};
const SlotLevels& slotLevels() {
    static const SlotLevels levels = [] {
        SlotLevels made;
        for (int p : continuousParameters()) made.continuous.push_back(curriculumLevelOf(info(p).section));
        for (int p : choiceParameters()) made.choice.push_back(curriculumLevelOf(info(p).section));
        for (int s : modulationSources()) made.source.push_back(curriculumLevelOf(sourceName(s)));
        for (int p : modulationTargetParameters()) made.target.push_back(curriculumLevelOf(info(p).section));
        for (int o = 0; o < OSCILLATORS; o++) made.oscillator.push_back(curriculumLevelOf(info(OSC[o].wave).section));
        for (int l = 0; l < LFOS; l++) made.lfo.push_back(curriculumLevelOf(info(LFO_PARAMS[l].shape).section));
        return made;
    }();
    return levels;
}

// every routing of the shipped presets (the preset prior draws its sources, targets and depths from these)
const std::vector<ModSlot>& presetRoutings() {
    static const std::vector<ModSlot> routings = [] {
        std::vector<ModSlot> made;
        for (const PatchRepresentation& preset : shippedPresetRepresentations())
            for (const ModSlot& slot : preset.modSlots)
                if (!slot.empty()) made.push_back(slot);
        return made;
    }();
    return routings;
}

int usedSlots(const PatchRepresentation& representation) {
    int used = 0;
    for (const ModSlot& slot : representation.modSlots) used += !slot.empty();
    return used;
}

// a routing anywhere: any source, target and depth, half of them flipped, half curved
ModSlot randomRouting(SeededRandom& random) {
    ModSlot slot;
    slot.sourceIndex = random.index((int)modulationSources().size());
    slot.targetIndex = random.index((int)modulationTargetParameters().size());
    slot.depth = (float)random.between(-1, 1);
    slot.flipped = random.chance(0.5);
    slot.curve = random.chance(0.5) ? 0.f : (float)random.between(-10, 10);
    return slot;
}

// (c) every control and routing anywhere in its range
PatchRepresentation fullyRandomRepresentation(SeededRandom& random) {
    PatchRepresentation r;
    for (size_t i = 0; i < continuousParameters().size(); i++) r.continuousValues.push_back((float)random.uniform());
    for (int p : choiceParameters()) r.choiceIndices.push_back(random.index(patchControls()[(size_t)p].choiceCount));
    const int routings = random.index(MOD_SLOTS + 1);
    for (int s = 0; s < routings; s++) r.modSlots[s] = randomRouting(random);
    return r;
}

// (a) each control and routing as a random shipped preset has it (each from its own), sometimes from its whole range
PatchRepresentation presetPriorRepresentation(SeededRandom& random) {
    const std::vector<PatchRepresentation>& presets = shippedPresetRepresentations();
    if (presets.empty()) return fullyRandomRepresentation(random);  // (fail-safe: no presets, no prior)
    auto anyPreset = [&]() -> const PatchRepresentation& { return presets[(size_t)random.index((int)presets.size())]; };
    PatchRepresentation r;
    for (size_t i = 0; i < continuousParameters().size(); i++)
        r.continuousValues.push_back(random.chance(FROM_PRESETS_SHARE)
                                         ? clampedUnit(anyPreset().continuousValues[i] + PRIOR_SPREAD * random.gaussian())
                                         : (float)random.uniform());
    for (size_t i = 0; i < choiceParameters().size(); i++)
        r.choiceIndices.push_back(random.chance(FROM_PRESETS_SHARE)
                                      ? anyPreset().choiceIndices[i]
                                      : random.index(patchControls()[(size_t)choiceParameters()[i]].choiceCount));
    const std::vector<ModSlot>& routings = presetRoutings();
    const int count = random.chance(FROM_PRESETS_SHARE) ? usedSlots(anyPreset()) : random.index(MOD_SLOTS + 1);
    for (int s = 0; s < count; s++) {
        ModSlot slot = randomRouting(random);
        auto anyRouting = [&]() -> const ModSlot& { return routings[(size_t)random.index((int)routings.size())]; };
        if (!routings.empty() && random.chance(FROM_PRESETS_SHARE)) slot.sourceIndex = anyRouting().sourceIndex;
        if (!routings.empty() && random.chance(FROM_PRESETS_SHARE)) slot.targetIndex = anyRouting().targetIndex;
        if (!routings.empty() && random.chance(FROM_PRESETS_SHARE)) {
            const ModSlot& like = anyRouting();
            slot.depth = (float)std::clamp(like.depth + PRIOR_SPREAD * random.gaussian(), -1.0, 1.0);
            slot.flipped = like.flipped, slot.curve = like.curve;
        }
        r.modSlots[s] = slot;
    }
    return r;
}

// (b) a random shipped preset (none: Init), some of its numbers nudged, a few choices drawn anew, maybe a routing more
PatchRepresentation perturbedPresetRepresentation(SeededRandom& random) {
    const std::vector<PatchRepresentation>& presets = shippedPresetRepresentations();
    PatchRepresentation r = presets.empty() ? representationOf(Patch()) : presets[(size_t)random.index((int)presets.size())];
    r.excludedControlValues.clear();  // (a preset's mono and glide: Init's, the AI never sets them)
    for (float& value : r.continuousValues)
        if (random.chance(PERTURBED_SHARE)) value = clampedUnit(value + PERTURBED_SPREAD * random.gaussian());
    for (size_t i = 0; i < r.choiceIndices.size(); i++)
        if (random.chance(PERTURBED_CHOICE_SHARE))
            r.choiceIndices[i] = random.index(patchControls()[(size_t)choiceParameters()[i]].choiceCount);
    for (ModSlot& slot : r.modSlots)
        if (!slot.empty() && random.chance(PERTURBED_SHARE))
            slot.depth = (float)std::clamp(slot.depth + PERTURBED_SPREAD * random.gaussian(), -1.0, 1.0);
    const int used = usedSlots(r);
    if (used < MOD_SLOTS && random.chance(0.3)) r.modSlots[used] = randomRouting(random);
    return r;
}

// the sections past the level back to Init's, and the routings, tables and shapes that belong to them gone
void keepToCurriculumLevel(PatchRepresentation& r, int level) {
    static const PatchRepresentation init = representationOf(Patch());
    const SlotLevels& levels = slotLevels();
    for (size_t i = 0; i < r.continuousValues.size(); i++)
        if (levels.continuous[i] > level) r.continuousValues[i] = init.continuousValues[i];
    for (size_t i = 0; i < r.choiceIndices.size(); i++)
        if (levels.choice[i] > level) r.choiceIndices[i] = init.choiceIndices[i];
    for (ModSlot& slot : r.modSlots)
        if (!slot.empty() && (levels.source[(size_t)slot.sourceIndex] > level || levels.target[(size_t)slot.targetIndex] > level))
            slot = ModSlot();
    for (int o = 0; o < OSCILLATORS; o++)
        if (levels.oscillator[(size_t)o] > level) r.customTableFrames[o].clear();
    for (int l = 0; l < LFOS; l++)
        if (levels.lfo[(size_t)l] > level) r.drawnLfoShapes[l] = nullptr;
}

// a table morphing between two random cycles (a few harmonics each), 1…MAX_CUSTOM_FRAMES frames
std::vector<std::vector<float>> randomCustomTableFrames(SeededRandom& random) {
    auto randomCycle = [&] {
        std::vector<float> cycle((size_t)CUSTOM_FRAME_POINTS, 0.f);
        for (int harmonic = 1; harmonic <= RANDOM_TABLE_HARMONICS; harmonic++) {
            const double amplitude = random.uniform() / harmonic, phase = random.between(0, 2 * M_PI);
            for (int i = 0; i < CUSTOM_FRAME_POINTS; i++)
                cycle[(size_t)i] += (float)(amplitude * std::sin(2 * M_PI * harmonic * i / CUSTOM_FRAME_POINTS + phase));
        }
        float peak = 1e-6f;
        for (float x : cycle) peak = std::max(peak, std::fabs(x));
        for (float& x : cycle) x /= peak;
        return cycle;
    };
    const std::vector<float> first = randomCycle(), last = randomCycle();
    return customTableBetween(first, last, 1 + random.index(MAX_CUSTOM_FRAMES)).frames;
}

// a "Custom" wave without a table of its own given one (else it would play a saw)
void drawMissingCustomTables(PatchRepresentation& r, SeededRandom& random) {
    for (int o = 0; o < OSCILLATORS; o++) {
        const auto place = std::find(choiceParameters().begin(), choiceParameters().end(), OSC[o].wave);
        if (place != choiceParameters().end() && r.choiceIndices[(size_t)(place - choiceParameters().begin())] == customWave() &&
            r.customTableFrames[o].empty())
            r.customTableFrames[o] = randomCustomTableFrames(random);
    }
}

// how long the note's render is: the note, its release and its effects' tail (as subsynth::render makes it)
double renderedSeconds(const SynthNote& note) {
    return note.lengthSeconds + std::max(synth::RELEASE_S, tailS(note.patch)) + fxTailS(note.patch, BEAT_SECONDS);
}

// the note rendered at ANALYSIS_RATE (with its release and effects' tail), stereo interleaved; empty when it can't be
std::vector<float> renderedStereo(const SynthNote& note) {
    Note played;
    played.end = note.lengthSeconds, played.pitch = note.pitch, played.velocity = note.velocity;
    AudioPtr audio = render(note.patch, {played}, ANALYSIS_RATE, note.lengthSeconds, BEAT_SECONDS);
    return audio ? audio->samples : std::vector<float>();
}

std::vector<float> monoOf(const std::vector<float>& stereo) {
    std::vector<float> mono(stereo.size() / 2);
    for (size_t i = 0; i < mono.size(); i++) mono[i] = 0.5f * (stereo[2 * i] + stereo[2 * i + 1]);
    return mono;
}

}  // namespace

int curriculumLevelOf(const char* section) {
    static const std::pair<const char*, int> FIRST_LEVELS[] = {
        {"Osc 1", 1}, {"Filter 1", 1}, {"Env 1", 1}, {"Velocity", 1}, {"Key", 1}, {"Random", 1},
        {"Osc 2", 2}, {"Noise", 2}, {"Env 2", 2},
        {"Osc 3", 3}, {"Unison", 3}, {"Voice", 3}, {"LFO 1", 3},
        {"Filter 2", 4}, {"Env 3", 4}, {"LFO 2", 4},
        {"Distortion", 5}, {"Compressor", 5}, {"EQ", 5}, {"Chorus", 5}, {"Phaser", 5}, {"Flanger", 5},
        {"Delay", 5}, {"Reverb", 5}, {"Filter FX", 5}};
    for (const auto& [name, level] : FIRST_LEVELS)
        if (std::strcmp(name, section) == 0) return level;
    return CURRICULUM_LEVELS;  // (Env 4–6, LFO 3–8, the macros, and any section the synth gains)
}

const std::vector<PatchRepresentation>& shippedPresetRepresentations() {
    static const std::vector<PatchRepresentation> representations = [] {
        std::vector<PatchRepresentation> made;
        for (const Preset& preset : presets()) {
            Patch patch;
            std::string error;
            if (preset.user) continue;
            if (load(preset.path, patch, error)) made.push_back(representationOf(patch));
            else util::debugf("ai: the shipped preset %s left out of the generator's prior: %s\n", preset.path.c_str(), error.c_str());
        }
        util::debugf("ai: the generator's prior from %zu shipped presets\n", made.size());
        return made;
    }();
    return representations;
}

SynthNote drawSynthNote(uint64_t seed, const GeneratorSettings& settings) {
    SeededRandom random(seed);
    PatchRepresentation r = settings.mode == GeneratorMode::FullyRandom       ? fullyRandomRepresentation(random)
                            : settings.mode == GeneratorMode::PerturbedPreset ? perturbedPresetRepresentation(random)
                                                                              : presetPriorRepresentation(random);
    keepToCurriculumLevel(r, std::clamp(settings.curriculumLevel, 1, CURRICULUM_LEVELS));
    drawMissingCustomTables(r, random);
    SynthNote note;
    note.patch = patchFrom(r);
    note.pitch = LOWEST_PITCH + random.index(HIGHEST_PITCH - LOWEST_PITCH + 1);
    note.velocity = NOTE_VELOCITY;
    // (held past Env 1's delay: a note let go before its level envelope starts is silent, and the delay unreachable)
    note.lengthSeconds = note.patch.v[E1_DELAY] + random.between(SHORTEST_NOTE_SECONDS, LONGEST_NOTE_SECONDS);
    return note;
}

std::string renderProblem(const std::vector<float>& interleavedStereo) {
    if (interleavedStereo.empty()) return "nothing rendered";
    float peak = 0;
    for (float x : interleavedStereo) {
        if (!std::isfinite(x)) return "not finite";
        peak = std::max(peak, std::fabs(x));
    }
    if (peak > 1) return util::format("clipping (peak %.2f)", peak);
    if (peak < SILENCE_PEAK) return "silent";
    return "";
}

GeneratedSound generateSound(uint64_t seed, const GeneratorSettings& settings) {
    GeneratedSound sound;
    for (int attempt = 0; attempt < std::max(1, settings.maximumTries); attempt++) {
        sound.tries = attempt + 1;
        sound.note = drawSynthNote(seed + ((uint64_t)attempt << 40), settings);  // (later draws: seeds no batch reaches)
        const double seconds = renderedSeconds(sound.note);
        std::vector<float> stereo;
        std::string problem = util::format("%.1f s long", seconds);
        if (seconds <= settings.maximumSeconds) {
            stereo = renderedStereo(sound.note);
            problem = renderProblem(stereo);
        }
        if (problem.empty()) {
            sound.mono = monoOf(stereo);
            return sound;
        }
        util::debugf("ai: generated sound %llu, draw %d: %s, drawn again\n", (unsigned long long)seed, attempt + 1, problem.c_str());
    }
    util::debugf("ai: generated sound %llu: no draw passed, Init's patch instead\n", (unsigned long long)seed);
    sound.note = SynthNote();
    sound.mono = monoOf(renderedStereo(sound.note));
    sound.fallback = true;
    return sound;
}

std::vector<GeneratedSound> generateSounds(uint64_t firstSeed, int count, const GeneratorSettings& settings,
                                           workers::Pool& pool) {
    struct Batch {
        uint64_t firstSeed;
        const GeneratorSettings* settings;
        std::vector<GeneratedSound> sounds;
    } batch{firstSeed, &settings, std::vector<GeneratedSound>((size_t)std::max(0, count))};
    shippedPresetRepresentations();  // (the prior loaded here, once, not inside a job)
    const auto start = std::chrono::steady_clock::now();
    pool.run((int)batch.sounds.size(), [](void* context, int index) {
        Batch& job = *(Batch*)context;
        const bool wasQuiet = util::setThreadQuiet(true);  // (thousands of renders: not a log line each; the summary below)
        job.sounds[(size_t)index] = generateSound(job.firstSeed + (uint64_t)index, *job.settings);
        util::setThreadQuiet(wasQuiet);
    }, &batch);
    int tries = 0, fallbacks = 0;
    for (const GeneratedSound& sound : batch.sounds) tries += sound.tries, fallbacks += sound.fallback;
    util::debugf("ai: %d sounds generated in %.2f s on %d threads, %.2f draws each, %d fell back to Init\n", count,
                 std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(), pool.threads() + 1,
                 count > 0 ? (double)tries / count : 0.0, fallbacks);
    return std::move(batch.sounds);
}

}  // namespace ai
