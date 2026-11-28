// The built-in synth's modulators (audio/synth/envelope.h, lfo.h, random.h): bit for bit today's Env, lfoWave and
// mix64/unit where their new settings are off, every LFO shape in -1…1, smooth random continuous, the fade-in
// ramp, one-shot holding, the Lorenz chaos bounded at any rate, and the same seed giving the same values.
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "audio/synth/envelope.h"
#include "audio/synth/lfo.h"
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
                                   "Random", "Ramp down", "Smooth random", "Chaos"};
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

}  // namespace

int main() {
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
    TEST_MAIN_END();
}
