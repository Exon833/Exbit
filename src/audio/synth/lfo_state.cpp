// The per-voice LFO: phase, offset, fade-in, one-shot and the chaos point, one control block at a time.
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

// a starting point on the Lorenz attractor's lobes, from the seed (off the z axis, which it could never leave)
void seedLorenzPoint(uint64_t seed, double& x, double& y, double& z) {
    uint64_t state = seed;
    x = unitRandom(state) * 20 - 10, y = unitRandom(state) * 20 - 10, z = 15 + unitRandom(state) * 20;
    if (std::fabs(x) < 0.1) x = 0.1;
}
}  // namespace

// sets every setting (fail-safe: nonsense becomes a default) and the phase where it starts
void LfoState::start(int shapeToPlay, double offset, double fadeIn, bool runOnce, uint64_t randomSeed,
                     double startPhase, int64_t startCycle) {
    shape = shapeToPlay >= 0 && shapeToPlay < LFO_SHAPES ? shapeToPlay : LFO_SINE;
    phaseOffset = finiteInRange(offset, 0, 1, 0);
    fadeInSeconds = finiteInRange(fadeIn, 0, LONGEST_FADE_SECONDS, 0);
    oneShot = runOnce, oneShotOver = false, seed = randomSeed;
    phase = std::isfinite(startPhase) ? startPhase - std::floor(startPhase) : 0, cycle = startCycle;
    secondsSinceStart = 0, cyclesTravelled = 0, shapeValue = 0, value = 0;
    seedLorenzPoint(seed, chaosX, chaosY, chaosZ);
}

// this block's value, then the phase (or chaos point) stepped on
double LfoState::advance(double cyclesThisBlock, double secondsThisBlock) {
    const double cycles = finiteInRange(cyclesThisBlock, 0, MOST_CYCLES_PER_BLOCK, 0);
    const double fade = fadeInSeconds > 0 ? std::min(1.0, secondsSinceStart / fadeInSeconds) : 1.0;
    secondsSinceStart += finiteInRange(secondsThisBlock, 0, LONGEST_FADE_SECONDS, 0);
    if (!oneShotOver) {
        if (shape == LFO_CHAOS) {
            shapeValue = std::clamp(chaosX / LORENZ_HALF_WIDTH, -1.0, 1.0);
            stepLorenzAttractor(chaosX, chaosY, chaosZ, cycles * ATTRACTOR_TIME_PER_CYCLE);
            if (!(std::fabs(chaosX) + std::fabs(chaosY) + std::fabs(chaosZ) < LORENZ_RUNAWAY))
                seedLorenzPoint(seed, chaosX, chaosY, chaosZ);
        } else {
            const double shifted = phase + phaseOffset, wholeCycles = std::floor(shifted);
            shapeValue = lfoShapeValue(shape, shifted - wholeCycles, seed, cycle + (int64_t)wholeCycles);
        }
        phase += cycles;
        if (phase >= 1) cycle += (int64_t)phase, phase -= std::floor(phase);
        cyclesTravelled += cycles;
        oneShotOver = oneShot && cyclesTravelled >= 1;
    }
    value = shapeValue * fade;
    return value;
}

}  // namespace subsynth
