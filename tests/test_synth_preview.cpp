// The synth window's wave pictures (audio/synth/oscillator_cycle.h): Init's saw looks like the voice's saw, a
// wavetable's first frame like its sine, a morph and a warp change the picture, the oscillator's own table without
// one is a saw (as the voice plays it), an FM warp shows the oscillator's own cycle, a Drawn synth shows its
// drawing, and bad input gives a flat line. The envelopes' and LFOs' pictures (audio/synth/modulator_shapes.h): an
// envelope rises to 1, holds its sustain for SUSTAIN_SHARE of the picture and falls to 0, fitted whatever its times;
// an LFO's two cycles follow its shape and phase, a one shot holds its end; bad input gives a flat line.
#include <cmath>
#include <limits>
#include <vector>

#include "audio/synth/lfo.h"
#include "audio/synth/modulator_shapes.h"
#include "audio/synth/oscillator_cycle.h"
#include "audio/synth/wavetable.h"
#include "audio/synth_patch.h"
#include "check.h"

using namespace subsynth;

namespace {
constexpr double PI = 3.14159265358979323846;
constexpr int POINTS = 256;

// the largest difference from `shape(phase)` over phases [from, to]
template <class F>
double largestError(const std::vector<float>& cycle, double from, double to, F shape) {
    double worst = 0;
    for (int i = 0; i < (int)cycle.size(); i++) {
        double phase = (double)i / cycle.size();
        if (phase >= from && phase <= to) worst = std::max(worst, std::fabs(cycle[(size_t)i] - shape(phase)));
    }
    return worst;
}

bool same(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (std::fabs(a[i] - b[i]) > 1e-6) return false;
    return true;
}

bool allFinite(const std::vector<float>& cycle) {
    for (float v : cycle)
        if (!std::isfinite(v)) return false;
    return true;
}

void testInitIsASaw() {
    Patch init;
    std::vector<float> cycle = oscillatorCycle(init, 0, POINTS);
    CHECK(cycle.size() == (size_t)POINTS && allFinite(cycle));
    // (away from its jump: band-limiting rings only near it)
    double error = largestError(cycle, 0.2, 0.8, [](double p) { return 2 * p - 1; });
    printf("  Init's saw: %.3f from the naive saw\n", error);
    CHECK(error < 0.05);
}

void testWavetableFrame() {
    Patch p;
    p.v[O1_WAVE] = TABLE_WAVES + wavetable::BASIC_SHAPES;
    p.v[O1_FRAME] = 0;  // (Basic Shapes' first frame: a sine)
    std::vector<float> cycle = oscillatorCycle(p, 0, POINTS);
    double peak = 0, along = 0;
    for (int i = 0; i < POINTS; i++)
        peak = std::max(peak, (double)std::fabs(cycle[(size_t)i])), along += cycle[(size_t)i] * std::sin(2 * PI * i / POINTS);
    // (compared by shape: its level and sign as the table keeps them)
    double scale = std::copysign(peak, along);
    double error = largestError(cycle, 0, 1, [&](double ph) { return scale * std::sin(2 * PI * ph); });
    printf("  Basic Shapes' first frame: %.3f from a sine\n", error);
    CHECK(peak > 0.5 && error < 0.05);
    p.v[O1_FRAME] = 1;  // (its last: a saw) another picture
    CHECK(!same(cycle, oscillatorCycle(p, 0, POINTS)));
}

void testMorphAndWarpChangeIt() {
    Patch p;
    std::vector<float> plain = oscillatorCycle(p, 0, POINTS);
    Patch morphed = p;
    morphed.v[O1_MORPH] = wavetable::MORPH_LOW_PASS;
    morphed.v[O1_MORPH_AMOUNT] = 0.8;
    CHECK(!same(plain, oscillatorCycle(morphed, 0, POINTS)));
    Patch warped = p;
    warped.v[O1_WARP] = wavetable::WARP_QUANTIZE;
    warped.v[O1_WARP_AMOUNT] = 1;  // (the phase held in 2 steps: few distinct values)
    std::vector<float> steps = oscillatorCycle(warped, 0, POINTS);
    int changes = 0;
    for (int i = 1; i < POINTS; i++) changes += std::fabs(steps[(size_t)i] - steps[(size_t)i - 1]) > 1e-4;
    CHECK(!same(plain, steps) && changes < 8);
    // an FM warp: the oscillator's own cycle (what it modulates with is another oscillator's)
    Patch fm = p;
    fm.v[O1_WARP] = wavetable::PHASE_WARPS;
    fm.v[O1_WARP_AMOUNT] = 1;
    CHECK(same(plain, oscillatorCycle(fm, 0, POINTS)));
}

void testOwnTableWithoutOneIsASaw() {
    Patch p;
    p.v[O2_WAVE] = customWave();
    CHECK(same(oscillatorCycle(p, 1, POINTS), oscillatorCycle(Patch(), 0, POINTS)));
}

void testDrawnShowsTheDrawing() {
    Patch p = drawnPatch();  // (a sine to start drawing over)
    std::vector<float> cycle = oscillatorCycle(p, 0, POINTS);
    double error = largestError(cycle, 0, 1, [](double ph) { return std::sin(2 * PI * ph); });
    CHECK(error < 0.05);
}

void testFailSafes() {
    Patch p;
    CHECK(oscillatorCycle(p, -1, POINTS) == std::vector<float>(POINTS, 0.0f));
    CHECK(oscillatorCycle(p, OSCILLATORS, POINTS) == std::vector<float>(POINTS, 0.0f));
    CHECK(oscillatorCycle(p, 0, 0).size() == 2);  // (at least two points)
    p.v[O1_FRAME] = std::numeric_limits<double>::quiet_NaN();
    p.v[O1_WARP_AMOUNT] = std::numeric_limits<double>::infinity();
    p.v[O1_WAVE] = TABLE_WAVES + wavetable::VOWELS;
    p.v[O1_WARP] = wavetable::WARP_BEND;
    CHECK(allFinite(oscillatorCycle(p, 0, POINTS)));
}
void setEnvelope(Patch& p, int e, double delay, double attack, double hold, double decay, double sustain, double release) {
    const EnvParams& ep = ENV[e];
    p.v[ep.delay] = delay, p.v[ep.attack] = attack, p.v[ep.hold] = hold, p.v[ep.decay] = decay;
    p.v[ep.sustain] = sustain, p.v[ep.release] = release, p.v[ep.attackCurve] = 0;
}

void testEnvelopeShape() {
    Patch p;
    setEnvelope(p, 1, 0, 0.1, 0, 0.3, 0.5, 0.4);
    std::vector<float> env = envelopeShape(p, 1, POINTS);
    CHECK(env.size() == (size_t)POINTS && allFinite(env));
    double peak = 0;
    bool inRange = true;
    for (float v : env) peak = std::max(peak, (double)v), inRange = inRange && v >= 0 && v <= 1.0001f;
    CHECK(inRange);
    printf("  Env 2: starts %.3f, peak %.3f, ends %.4f\n", env.front(), peak, env.back());
    CHECK(env.front() == 0 && peak > 0.99 && env.back() < 0.02);
    // (0.8 s of times, the sustain SUSTAIN_SHARE of the whole: 1 s in all, held from 0.4 s to 0.6 s)
    size_t held = (size_t)(0.58 * POINTS);
    printf("  Env 2 held at %.3f (sustain 0.5)\n", env[held]);
    CHECK(std::fabs(env[held] - 0.5) < 0.03);
    // a ten-second attack still reaches its top within the picture
    setEnvelope(p, 2, 0, 10, 0, 0.1, 0.2, 0.1);
    env = envelopeShape(p, 2, POINTS);
    peak = 0;
    for (float v : env) peak = std::max(peak, (double)v);
    CHECK(peak > 0.99 && env.back() < 0.02);
    // all times zero: still a picture (the sustain, then nothing)
    setEnvelope(p, 3, 0, 0, 0, 0, 0.7, 0);
    env = envelopeShape(p, 3, POINTS);
    CHECK(allFinite(env) && env[POINTS / 2] > 0.6);
}

void testLfoShape() {
    Patch p;
    const LfoParams& lp = LFO_PARAMS[0];
    p.v[lp.shape] = LFO_SINE, p.v[lp.phase] = 0, p.v[lp.mode] = LFO_MODE_REPEAT;
    std::vector<float> lfo = lfoShape(p, 0, POINTS);
    CHECK(lfo.size() == (size_t)POINTS && allFinite(lfo));
    double error = 0;  // (two cycles: point i at phase 2i/POINTS, as the voice's LFO plays it)
    for (int i = 0; i < POINTS; i++)
        error = std::max(error, std::fabs(lfo[(size_t)i] - lfoShapeValue(LFO_SINE, 2.0 * i / POINTS, 0, 0)));
    CHECK(error < 1e-4);
    // a one shot: its first cycle, then its end held
    p.v[lp.shape] = LFO_SAW, p.v[lp.mode] = LFO_MODE_ONE_SHOT;
    lfo = lfoShape(p, 0, POINTS);
    CHECK(std::fabs(lfo[POINTS * 3 / 4] - lfo[POINTS - 1]) < 1e-6 && std::fabs(lfo[POINTS / 4] - lfo[POINTS / 8]) > 0.1);
    // a fade-in of one cycle's time (2 Hz, 0.5 s): the first cycle grows, the second at full depth
    p.v[lp.shape] = LFO_SINE, p.v[lp.mode] = LFO_MODE_REPEAT, p.v[lp.sync] = 0, p.v[lp.rate] = 2, p.v[lp.fade] = 0.5;
    lfo = lfoShape(p, 0, POINTS);
    double early = 0, late = 0;
    for (int i = 0; i < POINTS / 8; i++) early = std::max(early, (double)std::fabs(lfo[(size_t)i]));
    for (int i = POINTS / 2; i < POINTS; i++) late = std::max(late, (double)std::fabs(lfo[(size_t)i]));
    printf("  a fading LFO: %.2f in its first eighth, %.2f in its second cycle\n", early, late);
    CHECK(early < 0.3 && late > 0.95);
    // synced (a beat a cycle): the same fade over a beat's time, at 120 BPM (0.5 s) as at 60 BPM (1 s)
    p.v[lp.sync] = 4;
    CHECK(SYNC_BEATS[4] > 0);
    p.v[lp.fade] = 0.5 * SYNC_BEATS[4];
    std::vector<float> at120 = lfoShape(p, 0, POINTS, 0.5);
    p.v[lp.fade] = 1.0 * SYNC_BEATS[4];
    CHECK(same(at120, lfoShape(p, 0, POINTS, 1.0)));
    p.v[lp.sync] = 0, p.v[lp.fade] = 0;
    // a drawn shape (none drawn: the default triangle) and chaos: finite
    p.v[lp.mode] = LFO_MODE_REPEAT;
    for (int shape : {(int)LFO_DRAWN, (int)LFO_CHAOS, (int)LFO_RANDOM}) {
        p.v[lp.shape] = shape;
        CHECK(allFinite(lfoShape(p, 0, POINTS)));
    }
}

void testShapeFailSafes() {
    Patch p;
    CHECK(envelopeShape(p, -1, POINTS) == std::vector<float>(POINTS, 0.0f));
    CHECK(envelopeShape(p, ENVELOPES, POINTS) == std::vector<float>(POINTS, 0.0f));
    CHECK(lfoShape(p, LFOS, POINTS) == std::vector<float>(POINTS, 0.0f));
    CHECK(lfoShape(p, 0, 0).size() == 2 && envelopeShape(p, 0, 1).size() == 2);
    p.v[ENV[0].attack] = std::numeric_limits<double>::quiet_NaN();
    p.v[ENV[0].release] = std::numeric_limits<double>::infinity();
    p.v[LFO_PARAMS[0].phase] = std::numeric_limits<double>::quiet_NaN();
    CHECK(allFinite(envelopeShape(p, 0, POINTS)) && allFinite(lfoShape(p, 0, POINTS)));
}
}  // namespace

int main() {
    testInitIsASaw();
    testWavetableFrame();
    testMorphAndWarpChangeIt();
    testOwnTableWithoutOneIsASaw();
    testDrawnShowsTheDrawing();
    testFailSafes();
    testEnvelopeShape();
    testLfoShape();
    testShapeFailSafes();
    TEST_MAIN_END();
}
