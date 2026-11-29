// The built-in synth's modulators (audio/synth/envelope.h, lfo.h, random.h): bit for bit today's Env, lfoWave and
// mix64/unit where their new settings are off, every LFO shape in -1…1, smooth random continuous, the fade-in
// ramp, one-shot holding, the Lorenz chaos bounded at any rate, and the same seed giving the same values; the drawn
// shapes (lfo_line_shape.h: values, curves, smooth, sanitizing, JSON) and the sync modes (sustain, loop point, loop hold).
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "audio/synth/envelope.h"
#include "audio/synth/lfo.h"
#include "audio/synth/lfo_line_shape.h"
#include "audio/synth/random.h"
#include "check.h"

using namespace subsynth;

namespace {

constexpr double PI = 3.14159265358979323846;
constexpr double ENV_SHAPE = 5.0;
constexpr int CONTROL_FRAMES = 16;

// today's synth_voice.cpp mix64(), copied as the reference
uint64_t referenceMix64(uint64_t x) {
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return x;
}
// today's synth_voice.cpp unit(), copied as the reference
double referenceUnit(uint64_t& state) {
    state = referenceMix64(state + 0x9e3779b97f4a7c15ULL);
    return (double)(state >> 11) * (1.0 / 9007199254740992.0);
}

// today's synth_voice.cpp Env, copied as the reference
struct ReferenceEnv {
    double a, d, s, r;
    int stage = 0;
    double level = 0, x = 1, from = 0, dc = 0, rc = 0;
    int64_t t = 0;
    void start(double attackS, double decayS, double sustain, double releaseS, int sr) {
        a = std::max(1.0, attackS * sr), d = std::max(1.0, decayS * sr), s = sustain, r = std::max(1.0, releaseS * sr);
        dc = std::exp(-ENV_SHAPE / d), rc = std::exp(-ENV_SHAPE / r);
    }
    void letGo() {
        if (stage >= 2) return;
        stage = 2, from = level, x = 1, t = 0;
    }
    double next() {
        switch (stage) {
        case 0:
            level += 1.0 / a;
            if (level >= 1) level = 1, stage = 1;
            break;
        case 1: level = s + (level - s) * dc; break;
        case 2: {
            const double q = std::exp(-ENV_SHAPE);
            x *= rc;
            level = from * std::max(0.0, (x - q) / (1 - q));
            if (++t >= (int64_t)r) level = 0, stage = 3;
            break;
        }
        default: level = 0;
        }
        return level;
    }
};

// today's synth_voice.cpp lfoWave(), copied as the reference
double referenceLfoWave(int shape, double p, uint64_t seed, int64_t cycle) {
    switch (shape) {
    case 0: return std::sin(2 * PI * p);
    case 1: return p < 0.5 ? 4 * p - 1 : 3 - 4 * p;
    case 2: return 2 * p - 1;
    case 3: return p < 0.5 ? 1 : -1;
    default: {
        uint64_t s = seed ^ ((uint64_t)cycle * 0x632be59bd9b4e019ULL);
        return referenceUnit(s) * 2 - 1;
    }
    }
}

// mix64 and unitRandom give exactly today's numbers
void testRandomBitIdentical() {
    uint64_t referenceState = 12345, newState = 12345;
    bool allSame = true;
    for (int i = 0; i < 100000; i++) {
        allSame &= referenceUnit(referenceState) == unitRandom(newState);
        allSame &= referenceMix64((uint64_t)i * 977) == mix64((uint64_t)i * 977);
    }
    CHECK(allSame);
    CHECK(referenceState == newState);
}

// with no delay, no hold, a linear attack and decay curve 5, Envelope is today's Env sample for sample
void testEnvelopeBitIdentical() {
    struct Setting { double attack, decay, sustain, release; int sampleRate; int64_t letGoFrame; };
    const std::vector<Setting> settings = {
        {0.01, 0.2, 0.6, 0.3, 48000, 20000},  {0.0, 0.0, 1.0, 0.0, 48000, 10},     // let go at sustain; instant
        {0.5, 0.1, 0.3, 1.0, 44100, 5000},    {0.003, 2.0, 0.0, 0.05, 96000, 30000},  // during attack; decay
        {1.2, 0.7, 0.25, 2.5, 22050, 60000},  {0.02, 0.02, 0.8, 0.01, 192000, 1},   // sustain; at once
    };
    for (const Setting& setting : settings) {
        ReferenceEnv reference;
        Envelope envelope;
        reference.start(setting.attack, setting.decay, setting.sustain, setting.release, setting.sampleRate);
        envelope.start(0, setting.attack, 0, setting.decay, setting.sustain, setting.release, 0, 5, setting.sampleRate);
        bool allSame = true, bothDone = false;
        for (int64_t frame = 0; frame < 2000000 && !bothDone; frame++) {
            if (frame == setting.letGoFrame) reference.letGo(), envelope.letGo();
            allSame &= reference.next() == envelope.next();
            bothDone = reference.stage == 3 && envelope.finished();
        }
        CHECK(allSame);
        CHECK(bothDone);
        CHECK(envelope.level == 0);
    }
}

// delay holds at 0, hold holds at 1, the attack curve bows the right way and release ends at exactly 0 on time
void testEnvelopeDelayHoldAndCurves() {
    const int sampleRate = 1000;
    Envelope envelope;
    envelope.start(0.1, 0.1, 0.05, 0.1, 0.5, 0.2, 0, 5, sampleRate);
    for (int frame = 0; frame < 100; frame++) CHECK(envelope.next() == 0);
    CHECK(envelope.stage == ENVELOPE_ATTACK);
    int attackFrames = 0;
    while (envelope.stage == ENVELOPE_ATTACK && attackFrames < 1000) envelope.next(), attackFrames++;
    CHECK(attackFrames == 100 || attackFrames == 101);  // 100 steps of 1/100 may add up just under 1
    CHECK(envelope.level == 1);
    for (int frame = 0; frame < 50; frame++) CHECK(envelope.next() == 1);
    CHECK(envelope.next() < 1);  // decay has begun
    CHECK(envelope.stage == ENVELOPE_DECAY);
    envelope.letGo();
    int releaseFrames = 0;
    while (!envelope.finished() && releaseFrames < 10000) envelope.next(), releaseFrames++;
    CHECK(releaseFrames == 200);
    CHECK(envelope.level == 0);

    // the attack curve: halfway through, above the line when bowed up, below it when bowed down, 1 at its end
    for (double curve : {-1.0, -0.5, 0.5, 1.0}) {
        Envelope curved;
        curved.start(0, 0.1, 0, 0.1, 0.5, 0.1, curve, 5, sampleRate);
        double previous = 0, halfway = 0;
        bool rising = true;
        int frames = 0;
        while (curved.stage == ENVELOPE_ATTACK && frames < 1000) {
            double level = curved.next();
            rising &= level >= previous;
            previous = level;
            if (frames++ == 49) halfway = level;
        }
        CHECK(rising);
        CHECK(frames == 100 || frames == 101);
        CHECK(curve > 0 ? halfway > 0.55 : halfway < 0.45);
        CHECK(curved.level == 1);
    }

    // a steeper decay curve gets nearer the sustain level by the decay time
    Envelope gentle, steep;
    gentle.start(0, 0, 0, 0.1, 0, 0.1, 0, 1, sampleRate);
    steep.start(0, 0, 0, 0.1, 0, 0.1, 0, 10, sampleRate);
    for (int frame = 0; frame < 101; frame++) gentle.next(), steep.next();
    CHECK(steep.level < gentle.level);
    CHECK(gentle.level > 0.3 && steep.level < 0.001);
}

// let go during delay, attack and hold: the release starts from the level then and ends at 0
void testEnvelopeLetGoEarly() {
    const int sampleRate = 1000;
    for (int letGoFrame : {50, 150, 220}) {  // in the delay, the attack, the hold
        Envelope envelope;
        envelope.start(0.1, 0.1, 0.2, 0.1, 0.5, 0.1, 0.3, 5, sampleRate);
        for (int frame = 0; frame < letGoFrame; frame++) envelope.next();
        double levelAtLetGo = envelope.level;
        envelope.letGo();
        CHECK(envelope.stage == ENVELOPE_RELEASE);
        bool neverAbove = true;
        int frames = 0;
        while (!envelope.finished() && frames < 10000) neverAbove &= envelope.next() <= levelAtLetGo, frames++;
        CHECK(neverAbove);
        CHECK(frames == 100);
        CHECK(envelope.level == 0);
    }
}

// nonsense settings fall back to safe ones: outputs stay finite, 0…1, and the envelope still ends
void testEnvelopeFailSafe() {
    const double nan = std::nan(""), inf = INFINITY;
    Envelope envelope;
    envelope.start(nan, inf, -inf, nan, 7, inf, nan, -3, 0);
    bool sane = true;
    for (int frame = 0; frame < 1000; frame++) {
        double level = envelope.next();
        sane &= std::isfinite(level) && level >= 0 && level <= 1;
    }
    envelope.letGo();
    int frames = 0;
    while (!envelope.finished() && frames < 100000000) {
        double level = envelope.next();
        sane &= std::isfinite(level) && level >= 0 && level <= 1;
        frames++;
    }
    CHECK(sane);
    CHECK(envelope.finished());
}

// shapes 0…4 are today's lfoWave exactly; ramp down is 1 - 2p; names are as shown
void testLfoShapesBitIdentical() {
    uint64_t state = 99;
    bool allSame = true;
    for (int i = 0; i < 200000; i++) {
        int shape = i % 5;
        double phase = unitRandom(state);
        uint64_t seed = mix64(state);
        int64_t cycle = (int64_t)(unitRandom(state) * 1e6) - 500000;
        allSame &= referenceLfoWave(shape, phase, seed, cycle) == lfoShapeValue(shape, phase, seed, cycle);
    }
    CHECK(allSame);
    CHECK(lfoShapeValue(LFO_RAMP_DOWN, 0.25, 1, 0) == 0.5);
    CHECK(lfoShapeValue(LFO_RAMP_DOWN, 0.0, 1, 0) == 1.0);
    const char* expectedNames[] = {"Sine",   "Triangle",  "Saw",           "Square",
                                   "Random", "Ramp down", "Smooth random", "Chaos", "Drawn"};
    for (int shape = 0; shape < LFO_SHAPES; shape++) CHECK(std::string(lfoShapeName(shape)) == expectedNames[shape]);
    CHECK(lfoShapeName(-1) != nullptr && lfoShapeName(LFO_SHAPES) != nullptr);
}

// every shape gives a finite value in -1…1 for random phases, seeds and cycles, nonsense included
void testLfoShapesInRange() {
    uint64_t state = 7;
    bool sane = true;
    for (int i = 0; i < 400000; i++) {
        int shape = i % (LFO_SHAPES + 2) - 1;  // -1 and LFO_SHAPES are out of range on purpose
        double phase = unitRandom(state) * 4 - 2;
        if (i % 1000 == 0) phase = std::nan("");
        double value = lfoShapeValue(shape, phase, mix64(state), (int64_t)mix64(state + 1));
        sane &= std::isfinite(value) && value >= -1 && value <= 1;
    }
    CHECK(sane);
}

// smooth random starts each cycle at that cycle's Random value and meets the next cycle's start without a jump
void testSmoothRandomContinuous() {
    const uint64_t seed = 424242;
    double largestJump = 0;
    for (int64_t cycle = -50; cycle < 50; cycle++) {
        CHECK(lfoShapeValue(LFO_SMOOTH_RANDOM, 0.0, seed, cycle) == lfoShapeValue(LFO_RANDOM, 0.0, seed, cycle));
        double endOfCycle = lfoShapeValue(LFO_SMOOTH_RANDOM, 1 - 1e-9, seed, cycle);
        double startOfNext = lfoShapeValue(LFO_SMOOTH_RANDOM, 0.0, seed, cycle + 1);
        largestJump = std::max(largestJump, std::fabs(endOfCycle - startOfNext));
    }
    CHECK(largestJump < 1e-6);
}

// a stateful LFO with no offset, fade, or one-shot gives exactly what the voice computes today
void testLfoStateMatchesToday() {
    for (int shape = 0; shape < 5; shape++) {
        const uint64_t seed = mix64(shape + 1);
        const double cyclesPerBlock = 3.7 * CONTROL_FRAMES / 48000.0;
        double phase = 0.3;
        int64_t cycle = 5;
        LfoState lfo;
        lfo.start(shape, 0, 0, false, seed, phase, cycle);
        bool allSame = true;
        for (int block = 0; block < 100000; block++) {
            double expected = referenceLfoWave(shape, phase, seed, cycle);
            phase += cyclesPerBlock;
            if (phase >= 1) cycle += (int64_t)phase, phase -= std::floor(phase);
            allSame &= lfo.advance(cyclesPerBlock, CONTROL_FRAMES / 48000.0) == expected;
        }
        CHECK(allSame);
    }
}

// the phase offset shifts the wave; the fade-in ramps from 0 to 1 linearly over its time
void testLfoOffsetAndFadeIn() {
    LfoState shifted;
    shifted.start(LFO_SAW, 0.25, 0, false, 1, 0, 0);
    CHECK_NEAR(shifted.advance(0.1, 0.01), -0.5, 1e-12);  // saw at phase 0.25

    LfoState fading;
    fading.start(LFO_SQUARE, 0, 1.0, false, 1, 0, 0);  // square: 1 for the first half cycle
    CHECK(fading.advance(0.001, 0.25) == 0);
    CHECK_NEAR(fading.advance(0.001, 0.25), 0.25, 1e-12);
    CHECK_NEAR(fading.advance(0.001, 0.25), 0.5, 1e-12);
    CHECK_NEAR(fading.advance(0.001, 0.25), 0.75, 1e-12);
    CHECK_NEAR(fading.advance(0.001, 0.25), 1.0, 1e-12);
    CHECK_NEAR(fading.advance(0.001, 0.25), 1.0, 1e-12);
}

// one-shot runs its first cycle and then holds its last value
void testLfoOneShotHolds() {
    LfoState lfo;
    lfo.start(LFO_SAW, 0, 0, true, 1, 0, 0);
    double last = 0;
    for (int block = 0; block < 8; block++) last = lfo.advance(0.125, 0.01);
    CHECK(last == 0.75);  // saw at phase 0.875, the cycle's last block
    bool held = true;
    for (int block = 0; block < 1000; block++) held &= lfo.advance(0.125, 0.01) == last;
    CHECK(held);
}

// the Lorenz chaos stays finite and in -1…1 for ten minutes at the fastest rate and the slowest, and moves
void testChaosBounded() {
    const double blockSeconds = CONTROL_FRAMES / 48000.0;
    const int64_t tenMinutesOfBlocks = (int64_t)(600 / blockSeconds);
    for (double rateHertz : {30.0, 0.01, 1000.0}) {
        LfoState lfo;
        lfo.start(LFO_CHAOS, 0, 0, false, 77, 0, 0);
        bool sane = true;
        double lowest = 1, highest = -1;
        for (int64_t block = 0; block < tenMinutesOfBlocks; block++) {
            double value = lfo.advance(rateHertz * blockSeconds, blockSeconds);
            sane &= std::isfinite(value) && value >= -1 && value <= 1;
            lowest = std::min(lowest, value), highest = std::max(highest, value);
        }
        CHECK(sane);
        CHECK(highest - lowest > 0.5);  // it wanders over both lobes, not stuck
    }
    LfoState nonsense;  // non-finite or negative steps change nothing and break nothing
    nonsense.start(LFO_CHAOS, 0, 0, false, 77, 0, 0);
    CHECK(std::isfinite(nonsense.advance(std::nan(""), INFINITY)) && std::isfinite(nonsense.advance(-5, -1)));
}

// the same seed gives the same values, another seed others
void testLfoDeterministic() {
    for (int shape : {LFO_RANDOM, LFO_SMOOTH_RANDOM, LFO_CHAOS}) {
        LfoState first, second, other;
        first.start(shape, 0, 0, false, 555, 0, 0);
        second.start(shape, 0, 0, false, 555, 0, 0);
        other.start(shape, 0, 0, false, 556, 0, 0);
        bool same = true, differs = false;
        for (int block = 0; block < 50000; block++) {
            double value = first.advance(0.01, 0.001);
            same &= value == second.advance(0.01, 0.001);
            differs |= value != other.advance(0.01, 0.001);
        }
        CHECK(same);
        CHECK(differs);
    }
}


// a shape of points (x, y, curve) for the tests
LineShape shapeOf(std::vector<LinePoint> points, bool smooth = false) {
    LineShape shape;
    shape.points = std::move(points);
    shape.smooth = smooth;
    return shape;
}

// the default triangle, straight segments at and between the points, and the curves bowing each way
void testLineShapeValues() {
    const LineShape triangle = defaultLineShape();
    CHECK(triangle.points.size() == 3 && !triangle.smooth);
    CHECK(lineShapeValue(triangle, 0) == -1);
    CHECK(lineShapeValue(triangle, 0.5) == 1);
    CHECK_NEAR(lineShapeValue(triangle, 0.25), 0, 1e-12);
    CHECK_NEAR(lineShapeValue(triangle, 0.75), 0, 1e-12);
    CHECK_NEAR(lineShapeValue(triangle, 1.25), 0, 1e-12);  // (wraps)
    bool sameAsTriangle = true;
    for (int i = 0; i < 1000; i++)
        sameAsTriangle &= std::fabs(lineShapeValue(triangle, i / 1000.0) - lfoShapeValue(LFO_TRIANGLE, i / 1000.0, 0, 0)) < 1e-12;
    CHECK(sameAsTriangle);
    CHECK(lineShapeValue(triangle, std::nan("")) == -1);  // a non-finite phase: 0

    const LineShape step = shapeOf({{0, -1, 0}, {0.5, -1, 0}, {0.5, 1, 0}, {1, 1, 0}});  // a jump at 0.5
    CHECK(lineShapeValue(step, 0.49) == -1 && lineShapeValue(step, 0.5) == 1 && lineShapeValue(step, 0.9) == 1);

    for (double curve : {-1.0, -0.5, 0.5, 1.0}) {
        const LineShape bent = shapeOf({{0, -1, curve}, {1, 1, 0}});
        double previous = -2;
        bool rising = true;
        for (int i = 0; i < 1000; i++) {
            double value = lineShapeValue(bent, i / 1000.0);
            rising &= value >= previous;
            previous = value;
        }
        CHECK(rising);
        CHECK(lineShapeValue(bent, 0) == -1);
        CHECK(lineShapeValue(bent, 1 - 1e-12) > 0.999);
        CHECK(curve > 0 ? lineShapeValue(bent, 0.5) > 0.1 : lineShapeValue(bent, 0.5) < -0.1);  // bows up / down
    }
    const LineShape morePositive = shapeOf({{0, -1, 1}, {1, 1, 0}}), lessPositive = shapeOf({{0, -1, 0.3}, {1, 1, 0}});
    CHECK(lineShapeValue(morePositive, 0.3) > lineShapeValue(lessPositive, 0.3));
    CHECK_NEAR(lineShapeValue(shapeOf({{0, -1, 0}, {1, 1, 0}}), 0.3), -0.4, 1e-12);
}

// smooth: through every point, no jumps, no kinks (the slope the same either side of a point), the cycle's ends met
void testLineShapeSmooth() {
    const LineShape shape = shapeOf({{0, 0, 0}, {0.2, 0.9, 0}, {0.45, -0.3, 0}, {0.7, 0.6, 0}, {1, 0, 0}}, true);
    for (const LinePoint& point : shape.points)
        if (point.x < 1) CHECK_NEAR(lineShapeValue(shape, point.x), point.y, 1e-12);
    double largestJump = 0, previous = lineShapeValue(shape, 0);
    for (int i = 1; i <= 100000; i++) {
        double value = lineShapeValue(shape, i / 100000.0);
        largestJump = std::max(largestJump, std::fabs(value - previous));
        previous = value;
    }
    CHECK(largestJump < 1e-3);
    const double h = 1e-6;
    for (double x : {0.2, 0.45, 0.7}) {
        double slopeBefore = (lineShapeValue(shape, x) - lineShapeValue(shape, x - h)) / h;
        double slopeAfter = (lineShapeValue(shape, x + h) - lineShapeValue(shape, x)) / h;
        CHECK(std::fabs(slopeBefore - slopeAfter) < 1e-3 * std::max(1.0, std::fabs(slopeAfter)));
    }
    double slopeAtEnd = (lineShapeValue(shape, 1 - h) - lineShapeValue(shape, 1 - 2 * h)) / h;
    double slopeAtStart = (lineShapeValue(shape, h) - lineShapeValue(shape, 0)) / h;
    CHECK(std::fabs(slopeAtEnd - slopeAtStart) < 1e-3 * std::max(1.0, std::fabs(slopeAtStart)));
    // steep, overshooting shapes stay in -1…1
    uint64_t state = 3;
    bool sane = true;
    for (int trial = 0; trial < 200; trial++) {
        LineShape random;
        random.smooth = trial % 2 == 0;
        int count = 2 + (int)(unitRandom(state) * 20);
        for (int i = 0; i < count; i++)
            random.points.push_back({unitRandom(state), unitRandom(state) * 2 - 1, unitRandom(state) * 2 - 1});
        random = sanitizedLineShape(random);
        for (int i = 0; i < 500; i++) {
            double value = lineShapeValue(random, unitRandom(state) * 3 - 1);
            sane &= std::isfinite(value) && value >= -1 && value <= 1;
        }
    }
    CHECK(sane);
}

// nonsense becomes a usable shape: sorted, clamped, 2…64 points, first x 0 and last x 1, finite
void testLineShapeSanitized() {
    auto wellFormed = [](const LineShape& shape) {
        bool ok = shape.points.size() >= 2 && shape.points.size() <= (size_t)MAX_LINE_POINTS;
        ok &= !shape.points.empty() && shape.points.front().x == 0 && shape.points.back().x == 1;
        for (size_t i = 0; i < shape.points.size(); i++) {
            const LinePoint& p = shape.points[i];
            ok &= std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.curve);
            ok &= p.x >= 0 && p.x <= 1 && p.y >= -1 && p.y <= 1 && p.curve >= -1 && p.curve <= 1;
            if (i > 0) ok &= p.x >= shape.points[i - 1].x;
        }
        return ok;
    };
    const double nan = std::nan("");
    LineShape messy = sanitizedLineShape(shapeOf({{0.7, 0.5, nan}, {nan, 1, 0}, {0.2, 5, 3}, {0.4, nan, 0}, {2, -9, -4}}));
    CHECK(wellFormed(messy));
    CHECK(messy.points.size() == 3);  // the NaN x and the NaN y dropped
    CHECK(messy.points[0].y == 1 && messy.points[0].curve == 1);  // (0.2 → the first, at x 0)
    CHECK(messy.points[1].x == 0.7 && messy.points[1].curve == 0);
    CHECK(messy.points[2].y == -1 && messy.points[2].curve == -1);

