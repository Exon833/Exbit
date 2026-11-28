// The Drawn LFO shape's value at a phase: the segment found by binary search, then straight, power-curved or
// (smooth) a cubic Hermite with finite-difference (non-uniform Catmull-Rom) slopes, the cycle wrapped so its
// ends meet smoothly. Hermite basis: en.wikipedia.org/wiki/Cubic_Hermite_spline; non-uniform tangents:
// splines.readthedocs.io/euclidean/catmull-rom-non-uniform.html.
#include <algorithm>
#include <cmath>

#include "audio/synth/lfo_line_shape.h"
#include "audio/synth/safe_number.h"

namespace subsynth {

namespace {
constexpr double STEEPEST_CURVE_POWER = 4;  // curve ±1: the fraction raised to the 4th power

// 0…1 along a segment bent by its curve: > 0 eases out (1 - (1 - t)^k), < 0 eases in (t^k), k 1…4
double bentFraction(double fraction, double curve) {
    const double power = 1 + (STEEPEST_CURVE_POWER - 1) * std::fabs(curve);
    if (curve > 0) return 1 - std::pow(1 - fraction, power);
    return curve < 0 ? std::pow(fraction, power) : fraction;
}

// point index's (x, y), indices past either end wrapped into the next or last cycle (its x moved by a cycle)
LinePoint wrappedPoint(const std::vector<LinePoint>& points, long index) {
    const long count = (long)points.size();
    if (index < 0) return {points[(size_t)(count - 2)].x - 1, points[(size_t)(count - 2)].y, 0};
    if (index >= count) return {points[1].x + 1, points[1].y, 0};
    return points[(size_t)index];
}

// the smooth curve's slope (dy/dx) at a point: through its neighbours, the cycle wrapped
double slopeAt(const std::vector<LinePoint>& points, long index) {
    const LinePoint before = wrappedPoint(points, index - 1), after = wrappedPoint(points, index + 1);
    const double width = after.x - before.x;
    return width > 1e-12 ? (after.y - before.y) / width : 0;
}
}  // namespace

// the shape's value at a phase
double lineShapeValue(const LineShape& shape, double phase) {
    const std::vector<LinePoint>& points = shape.points;
    if (points.empty()) return 0;
    if (points.size() == 1) return finiteInRange(points[0].y, -1, 1, 0);
    if (!std::isfinite(phase)) phase = 0;
    phase -= std::floor(phase);
    // the segment: from the last point at or before the phase to the next (the last segment for the end)
    const auto next = std::upper_bound(points.begin() + 1, points.end() - 1, phase,
                                       [](double at, const LinePoint& point) { return at < point.x; });
    const long to = (long)(next - points.begin()), from = to - 1;
    const LinePoint& start = points[(size_t)from];
    const LinePoint& end = points[(size_t)to];
    const double width = end.x - start.x;
    if (!(width > 1e-12)) return finiteInRange(end.y, -1, 1, 0);  // a vertical jump
    const double t = std::clamp((phase - start.x) / width, 0.0, 1.0);
    double value;
    if (shape.smooth) {
        const double t2 = t * t, t3 = t2 * t;
        value = (2 * t3 - 3 * t2 + 1) * start.y + (t3 - 2 * t2 + t) * width * slopeAt(points, from) +
                (-2 * t3 + 3 * t2) * end.y + (t3 - t2) * width * slopeAt(points, to);
    } else {
        value = start.y + (end.y - start.y) * bentFraction(t, start.curve);
    }
    return finiteInRange(value, -1, 1, 0);
}

}  // namespace subsynth
