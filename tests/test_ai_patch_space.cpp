// The AI's patch space and sound generator (ai/data/patch_space.h, ai/data/patch_generator.h): one control per Param,
// described from the synth's own table; the controls left out never change a rendered note (or are the sample
// oscillator's); every shipped preset goes to numbers and back exactly, and through its JSON file; the generator
// reaches every included control, choice, source and target, gives the same sound for the same seed, passes its own
// checks, keeps to its curriculum level and never touches an excluded control; and how many notes a second it
// renders on this machine's cores.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <set>

#include "ai/data/patch_generator.h"
#include "ai/data/patch_space.h"
#include "audio/synth/custom_wavetable.h"
#include "audio/synth/lfo_line_shape.h"
#include "audio/workers.h"
#include "check.h"
#include "core/json.h"
#include "core/util.h"

using namespace ai;
using namespace subsynth;

namespace {

// the largest difference between two representations (a different index, routing or table: infinity)
double representationDifference(const PatchRepresentation& a, const PatchRepresentation& b) {
    const double different = INFINITY;
    if (a.continuousValues.size() != b.continuousValues.size() || a.choiceIndices != b.choiceIndices) return different;
    double largest = 0;
    for (size_t i = 0; i < a.continuousValues.size(); i++)
        largest = std::max(largest, (double)std::fabs(a.continuousValues[i] - b.continuousValues[i]));
    for (int s = 0; s < MOD_SLOTS; s++) {
        const ModSlot &x = a.modSlots[s], &y = b.modSlots[s];
        if (x.sourceIndex != y.sourceIndex || x.targetIndex != y.targetIndex || x.flipped != y.flipped) return different;
        largest = std::max({largest, (double)std::fabs(x.depth - y.depth), (double)std::fabs(x.curve - y.curve) / 10});
    }
    for (int o = 0; o < OSCILLATORS; o++) {
        if (a.customTableFrames[o].size() != b.customTableFrames[o].size()) return different;
        for (size_t f = 0; f < a.customTableFrames[o].size(); f++)
            for (size_t i = 0; i < a.customTableFrames[o][f].size(); i++)
                largest = std::max(largest, (double)std::fabs(a.customTableFrames[o][f][i] - b.customTableFrames[o][f][i]));
    }
    for (int l = 0; l < LFOS; l++)
        if (a.drawnLfoShapes[l] != b.drawnLfoShapes[l]) return different;
    if (a.excludedControlValues != b.excludedControlValues) return different;
    return largest;
}

// one note of the patch, stereo, at the analysis rate
std::vector<float> renderedNote(const Patch& patch) {
    Note note;
    note.start = 0, note.end = 0.3, note.pitch = 57, note.velocity = 100;
    AudioPtr audio = render(patch, {note}, ANALYSIS_RATE, note.end);
    return audio ? audio->samples : std::vector<float>();
}

void testControls() {
    const std::vector<PatchControl>& controls = patchControls();
    CHECK((int)controls.size() == PARAMS);
    int included = 0, excluded = 0;
    std::set<std::string> excludedSections;
    for (int p = 0; p < (int)controls.size(); p++) {
        const PatchControl& control = controls[(size_t)p];
        const ParamInfo& synthInfo = info(p);
        CHECK(control.parameter == p && std::string(control.key) == synthInfo.key);
        CHECK(std::string(control.section) == synthInfo.section);
        CHECK(control.lowest == synthInfo.lo && control.highest == synthInfo.hi);
        CHECK(control.logarithmic == (synthInfo.kind == ParamInfo::Log));
        CHECK(control.modulatable == synthInfo.mod);
        bool choiceKind = control.kind == ControlKind::Choice || control.kind == ControlKind::Switch;
        CHECK(choiceKind == (control.choiceCount > 0));
        if (control.kind == ControlKind::Choice) CHECK(control.choiceCount == (int)synthInfo.choices.size());
        if (control.kind == ControlKind::Switch) CHECK(control.choiceCount == 2);
        if (control.included()) included++;
        else excluded++, excludedSections.insert(control.section);
        if (std::string(control.section) == "Sample") CHECK(!control.included());
    }
    CHECK(!controls[MPE].included() && !controls[MPE_BEND].included());
    CHECK(included + excluded == PARAMS);
    CHECK((int)(continuousParameters().size() + choiceParameters().size()) == included);
    for (int p : modulationTargetParameters()) CHECK(controls[(size_t)p].included() && controls[(size_t)p].modulatable);
    for (int s : modulationSources()) CHECK(s != MODWHEEL && s != BEND && s != PRESSURE && s != TIMBRE);
    CHECK((int)modulationSources().size() == SOURCES - 4);
    printf("controls: %d in all, %d the AI sets (%zu as numbers, %zu as choices), %d excluded; %zu modulation targets, "
           "%zu sources\n", PARAMS, included, continuousParameters().size(), choiceParameters().size(), excluded,
           modulationTargetParameters().size(), modulationSources().size());
    for (const PatchControl& control : controls)
        if (!control.included()) printf("  excluded %-20s (%s): %s\n", control.key, control.section, control.exclusionReason);
}

// an excluded control turned to its other end never changes a rendered note (Init's saw, and a pad with unison)
void testExcludedControlsDoNotChangeANote() {
    Patch pad;
    pad.v[UNISON] = 5, pad.v[O2_LEVEL] = 0.7, pad.v[E1_A] = 0.1;
    for (const Patch& base : {Patch(), pad}) {
        const std::vector<float> reference = renderedNote(base);
        for (const PatchControl& control : patchControls()) {
            if (control.included()) continue;
            Patch changed = base;
            changed.v[control.parameter] = info(control.parameter).def == control.highest ? control.lowest : control.highest;
            if (renderedNote(changed) != reference) {
                CHECK(!"an excluded control changes a rendered note");
                printf("  %s changes a rendered note\n", control.key);
            }
        }
    }
}

void testRoundTrip() {
    std::vector<Preset> shipped;
    for (const Preset& preset : presets())
        if (!preset.user) shipped.push_back(preset);
    CHECK(shipped.size() >= 30);
    CHECK(shippedPresetRepresentations().size() == shipped.size());
    int exact = 0;
    double largestJsonDifference = 0;
    for (const Preset& preset : shipped) {
        Patch patch;
        std::string error;
        CHECK(load(preset.path, patch, error));
        CHECK(!patch.sample && !patch.tuning && !patch.drawn);  // (none in the representation: none shipped)
        PatchRepresentation representation = representationOf(patch);
        Patch back = patchFrom(representation);
        back.name = patch.name, back.category = patch.category;
        // values within float rounding of their range (or relative, logarithmic ones); everything else exactly
        bool same = back.mods.size() == patch.mods.size();
        for (int p = 0; p < PARAMS; p++) {
            const PatchControl& control = patchControls()[(size_t)p];
            double tolerance = control.logarithmic ? 1e-5 * std::fabs(patch.v[p]) : 1e-6 * (control.highest - control.lowest);
            if (std::fabs(back.v[p] - patch.v[p]) > tolerance) {
                same = false;
                printf("  %s: %s %g, back %g\n", preset.name.c_str(), control.key, patch.v[p], back.v[p]);
            }
        }
        for (size_t m = 0; same && m < patch.mods.size(); m++) {
            const Mod &a = patch.mods[m], &b = back.mods[m];
            same = a.source == b.source && a.target == b.target && std::fabs(a.depth - b.depth) < 1e-6 &&
                   a.flipped == b.flipped && std::fabs(a.curve - b.curve) < 1e-5 && a.bypass == b.bypass;
        }
        for (int o = 0; o < OSCILLATORS; o++)
            same = same && (patch.customTables[o] ? back.customTables[o] && back.customTables[o]->frames == patch.customTables[o]->frames
                                                  : !back.customTables[o]);
        for (int l = 0; l < LFOS; l++) same = same && back.lfoShapes[l] == patch.lfoShapes[l];
        CHECK(same);
        exact += same;
        // the numbers again from the patch made of them: the very same numbers
        CHECK(representationDifference(representationOf(back), representation) == 0);
        // and through the preset's JSON
        Json saved = Json::parse(toJson(back).dump(2));
        PatchRepresentation loaded = representationOf(fromJson(saved));
        for (int l = 0; l < LFOS; l++)  // (a drawn LFO shape is read into a new one: compared by its text)
            if (loaded.drawnLfoShapes[l] && representation.drawnLfoShapes[l] &&
                lineShapeToJson(*loaded.drawnLfoShapes[l]).dump() == lineShapeToJson(*representation.drawnLfoShapes[l]).dump())
                loaded.drawnLfoShapes[l] = representation.drawnLfoShapes[l];
        double difference = representationDifference(loaded, representation);
        CHECK(difference < 1e-4);
        largestJsonDifference = std::max(largestJsonDifference, difference);
    }
    printf("round trip: %d of %zu shipped presets exact; through JSON within %g\n", exact, shipped.size(),
           largestJsonDifference);
}

// every included control, choice, source and target is drawn by the generator (whole ranges: below 0.1 and above 0.9)
void testReachability() {
    for (GeneratorMode mode : {GeneratorMode::PresetPrior, GeneratorMode::FullyRandom}) {
        GeneratorSettings settings;
        settings.mode = mode;
        const size_t continuousCount = continuousParameters().size(), choiceCount = choiceParameters().size();
        std::vector<float> lowest(continuousCount, 1.f), highest(continuousCount, 0.f);
        std::vector<std::set<int>> choicesSeen(choiceCount);
        std::set<int> sourcesSeen, targetsSeen;
        int customTables = 0;
        for (uint64_t seed = 0; seed < 3000; seed++) {
            PatchRepresentation r = representationOf(drawSynthNote(seed, settings).patch);
            for (size_t i = 0; i < continuousCount; i++)
                lowest[i] = std::min(lowest[i], r.continuousValues[i]), highest[i] = std::max(highest[i], r.continuousValues[i]);
            for (size_t i = 0; i < choiceCount; i++) choicesSeen[i].insert(r.choiceIndices[i]);
            for (const ModSlot& slot : r.modSlots)
                if (!slot.empty()) sourcesSeen.insert(slot.sourceIndex), targetsSeen.insert(slot.targetIndex);
            for (int o = 0; o < OSCILLATORS; o++) customTables += !r.customTableFrames[o].empty();
        }
        int unreached = 0;
        for (size_t i = 0; i < continuousCount; i++)
            if (lowest[i] > 0.1f || highest[i] < 0.9f) {
                unreached++;
                printf("  %s: only %.2f…%.2f\n", patchControls()[(size_t)continuousParameters()[i]].key, lowest[i], highest[i]);
            }
        for (size_t i = 0; i < choiceCount; i++)
            if ((int)choicesSeen[i].size() != patchControls()[(size_t)choiceParameters()[i]].choiceCount) {
                unreached++;
                printf("  %s: %zu choices of %d\n", patchControls()[(size_t)choiceParameters()[i]].key,
                       choicesSeen[i].size(), patchControls()[(size_t)choiceParameters()[i]].choiceCount);
            }
        CHECK(unreached == 0);
        CHECK(sourcesSeen.size() == modulationSources().size());
        CHECK(targetsSeen.size() == modulationTargetParameters().size());
        CHECK(customTables > 0);  // (the "Custom" wave plays a table the generator draws)
        printf("reachability (%s): %d controls unreached, %zu of %zu sources, %zu of %zu targets, %d custom tables\n",
               mode == GeneratorMode::PresetPrior ? "preset prior" : "fully random", unreached, sourcesSeen.size(),
               modulationSources().size(), targetsSeen.size(), modulationTargetParameters().size(), customTables);
    }
    // a perturbed preset: a shipped preset's custom table and drawn LFO shape come along, and it isn't the preset
    GeneratorSettings perturbed;
    perturbed.mode = GeneratorMode::PerturbedPreset;
    int withTable = 0, withDrawnShape = 0, unchanged = 0;
    for (uint64_t seed = 0; seed < 600; seed++) {
        PatchRepresentation r = representationOf(drawSynthNote(seed, perturbed).patch);
        withTable += !r.customTableFrames[0].empty();
        for (const auto& shape : r.drawnLfoShapes) withDrawnShape += shape != nullptr;
        for (const PatchRepresentation& preset : shippedPresetRepresentations()) unchanged += representationDifference(r, preset) == 0;
    }
    CHECK(withTable > 0 && withDrawnShape > 0 && unchanged == 0);
}

void testDeterminism() {
    for (GeneratorMode mode : {GeneratorMode::PresetPrior, GeneratorMode::PerturbedPreset, GeneratorMode::FullyRandom}) {
        GeneratorSettings settings;
        settings.mode = mode;
        GeneratedSound a = generateSound(1234, settings), b = generateSound(1234, settings), c = generateSound(1235, settings);
        CHECK(toJson(a.note.patch).dump() == toJson(b.note.patch).dump());
        CHECK(a.mono == b.mono && a.note.pitch == b.note.pitch && a.note.lengthSeconds == b.note.lengthSeconds);
        CHECK(toJson(a.note.patch).dump() != toJson(c.note.patch).dump());
    }
}

void testChecks() {
    CHECK(!renderProblem(std::vector<float>(2000, 0.f)).empty());          // silent
    std::vector<float> loud(2000, 0.5f);
    CHECK(renderProblem(loud).empty());
    loud[77] = 1.2f;
    CHECK(!renderProblem(loud).empty());                                   // clipping
    loud[77] = NAN;
    CHECK(!renderProblem(loud).empty());                                   // not finite
    // every generated sound passes them, within its length
    int fallbacks = 0;
    for (GeneratorMode mode : {GeneratorMode::PresetPrior, GeneratorMode::PerturbedPreset, GeneratorMode::FullyRandom}) {
        GeneratorSettings settings;
        settings.mode = mode;
        int tries = 0;
        for (uint64_t seed = 0; seed < 40; seed++) {
            GeneratedSound sound = generateSound(seed, settings);
            float peak = 0;
            bool finite = true;
            for (float x : sound.mono) peak = std::max(peak, std::fabs(x)), finite = finite && std::isfinite(x);
            CHECK(finite && peak > 0.001f && peak <= 1.f);
            CHECK(sound.mono.size() <= (size_t)(settings.maximumSeconds * ANALYSIS_RATE) + 1);
            tries += sound.tries, fallbacks += sound.fallback;
        }
        printf("checks: %.2f draws per sound (%s)\n", tries / 40.0,
               mode == GeneratorMode::PresetPrior ? "preset prior" : mode == GeneratorMode::PerturbedPreset ? "perturbed" : "fully random");
    }
    CHECK(fallbacks == 0);
    // nothing passing: Init's patch instead
    GeneratorSettings impossible;
    impossible.maximumSeconds = 0.01;
    GeneratedSound fallback = generateSound(5, impossible);
    Patch init;
    CHECK(fallback.fallback && toJson(fallback.note.patch).dump() == toJson(init).dump() && !fallback.mono.empty());
}

// below its level a section stays at Init's; at each level the sections it adds are drawn; excluded controls never move
void testCurriculumAndExclusions() {
    const Patch init;
    for (GeneratorMode mode : {GeneratorMode::PresetPrior, GeneratorMode::PerturbedPreset, GeneratorMode::FullyRandom})
        for (int level = 1; level <= CURRICULUM_LEVELS; level++) {
            GeneratorSettings settings;
            settings.mode = mode, settings.curriculumLevel = level;
            int outside = 0, excludedChanged = 0, newSectionsChanged = 0;
            for (uint64_t seed = 0; seed < 150; seed++) {
                Patch patch = drawSynthNote(seed, settings).patch;
                for (const PatchControl& control : patchControls()) {
                    // (moved: past float rounding of its 0…1 value)
                    const int p = control.parameter;
                    bool changed = std::fabs(toNorm(p, patch.v[p]) - toNorm(p, init.v[p])) > 1e-6;
                    if (!control.included()) excludedChanged += changed;
                    else if (curriculumLevelOf(control.section) > level) outside += changed;
                    else if (curriculumLevelOf(control.section) == level) newSectionsChanged += changed;
                }
                for (const Mod& mod : patch.mods)
                    outside += curriculumLevelOf(sourceName(mod.source)) > level || curriculumLevelOf(info(mod.target).section) > level;
                for (int o = 0; o < OSCILLATORS; o++)
                    outside += patch.customTables[o] && curriculumLevelOf(info(OSC[o].wave).section) > level;
                for (int l = 0; l < LFOS; l++)
                    outside += patch.lfoShapes[l] && curriculumLevelOf(info(LFO_PARAMS[l].shape).section) > level;
                excludedChanged += patch.sample || patch.tuning || patch.drawn;
            }
            CHECK(outside == 0 && excludedChanged == 0 && newSectionsChanged > 0);
            if (outside || excludedChanged || !newSectionsChanged)
                printf("  curriculum level %d (mode %d): %d outside it, %d excluded changed, %d of its own changed\n", level,
                       (int)mode, outside, excludedChanged, newSectionsChanged);
        }
}

void testThroughput() {
    workers::Pool pool(workers::workersFor(0), false);
    for (GeneratorMode mode : {GeneratorMode::PresetPrior, GeneratorMode::FullyRandom}) {
        GeneratorSettings settings;
        settings.mode = mode;
        const int count = 256;
        auto start = std::chrono::steady_clock::now();
        std::vector<GeneratedSound> sounds = generateSounds(777, count, settings, pool);
        double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        CHECK((int)sounds.size() == count);
        double audioSeconds = 0;
        for (const GeneratedSound& sound : sounds) audioSeconds += (double)sound.mono.size() / ANALYSIS_RATE;
        // the same as one at a time
        CHECK(sounds[37].mono == generateSound(777 + 37, settings).mono);
        printf("throughput (%s): %.0f notes/s on %d threads (%.1f s of audio each on average, %.0fx real time)\n",
               mode == GeneratorMode::PresetPrior ? "preset prior" : "fully random", count / seconds, pool.threads() + 1,
               audioSeconds / count, audioSeconds / seconds);
    }
}

}  // namespace

int main() {
    setShippedFolder(util::absolutePath("data/presets/synth"));  // (tests run from the source folder)
    testControls();
    util::setThreadQuiet(true);  // (thousands of draws and renders below: not a log line each)
    testExcludedControlsDoNotChangeANote();
    testRoundTrip();
    testReachability();
    testDeterminism();
    testChecks();
    testCurriculumAndExclusions();
    testThroughput();
    util::setThreadQuiet(false);
    TEST_MAIN_END();
}