    LineShape single = sanitizedLineShape(shapeOf({{0.3, 0.4, 0}}));
    CHECK(wellFormed(single) && single.points.size() == 2 && single.points[0].y == 0.4 && single.points[1].y == 0.4);
    CHECK(wellFormed(sanitizedLineShape(LineShape())));
    CHECK(sanitizedLineShape(LineShape()).points.size() == defaultLineShape().points.size());

    LineShape many;
    for (int i = 0; i < 200; i++) many.points.push_back({(199 - i) / 199.0, std::sin(i * 0.1), 0});
    LineShape fewer = sanitizedLineShape(many);
    CHECK(wellFormed(fewer) && fewer.points.size() == (size_t)MAX_LINE_POINTS);

    LineShape fine = sanitizedLineShape(defaultLineShape());
    CHECK(fine.points.size() == 3 && fine.points[1].x == 0.5 && fine.points[1].y == 1);
}

// to JSON and back: the same shape; a damaged one gives the default
void testLineShapeJson() {
    const LineShape shape = shapeOf({{0, -0.25, 0.5}, {0.125, 1, -0.75}, {0.6, 0.3, 0}, {1, -1, 0}}, true);
    std::string error;
    LineShape back = lineShapeFromJson(Json::parse(lineShapeToJson(shape).dump(2), &error));
    CHECK(error.empty());
    CHECK(back.smooth && back.points.size() == shape.points.size());
    for (size_t i = 0; i < back.points.size() && i < shape.points.size(); i++) {
        CHECK_NEAR(back.points[i].x, shape.points[i].x, 1e-9);
        CHECK_NEAR(back.points[i].y, shape.points[i].y, 1e-9);
        CHECK_NEAR(back.points[i].curve, shape.points[i].curve, 1e-9);
    }
    const size_t defaultSize = defaultLineShape().points.size();
    for (const char* damaged : {"null", "\"triangle\"", "{\"points\": 3}", "{\"points\": []}",
                                "{\"points\": [\"a\", \"b\"]}", "[1, 2, 3]"}) {
        LineShape fallback = lineShapeFromJson(Json::parse(damaged));
        CHECK(fallback.points.size() == defaultSize && fallback.points[1].y == 1);
    }
}

