// The built-in synth's controls as automation lanes (synth_lanes.h): their names, values and readouts.
#include "audio/synth/synth_lanes.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace subsynth {

namespace {
const char* const EXPRESSION_NAMES[LANES - PARAMS] = {"Mod wheel", "Pitch bend", "Aftertouch", "Timbre"};
}  // namespace

// the control's section and name, as the window's modulation list names it
std::string laneName(int what) {
    if (what >= PARAMS && what < LANES) return EXPRESSION_NAMES[what - PARAMS];
    if (what < 0 || what >= PARAMS) return "";
    return std::string(info(what).section) + " " + info(what).name;
}

// compared in place, section then name (no string built: the audio thread asks)
int laneOf(const std::string& name) {
    for (int what = PARAMS; what < LANES; what++)
        if (name == EXPRESSION_NAMES[what - PARAMS]) return what;
    for (int p = 0; p < PARAMS; p++) {
        const ParamInfo& i = info(p);
        const size_t sectionLength = std::strlen(i.section);
        if (name.size() > sectionLength && name[sectionLength] == ' ' && name.compare(0, sectionLength, i.section) == 0 &&
            name.compare(sectionLength + 1, std::string::npos, i.name) == 0)
            return p;
    }
    return -1;
}

// the patch's value, 0…1; the expression ones at rest (the bend centred)
double laneValue(const Patch& patch, int what) {
    if (what >= 0 && what < PARAMS) return toNorm(what, patch[what]);
    return what == LANE_BEND || what == LANE_TIMBRE ? 0.5 : 0.0;
}

// the window's readout of the value, or the bend's -1…1 and the wheels' percentage
std::string laneText(int what, double value) {
    value = std::isfinite(value) ? std::clamp(value, 0.0, 1.0) : 0.0;
    if (what >= 0 && what < PARAMS) return valueText(what, fromNorm(what, value));
    char text[32];
    if (what == LANE_BEND) std::snprintf(text, sizeof text, "%+.2f", value * 2 - 1);
    else std::snprintf(text, sizeof text, "%d %%", (int)std::lround(value * 100));
    return text;
}

}  // namespace subsynth
