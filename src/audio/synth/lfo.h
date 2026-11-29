// The built-in synth's LFO: its shapes as plain functions of the phase (lfoShapeValue) and the per-voice state
// that runs one (LfoState): rate, phase offset, fade-in, its mode (repeat, one shot, sustain, loop point, loop
// hold: the ideas of Vital's LFO sync types and Serum's envelope mode with a loop-back point), the Drawn shape
// (lfo_line_shape.h), and the Lorenz chaos that needs a state. Shapes Sine…Random are synth_voice.cpp's lfoWave
// bit for bit.
#pragma once
#include <cstdint>

#include "audio/synth/lfo_line_shape.h"

namespace subsynth {

enum LfoShape : int {
    LFO_SINE, LFO_TRIANGLE, LFO_SAW, LFO_SQUARE, LFO_RANDOM, LFO_RAMP_DOWN, LFO_SMOOTH_RANDOM, LFO_CHAOS, LFO_DRAWN,
    LFO_SHAPES
};

// how a cycle repeats. Repeat: forever. One shot: its first cycle, then its last value held. Sustain: on to the
// loop point and held there while the key is; after release() on to the cycle's end, then held. Loop point: the
// first cycle, then loopPoint…1 again and again. Loop hold: 0…loopPoint again and again while the key is held;
// after release() on to the end, then held. (The loop point is on the LFO's own phase, before its offset.)
enum LfoMode : int { LFO_MODE_REPEAT, LFO_MODE_ONE_SHOT, LFO_MODE_SUSTAIN, LFO_MODE_LOOP_POINT, LFO_MODE_LOOP_HOLD, LFO_MODES };

// the shape's name as shown ("Sine"… "Drawn"; out of range: "Sine")
const char* lfoShapeName(int shape);
// the mode's name as shown ("Repeat"… "Loop hold"; out of range: "Repeat")
const char* lfoModeName(int mode);
// the shape's value (-1…1) at phase 0…1 of the given cycle; random shapes follow from seed and cycle. LFO_CHAOS
// has no phase (LfoState runs it) and gives 0; LFO_DRAWN here is the default drawing (a triangle: LfoState plays
// the drawing given); a shape out of range is a sine, a non-finite phase 0
double lfoShapeValue(int shape, double phase, uint64_t seed, int64_t cycle);
// moves a Lorenz attractor's point on by attractorTime (its own time units), in small steps whatever the length
void stepLorenzAttractor(double& x, double& y, double& z, double attractorTime);

struct LfoState {
    double value = 0;  // the last advance()'s value

    // sets it going: shape, phase offset (0…1 added to the phase), fade-in (s), mode (LfoMode; a bool: one shot or
    // not), the seed of its randomness and chaos, where its phase starts (startPhase into startCycle), the modes'
    // loop point (0…1) and, for LFO_DRAWN, the drawing (not copied: it must outlive this LfoState's use; none:
    // the default triangle). Chaos has no phase: of the modes only the ends (held values) reach it.
    void start(int shape, double phaseOffset, double fadeInSeconds, int mode, uint64_t seed, double startPhase,
               int64_t startCycle, double loopPoint = 0.5, const LineShape* drawn = nullptr);
    // the key let go: sustain and loop hold play on to the cycle's end (the other modes are unchanged)
    void release() { released = true; }
    // this control block's value (-1…1) at the phase now, then the phase stepped on by cyclesThisBlock and the
    // fade-in's clock by secondsThisBlock (the voice's order: value first, then the step)
    // new settings while it runs: its phase, cycle and clock kept (a knob turned while the note sounds)
    void reshape(int shape, double phaseOffset, double fadeInSeconds, int mode, double loopPoint, const LineShape* drawn);
    double advance(double cyclesThisBlock, double secondsThisBlock);

private:
    int shape = LFO_SINE;
    int mode = LFO_MODE_REPEAT;
    double phaseOffset = 0, fadeInSeconds = 0, phase = 0, secondsSinceStart = 0, cyclesTravelled = 0, shapeValue = 0;
    double loopPoint = 0.5;
    bool released = false, finished = false;  // finished: the value held from now on
    const LineShape* drawn = nullptr;
    // the phase stepped on by the mode's rules
    void stepPhase(double cycles);
    uint64_t seed = 0;
    int64_t cycle = 0;
    double chaosX = 1, chaosY = 1, chaosZ = 25;
};

}  // namespace subsynth