// the Drawn shape plays the shape given (the default triangle without one), phase offset included
void testLfoPlaysDrawnShape() {
    const LineShape shape = shapeOf({{0, 0, 0}, {0.25, 1, 0.5}, {0.5, -0.5, 0}, {1, 0, 0}}, true);
    LfoState drawn, fallback;
    drawn.start(LFO_DRAWN, 0.1, 0, LFO_MODE_REPEAT, 1, 0, 0, 0.5, &shape);
    fallback.start(LFO_DRAWN, 0, 0, LFO_MODE_REPEAT, 1, 0, 0);
    bool same = true, triangle = true;
    for (int block = 0; block < 1000; block++) {
        double phase = std::fmod(block * 0.013, 1.0);
        same &= std::fabs(drawn.advance(0.013, 0.001) - lineShapeValue(shape, phase + 0.1)) < 1e-9;
        triangle &= std::fabs(fallback.advance(0.013, 0.001) - lfoShapeValue(LFO_TRIANGLE, phase, 0, 0)) < 1e-9;
    }
    CHECK(same);
    CHECK(triangle);
}

// the modes' names; repeat ignores release() and the loop point (bit for bit today's); one shot as an int
void testLfoModesRepeatAndOneShot() {
    const char* expected[] = {"Repeat", "One shot", "Sustain", "Loop point", "Loop hold"};
    for (int mode = 0; mode < LFO_MODES; mode++) CHECK(std::string(lfoModeName(mode)) == expected[mode]);
    CHECK(std::string(lfoModeName(-1)) == "Repeat" && std::string(lfoModeName(LFO_MODES)) == "Repeat");
    for (int shape = 0; shape < LFO_DRAWN; shape++) {
        LfoState today, released;
        today.start(shape, 0.2, 0.01, false, 9, 0.4, 3);
        released.start(shape, 0.2, 0.01, LFO_MODE_REPEAT, 9, 0.4, 3, 0.8);
        bool allSame = true;
        for (int block = 0; block < 20000; block++) {
            if (block == 500) released.release();
            allSame &= today.advance(0.0123, 0.0003) == released.advance(0.0123, 0.0003);
        }
        CHECK(allSame);
    }
    LfoState asBool, asMode;
    asBool.start(LFO_SINE, 0.1, 0, true, 1, 0.2, 0);
    asMode.start(LFO_SINE, 0.1, 0, LFO_MODE_ONE_SHOT, 1, 0.2, 0, 0.3);
    bool allSame = true;
    for (int block = 0; block < 500; block++) allSame &= asBool.advance(0.01, 0.001) == asMode.advance(0.01, 0.001);
    CHECK(allSame);
    LfoState unknown;  // a mode out of range: repeat
    unknown.start(LFO_SAW, 0, 0, 99, 1, 0, 0, std::nan(""));
    double last = 0;
    for (int block = 0; block < 12; block++) last = unknown.advance(0.125, 0.01);
    CHECK(last == -0.25);  // saw at phase 0.375 of the second cycle: still running
}

