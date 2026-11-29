// The per-voice LFO: phase, offset, fade-in, its mode (lfo.h LfoMode) and the chaos point, one control block at a time.
#include <algorithm>
#include <cmath>

#include "audio/synth/lfo.h"
#include "audio/synth/random.h"
#include "audio/synth/safe_number.h"

namespace subsynth {

namespace {
constexpr double MOST_CYCLES_PER_BLOCK = 1;        // faster is past any LFO rate; keeps the steps bounded
constexpr double ATTRACTOR_TIME_PER_CYCLE = 1;     // Lorenz time per LFO cycle: about one and a half swirls
constexpr double LORENZ_HALF_WIDTH = 20;           // x reaches about ±20 on the attractor
constexpr double LORENZ_RUNAWAY = 1000;            // past this the point is reset (it never should get there)
constexpr double LONGEST_FADE_SECONDS = 3600;
constexpr double LATEST_LOOP_POINT = 1 - 1e-9;   // (a loop point at 1 would leave loop point's loop no length)

// a starting point on the Lorenz attractor's lobes, from the seed (off the z axis, which it could never leave)
void seedLorenzPoint(uint64_t seed, double& x, double& y, double& z) {
    uint64_t state = seed;
    x = unitRandom(state) * 20 - 10, y = unitRandom(state) * 20 - 10, z = 15 + unitRandom(state) * 20;
    if (std::fabs(x) < 0.1) x = 0.1;
}
}  // namespace

// sets every setting (fail-safe: nonsense becomes a default) and the phase where it starts
void LfoState::start(int shapeToPlay, double offset, double fadeIn, int modeToRun, uint64_t randomSeed,
                     double startPhase, int64_t startCycle, double loopAt, const LineShape* drawing) {
    shape = shapeToPlay >= 0 && shapeToPlay < LFO_SHAPES ? shapeToPlay : LFO_SINE;
    phaseOffset = finiteInRange(offset, 0, 1, 0);
    fadeInSeconds = finiteInRange(fadeIn, 0, LONGEST_FADE_SECONDS, 0);
    mode = modeToRun >= 0 && modeToRun < LFO_MODES ? modeToRun : LFO_MODE_REPEAT;
    loopPoint = finiteInRange(loopAt, 0, LATEST_LOOP_POINT, 0.5), drawn = drawing;
    released = false, finished = false, seed = randomSeed;
    phase = std::isfinite(startPhase) ? startPhase - std::floor(startPhase) : 0, cycle = startCycle;
    secondsSinceStart = 0, cyclesTravelled = 0, shapeValue = 0, value = 0;
    seedLorenzPoint(seed, chaosX, chaosY, chaosZ);
}

// new settings while it runs (a knob turned while the note sounds): its phase, cycle, chaos point and clock kept
void LfoState::reshape(int shapeToPlay, double offset, double fadeIn, int modeToRun, double loopAt,
                       const LineShape* drawing) {
    shape = shapeToPlay >= 0 && shapeToPlay < LFO_SHAPES ? shapeToPlay : LFO_SINE;
    phaseOffset = finiteInRange(offset, 0, 1, 0);
    fadeInSeconds = finiteInRange(fadeIn, 0, LONGEST_FADE_SECONDS, 0);
    mode = modeToRun >= 0 && modeToRun < LFO_MODES ? modeToRun : LFO_MODE_REPEAT;
    loopPoint = finiteInRange(loopAt, 0, LATEST_LOOP_POINT, 0.5), drawn = drawing;
}

// this block's value, then the phase (or chaos point) stepped on
double LfoState::advance(double cyclesThisBlock, double secondsThisBlock) {
    const double cycles = finiteInRange(cyclesThisBlock, 0, MOST_CYCLES_PER_BLOCK, 0);
    const double fade = fadeInSeconds > 0 ? std::min(1.0, secondsSinceStart / fadeInSeconds) : 1.0;
    secondsSinceStart += finiteInRange(secondsThisBlock, 0, LONGEST_FADE_SECONDS, 0);
    if (!finished) {
        if (shape == LFO_CHAOS) {
            shapeValue = std::clamp(chaosX / LORENZ_HALF_WIDTH, -1.0, 1.0);
            stepLorenzAttractor(chaosX, chaosY, chaosZ, cycles * ATTRACTOR_TIME_PER_CYCLE);
            if (!(std::fabs(chaosX) + std::fabs(chaosY) + std::fabs(chaosZ) < LORENZ_RUNAWAY))
                seedLorenzPoint(seed, chaosX, chaosY, chaosZ);
        } else {
            const double shifted = phase + phaseOffset, wholeCycles = std::floor(shifted);
            shapeValue = shape == LFO_DRAWN && drawn
                             ? lineShapeValue(*drawn, shifted - wholeCycles)
                             : lfoShapeValue(shape, shifted - wholeCycles, seed, cycle + (int64_t)wholeCycles);
        }
        stepPhase(cycles);
    }
    value = shapeValue * fade;
    return value;
}

// repeat and one shot: on and wrapped (one shot over after a cycle); sustain stops at the loop point while held;
// loop point wraps into loopPoint…1; loop hold into 0…loopPoint while held. Released, these end at the cycle's end.
void LfoState::stepPhase(double cycles) {
    cyclesTravelled += cycles;
    if (mode == LFO_MODE_REPEAT || mode == LFO_MODE_ONE_SHOT) {
        phase += cycles;
        if (phase >= 1) cycle += (int64_t)phase, phase -= std::floor(phase);
        finished = mode == LFO_MODE_ONE_SHOT && cyclesTravelled >= 1;
        return;
    }
    if (mode == LFO_MODE_SUSTAIN && !released && phase <= loopPoint && phase + cycles >= loopPoint) {
        phase = loopPoint;  // (held there until release())
        return;
    }
    phase += cycles;  // (under 2: phase < 1 and cycles <= 1)
    if (mode == LFO_MODE_LOOP_HOLD && !released && phase >= loopPoint) {
        cycle++, phase = loopPoint > 0 ? std::fmod(phase, loopPoint) : 0;
    } else if (phase >= 1) {
        if (mode == LFO_MODE_LOOP_POINT) cycle++, phase = loopPoint + std::fmod(phase - 1, 1 - loopPoint);
        else if (released) finished = true;
        else cycle++, phase -= 1;  // (sustain started past its point: round to it in the next cycle)
    }
}

}  // namespace subsynth
