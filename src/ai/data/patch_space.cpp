// The AI's patch space: the controls from the synth's own table, and a patch to numbers and back (patch_space.h).
#include "ai/data/patch_space.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>
#include <utility>

#include "audio/synth/custom_wavetable.h"
#include "core/util.h"

namespace ai {

using namespace subsynth;

namespace {

// why the AI never sets a control (null: it does); every reason checked by tests/test_ai_patch_space.cpp
const char* exclusionReasonOf(int parameter) {
    if (std::strcmp(info(parameter).section, "Sample") == 0)
        return "the sample oscillator: the AI must never play the target sound back to itself";
    switch (parameter) {
    case MPE:
    case MPE_BEND: return "live only (an MPE controller's per-note expression): a rendered note has none";
    case MONO:
    case POLYPHONY:
    case STEAL:
    case GLIDE:
    case GLIDE_CURVE:
    case GLIDE_SCALE:
    case GLIDE_LEGATO: return "only how notes follow or overlap one another, never a single rendered note (phrases: phase F)";
    default: return nullptr;
    }
}

// the synth's kinds as the AI's
ControlKind controlKindOf(ParamInfo::Kind synthKind) {
    switch (synthKind) {
    case ParamInfo::Int: return ControlKind::WholeNumber;
    case ParamInfo::Choice: return ControlKind::Choice;
    case ParamInfo::Toggle: return ControlKind::Switch;
    default: return ControlKind::Continuous;
    }
}

// the parameters of the included controls that pass `wanted`, in the enum's order
template <typename Wanted> std::vector<int> includedParametersWhere(Wanted wanted) {
    std::vector<int> parameters;
    for (const PatchControl& control : patchControls())
        if (control.included() && wanted(control)) parameters.push_back(control.parameter);
    return parameters;
}

bool isChoiceKind(const PatchControl& control) {
    return control.kind == ControlKind::Choice || control.kind == ControlKind::Switch;
}

// each Param's (or Source's) place in `list`, -1 where it isn't
std::vector<int> placesIn(const std::vector<int>& list, int size) {
    std::vector<int> places((size_t)size, -1);
    for (size_t i = 0; i < list.size(); i++) places[(size_t)list[i]] = (int)i;
    return places;
}

// the controls the AI never sets, in the enum's order
const std::vector<int>& excludedParameters() {
    static const std::vector<int> parameters = [] {
        std::vector<int> made;
        for (const PatchControl& control : patchControls())
            if (!control.included()) made.push_back(control.parameter);
        return made;
    }();
    return parameters;
}

}  // namespace

const std::vector<PatchControl>& patchControls() {
    static const std::vector<PatchControl> controls = [] {
        std::vector<PatchControl> made;
        for (int p = 0; p < PARAMS; p++) {
            const ParamInfo& synthInfo = info(p);
            const ControlKind kind = controlKindOf(synthInfo.kind);
            const int choiceCount = kind == ControlKind::Choice || kind == ControlKind::Switch
                                        ? (int)std::lround(synthInfo.hi - synthInfo.lo) + 1 : 0;
            made.push_back({p, synthInfo.key, synthInfo.name, synthInfo.section, kind, choiceCount, synthInfo.lo,
                            synthInfo.hi, synthInfo.kind == ParamInfo::Log, synthInfo.mod, exclusionReasonOf(p)});
        }
        return made;
    }();
    return controls;
}

const std::vector<int>& continuousParameters() {
    static const std::vector<int> parameters = includedParametersWhere([](const PatchControl& c) { return !isChoiceKind(c); });
    return parameters;
}

const std::vector<int>& choiceParameters() {
    static const std::vector<int> parameters = includedParametersWhere(isChoiceKind);
    return parameters;
}

const std::vector<int>& modulationTargetParameters() {
    static const std::vector<int> parameters = includedParametersWhere([](const PatchControl& c) { return c.modulatable; });
    return parameters;
}

const std::vector<int>& modulationSources() {
    static const std::vector<int> sources = [] {
        std::vector<int> made;
        for (int s = 0; s < SOURCES; s++)  // (the live ones are 0, or TIMBRE's 0.5, in a render: no use to the AI)
            if (s != MODWHEEL && s != BEND && s != PRESSURE && s != TIMBRE) made.push_back(s);
        return made;
    }();
    return sources;
}

PatchRepresentation representationOf(const Patch& patch) {
    static const std::vector<int> sourcePlaces = placesIn(modulationSources(), SOURCES);
    static const std::vector<int> targetPlaces = placesIn(modulationTargetParameters(), PARAMS);
    PatchRepresentation representation;
    for (int p : continuousParameters()) representation.continuousValues.push_back((float)toNorm(p, patch.v[p]));
    for (int p : choiceParameters())
        representation.choiceIndices.push_back((int)std::lround(clampValue(p, patch.v[p]) - info(p).lo));
    int slot = 0;
    for (const Mod& mod : patch.mods) {
        const int sourceIndex = mod.source >= 0 && mod.source < SOURCES ? sourcePlaces[(size_t)mod.source] : -1;
        const int targetIndex = mod.target >= 0 && mod.target < PARAMS ? targetPlaces[(size_t)mod.target] : -1;
        if (mod.bypass || sourceIndex < 0 || targetIndex < 0 || slot >= MOD_SLOTS) {
            util::debugf("ai: patch %s: the routing %s → %s left out (%s)\n", patch.name.c_str(), sourceKey(mod.source),
                         info(mod.target).key, mod.bypass ? "bypassed" : slot >= MOD_SLOTS ? "no slot left" : "not the AI's");
            continue;
        }
        representation.modSlots[slot++] = {sourceIndex, targetIndex, (float)mod.depth, (float)mod.curve, mod.flipped};
    }
    for (int o = 0; o < OSCILLATORS; o++)
        if (patch.customTables[o]) representation.customTableFrames[o] = patch.customTables[o]->frames;
    for (int l = 0; l < LFOS; l++) representation.drawnLfoShapes[l] = patch.lfoShapes[l];
    for (int p : excludedParameters()) representation.excludedControlValues.push_back(patch.v[p]);
    return representation;
}

Patch patchFrom(const PatchRepresentation& representation) {
    Patch patch;
    const std::vector<int>& continuous = continuousParameters();
    const std::vector<int>& choices = choiceParameters();
    // (fail-safe: numbers missing, from another version of the space, leave their controls at Init's)
    if (representation.continuousValues.size() != continuous.size() || representation.choiceIndices.size() != choices.size())
        util::debugf("ai: a patch of %zu numbers and %zu choices, the space has %zu and %zu: the rest at Init's\n",
                     representation.continuousValues.size(), representation.choiceIndices.size(), continuous.size(), choices.size());
    for (size_t i = 0; i < std::min(continuous.size(), representation.continuousValues.size()); i++)
        patch.v[continuous[i]] = fromNorm(continuous[i], representation.continuousValues[i]);
    for (size_t i = 0; i < std::min(choices.size(), representation.choiceIndices.size()); i++)
        patch.v[choices[i]] = clampValue(choices[i], info(choices[i]).lo + representation.choiceIndices[i]);
    std::set<std::pair<int, int>> routed;
    for (const ModSlot& slot : representation.modSlots) {
        if (slot.empty() || slot.sourceIndex >= (int)modulationSources().size() || slot.targetIndex < 0 ||
            slot.targetIndex >= (int)modulationTargetParameters().size())
            continue;
        Mod mod;
        mod.source = modulationSources()[(size_t)slot.sourceIndex];
        mod.target = modulationTargetParameters()[(size_t)slot.targetIndex];
        mod.depth = std::isfinite(slot.depth) ? std::clamp((double)slot.depth, -1.0, 1.0) : 0.0;
        mod.curve = std::isfinite(slot.curve) ? std::clamp((double)slot.curve, -10.0, 10.0) : 0.0;
        mod.flipped = slot.flipped;
        // (as a preset file loads: no routing of depth 0, one per source and target)
        if (mod.depth != 0 && routed.insert({mod.source, mod.target}).second) patch.mods.push_back(mod);
    }
    for (int o = 0; o < OSCILLATORS; o++) {
        if (representation.customTableFrames[o].empty()) continue;
        auto table = std::make_shared<CustomTable>();
        table->frames = representation.customTableFrames[o];
        finishCustomTable(*table);
        patch.customTables[o] = table;
    }
    for (int l = 0; l < LFOS; l++) patch.lfoShapes[l] = representation.drawnLfoShapes[l];
    for (size_t i = 0; i < std::min(excludedParameters().size(), representation.excludedControlValues.size()); i++)
        patch.v[excludedParameters()[i]] = clampValue(excludedParameters()[i], representation.excludedControlValues[i]);
    return patch;
}

}  // namespace ai