// the values of n blocks of 1/8 cycle each
std::vector<double> eighths(LfoState& lfo, int blocks) {
    std::vector<double> values;
    for (int block = 0; block < blocks; block++) values.push_back(lfo.advance(0.125, 0.01));
    return values;
}

// sustain: to the point, held there while the key is; after release() on to the cycle's end, then held
void testLfoSustain() {
    LfoState lfo;
    lfo.start(LFO_SAW, 0, 0, LFO_MODE_SUSTAIN, 1, 0, 0, 0.5);
    CHECK(eighths(lfo, 5) == std::vector<double>({-1, -0.75, -0.5, -0.25, 0}));
    bool held = true;
    for (double value : eighths(lfo, 1000)) held &= value == 0;
    CHECK(held);
    lfo.release();
    CHECK(eighths(lfo, 4) == std::vector<double>({0, 0.25, 0.5, 0.75}));
    held = true;
    for (double value : eighths(lfo, 1000)) held &= value == 0.75;
    CHECK(held);
    // let go before the point: it runs on through it to the end
    LfoState early;
    early.start(LFO_SAW, 0, 0, LFO_MODE_SUSTAIN, 1, 0, 0, 0.5);
    eighths(early, 2);
    early.release();
    CHECK(eighths(early, 8) == std::vector<double>({-0.5, -0.25, 0, 0.25, 0.5, 0.75, 0.75, 0.75}));
}

