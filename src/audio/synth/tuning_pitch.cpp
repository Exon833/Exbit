// The pitch a key plays in a tuning.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

#include "audio/synth/tuning.h"

namespace subsynth {
namespace {

int64_t floorDiv(int64_t a, int64_t b) { return a / b - ((a % b != 0) && ((a < 0) != (b < 0))); }

// a degree's cents above 1/1 (degrees past the scale: a period on for each time round; below 0: back)
double degreeCents(const Tuning& t, int64_t degree) {
    const int64_t n = (int64_t)t.cents.size();
    const int64_t round = floorDiv(degree, n), step = degree - round * n;
    return (double)round * t.cents.back() + (step ? t.cents[(size_t)step - 1] : 0.0);
}

// the degree a key plays (false: none)
bool degreeOf(const Tuning& t, int key, int64_t& degree) {
    const int64_t fromMiddle = key - t.middle;
    if (t.mapSize <= 0) return degree = fromMiddle, true;
    const int64_t repeat = floorDiv(fromMiddle, t.mapSize), entry = fromMiddle - repeat * t.mapSize;
    if (entry >= (int64_t)t.mapping.size() || t.mapping[(size_t)entry] < 0) return false;
    const int64_t octave = t.octaveDegree > 0 ? t.octaveDegree : (int64_t)t.cents.size();
    degree = repeat * octave + t.mapping[(size_t)entry];
    return true;
}

}  // namespace

// the reference key's pitch (from its frequency), moved by the cents between its degree and the key's
double tunedPitch(const Tuning& tuning, int key) {
    int64_t degree = 0, reference = 0;
    if (tuning.cents.empty() || !degreeOf(tuning, key, degree) || !degreeOf(tuning, tuning.referenceKey, reference))
        return std::numeric_limits<double>::quiet_NaN();
    double pitch = 69 + 12 * std::log2(tuning.referenceHz / 440) +
                   (degreeCents(tuning, degree) - degreeCents(tuning, reference)) / 100;
    return std::clamp(pitch, 0.0, 140.0);
}

}  // namespace subsynth
