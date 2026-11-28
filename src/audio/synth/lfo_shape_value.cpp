// The LFO's shapes and their names, and its modes' names.
#include <cmath>

#include "audio/synth/lfo.h"
#include "audio/synth/random.h"

namespace subsynth {

namespace {
constexpr double PI = 3.14159265358979323846;

// the Random shape's value (-1…1) for one cycle: a hash of seed and cycle (as synth_voice.cpp's lfoWave)
double randomValueOfCycle(uint64_t seed, int64_t cycle) {
    uint64_t state = seed ^ ((uint64_t)cycle * 0x632be59bd9b4e019ULL);
    return unitRandom(state) * 2 - 1;
}
}  // namespace

// the shape's name as shown
const char* lfoShapeName(int shape) {
    static const char* const names[LFO_SHAPES] = {"Sine",      "Triangle",      "Saw",  "Square",
                                                  "Random",    "Ramp down",     "Smooth random", "Chaos", "Drawn"};
    return shape >= 0 && shape < LFO_SHAPES ? names[shape] : names[LFO_SINE];
}

// the mode's name as shown
const char* lfoModeName(int mode) {
    static const char* const names[LFO_MODES] = {"Repeat", "One shot", "Sustain", "Loop point", "Loop hold"};
    return mode >= 0 && mode < LFO_MODES ? names[mode] : names[LFO_MODE_REPEAT];
}

// the shape's value at a phase of a cycle
double lfoShapeValue(int shape, double phase, uint64_t seed, int64_t cycle) {
    if (!std::isfinite(phase)) phase = 0;
    phase -= std::floor(phase);  // into 0…1; a phase already there is left exactly as it is
    switch (shape) {
    case LFO_TRIANGLE:
    case LFO_DRAWN: return phase < 0.5 ? 4 * phase - 1 : 3 - 4 * phase;
    case LFO_SAW: return 2 * phase - 1;
    case LFO_SQUARE: return phase < 0.5 ? 1 : -1;
    case LFO_RANDOM: return randomValueOfCycle(seed, cycle);
    case LFO_RAMP_DOWN: return 1 - 2 * phase;
    case LFO_SMOOTH_RANDOM: {  // value noise: cosine interpolation between hashed lattice values (musicdsp.org #269)
        const double from = randomValueOfCycle(seed, cycle), to = randomValueOfCycle(seed, cycle + 1);
        return from + (to - from) * (1 - std::cos(PI * phase)) / 2;
    }
    case LFO_CHAOS: return 0;
    default: return std::sin(2 * PI * phase);
    }
}

}  // namespace subsynth