// loop point: the first cycle whole, then loopPoint…1 again and again
void testLfoLoopPoint() {
    LfoState lfo;
    lfo.start(LFO_SAW, 0, 0, LFO_MODE_LOOP_POINT, 1, 0, 0, 0.5);
    CHECK(eighths(lfo, 8) == std::vector<double>({-1, -0.75, -0.5, -0.25, 0, 0.25, 0.5, 0.75}));
    CHECK(eighths(lfo, 8) == std::vector<double>({0, 0.25, 0.5, 0.75, 0, 0.25, 0.5, 0.75}));
    lfo.release();  // (release changes nothing)
    CHECK(eighths(lfo, 4) == std::vector<double>({0, 0.25, 0.5, 0.75}));
    LfoState atEnd;  // a loop point at the very end: holds near the end, finite
    atEnd.start(LFO_SAW, 0, 0, LFO_MODE_LOOP_POINT, 1, 0, 0, 1.0);
    bool sane = true;
    for (double value : eighths(atEnd, 1000)) sane &= std::isfinite(value) && value >= -1 && value <= 1;
    CHECK(sane);
}

// loop hold: 0…loopPoint again and again while the key is held; after release() on to the end, then held
void testLfoLoopHold() {
    LfoState lfo;
    lfo.start(LFO_SAW, 0, 0, LFO_MODE_LOOP_HOLD, 1, 0, 0, 0.5);
    CHECK(eighths(lfo, 8) == std::vector<double>({-1, -0.75, -0.5, -0.25, -1, -0.75, -0.5, -0.25}));
    eighths(lfo, 1);  // (-1: phase 0.125 next)
    lfo.release();
    CHECK(eighths(lfo, 7) == std::vector<double>({-0.75, -0.5, -0.25, 0, 0.25, 0.5, 0.75}));
    bool held = true;
    for (double value : eighths(lfo, 1000)) held &= value == 0.75;
    CHECK(held);
    LfoState none;  // a loop point at 0: holds the start while held
    none.start(LFO_SAW, 0, 0, LFO_MODE_LOOP_HOLD, 1, 0, 0, 0);
    held = true;
    for (double value : eighths(none, 100)) held &= value == -1;
    CHECK(held);
}

}  // namespace

