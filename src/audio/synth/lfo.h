// The built-in synth's LFO: its shapes as plain functions of the phase (lfoShapeValue) and the per-voice state
// that runs one (LfoState): rate, phase offset, fade-in, one-shot, and the Lorenz chaos that needs a state.
// Shapes Sine…Random are synth_voice.cpp's lfoWave bit for bit.
#pragma once
#include <cstdint>

namespace subsynth {

enum LfoShape : int {
    LFO_SINE, LFO_TRIANGLE, LFO_SAW, LFO_SQUARE, LFO_RANDOM, LFO_RAMP_DOWN, LFO_SMOOTH_RANDOM, LFO_CHAOS, LFO_SHAPES
};

// the shape's name as shown ("Sine"… "Chaos"; out of range: "Sine")
const char* lfoShapeName(int shape);
// the shape's value (-1…1) at phase 0…1 of the given cycle; random shapes follow from seed and cycle. LFO_CHAOS
// has no phase (LfoState runs it) and gives 0; a shape out of range is a sine, a non-finite phase 0
double lfoShapeValue(int shape, double phase, uint64_t seed, int64_t cycle);
// moves a Lorenz attractor's point on by attractorTime (its own time units), in small steps whatever the length
void stepLorenzAttractor(double& x, double& y, double& z, double attractorTime);

struct LfoState {
    double value = 0;  // the last advance()'s value

    // sets it going: shape, phase offset (0…1 added to the phase), fade-in (s), one-shot (stops after its first
    // cycle), the seed of its randomness and chaos, and where its phase starts (startPhase into startCycle)
    void start(int shape, double phaseOffset, double fadeInSeconds, bool oneShot, uint64_t seed, double startPhase,
               int64_t startCycle);
    // this control block's value (-1…1) at the phase now, then the phase stepped on by cyclesThisBlock and the
    // fade-in's clock by secondsThisBlock (the voice's order: value first, then the step)
    double advance(double cyclesThisBlock, double secondsThisBlock);

private:
    int shape = LFO_SINE;
    double phaseOffset = 0, fadeInSeconds = 0, phase = 0, secondsSinceStart = 0, cyclesTravelled = 0, shapeValue = 0;
    bool oneShot = false, oneShotOver = false;
    uint64_t seed = 0;
    int64_t cycle = 0;
    double chaosX = 1, chaosY = 1, chaosZ = 25;
};

}  // namespace subsynth
