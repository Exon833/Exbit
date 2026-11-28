// The Drawn LFO shape's default and its fail-safe (see lfo_line_shape.h).
#include "audio/synth/lfo_line_shape.h"

#include <algorithm>
#include <cmath>

#include "audio/synth/safe_number.h"
#include "core/util.h"

namespace subsynth {

// the triangle every Drawn LFO starts from (the same values as LFO_TRIANGLE)
LineShape defaultLineShape() {
    LineShape shape;
    shape.points = {{0, -1, 0}, {0.5, 1, 0}, {1, -1, 0}};
    return shape;
}

// drops, clamps, sorts and thins the points into a shape lineShapeValue can play
LineShape sanitizedLineShape(const LineShape& shape) {
    LineShape clean;
    clean.smooth = shape.smooth;
    for (const LinePoint& point : shape.points)
        if (std::isfinite(point.x) && std::isfinite(point.y))
            clean.points.push_back({std::clamp(point.x, 0.0, 1.0), std::clamp(point.y, -1.0, 1.0),
                                    finiteInRange(point.curve, -1, 1, 0)});
    if (clean.points.empty()) {
        if (!shape.points.empty()) util::debugf("LFO line shape: no usable point of %zu: the default\n", shape.points.size());
        LineShape fallback = defaultLineShape();
        fallback.smooth = shape.smooth;
        return fallback;
    }
    std::stable_sort(clean.points.begin(), clean.points.end(),
                     [](const LinePoint& a, const LinePoint& b) { return a.x < b.x; });
    if (clean.points.size() > (size_t)MAX_LINE_POINTS) {  // evenly thinned, the first and last kept
        const size_t count = clean.points.size();
        std::vector<LinePoint> kept;
        for (size_t i = 0; i < (size_t)MAX_LINE_POINTS; i++) kept.push_back(clean.points[i * (count - 1) / (MAX_LINE_POINTS - 1)]);
        clean.points = std::move(kept);
    }
    if (clean.points.size() == 1) clean.points.push_back(clean.points.front());  // one point: a flat line
    clean.points.front().x = 0, clean.points.back().x = 1;
    return clean;
}

}  // namespace subsynth