// settings changed while it runs (a knob turned as the note sounds): the envelope's level carries on from where it
// is, at the new rate; the LFO's phase carries on in its new shape
void testChangedWhileRunning() {
    Envelope a, b;
    a.start(0, 0.01, 0, 1.0, 0.2, 0.3, 0, 5, 48000);
    for (int i = 0; i < 2000; i++) a.next();  // (into the decay)
    double before = a.level;
    a.retime(0, 0.01, 0, 0.05, 0.2, 0.3, 0, 5, 48000);  // (a much faster decay from here)
    double next = a.next();
    CHECK(std::fabs(next - before) < 0.01);  // (no jump)
    for (int i = 0; i < 9600; i++) a.next();
    CHECK(std::fabs(a.level - 0.2) < 0.01);  // (reached the sustain at the new speed)
    b.start(0, 0.01, 0, 1.0, 0.2, 0.3, 0, 5, 48000);
    for (int i = 0; i < 11600; i++) b.next();
    CHECK(b.level > 0.25);  // (the old speed: not there yet)
    // a release under way keeps its length: exactly 0 at its time
    Envelope r;
    r.start(0, 0.001, 0, 0.1, 1, 0.1, 0, 5, 48000);
    for (int i = 0; i < 1000; i++) r.next();
    r.letGo();
    for (int i = 0; i < 100; i++) r.next();
    r.retime(0, 0.001, 0, 0.1, 1, 5.0, 0, 5, 48000);
    int frames = 100;
    while (!r.finished() && frames < 100000) r.next(), frames++;
    CHECK(frames == 4800);
    // the LFO: a sine made a square mid-cycle keeps its phase
    LfoState l;
    l.start(LFO_SINE, 0, 0, LFO_MODE_REPEAT, 1, 0, 0);
    for (int i = 0; i < 10; i++) l.advance(0.01, 0.001);  // (phase 0.1)
    l.reshape(LFO_SQUARE, 0, 0, LFO_MODE_REPEAT, 0.5, nullptr);
    CHECK(l.advance(0.01, 0.001) == 1);  // (a square's first half: phase 0.1 kept)
    for (int i = 0; i < 45; i++) l.advance(0.01, 0.001);
    CHECK(l.advance(0.01, 0.001) == -1);  // (past the half: its second)
}

int main() {
    testChangedWhileRunning();
    testRandomBitIdentical();
    testEnvelopeBitIdentical();
    testEnvelopeDelayHoldAndCurves();
    testEnvelopeLetGoEarly();
    testEnvelopeFailSafe();
    testLfoShapesBitIdentical();
    testLfoShapesInRange();
    testSmoothRandomContinuous();
    testLfoStateMatchesToday();
    testLfoOffsetAndFadeIn();
    testLfoOneShotHolds();
    testChaosBounded();
    testLfoDeterministic();
    testLineShapeValues();
    testLineShapeSmooth();
    testLineShapeSanitized();
    testLineShapeJson();
    testLfoPlaysDrawnShape();
    testLfoModesRepeatAndOneShot();
    testLfoSustain();
    testLfoLoopPoint();
    testLfoLoopHold();
    TEST_MAIN_END();
}
