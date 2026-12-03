// The synth window's wave pictures (audio/synth/oscillator_cycle.h): Init's saw looks like the voice's saw, a
// wavetable's first frame like its sine, a morph and a warp change the picture, the oscillator's own table without
// one is a saw (as the voice plays it), an FM warp shows the oscillator's own cycle, a Drawn synth shows its
// drawing, and bad input gives a flat line.
#include <cmath>
#include <limits>
#include <vector>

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
}  // namespace

int main() {
    testInitIsASaw();
    testWavetableFrame();
    testMorphAndWarpChangeIt();
    testOwnTableWithoutOneIsASaw();
    testDrawnShowsTheDrawing();
    testFailSafes();
    TEST_MAIN_END();
}
