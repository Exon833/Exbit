// A built-in synth control's description (audio/synth_patch.h's table, and the effects' in synth/synth_effects.h):
// what files call it, what the window shows, its range and whether modulation may move it.
#pragma once
#include <vector>

namespace subsynth {

struct ParamInfo {
    enum Kind { Number, Log, Int, Choice, Toggle };
    const char* key;      // in files
    const char* name;     // shown
    const char* section;  // "Osc 1", "Filter"…
    Kind kind;
    double lo, hi, def;
    const char* unit;     // after the value ("Hz", "s"…)
    std::vector<const char*> choices;  // Choice
    bool mod;             // a modulation target
};

}  // namespace subsynth
