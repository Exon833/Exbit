// The LFO's Drawn shape: points joined by straight or power-curved segments, or one smooth curve through them
// (lfo.h LFO_DRAWN plays it; ui/line_shape_canvas.h edits it). One cycle: x 0…1, the value y -1…1.
#pragma once
#include <vector>

#include "core/json.h"

namespace subsynth {

struct LinePoint {
    double x = 0;      // 0…1 along the cycle (ascending; the first at 0, the last at 1)
    double y = 0;      // the value there, -1…1
    double curve = 0;  // -1…1: the segment after it bent (0 straight, > 0 eases out: bows up when rising, < 0 eases in)
};

struct LineShape {
    std::vector<LinePoint> points;
    bool smooth = false;  // a smooth curve through the points (cubic Hermite) instead of segments (curves ignored)
};

constexpr int MAX_LINE_POINTS = 64;

// the default shape: a triangle, (0, -1) (0.5, 1) (1, -1)
LineShape defaultLineShape();
// a usable copy of any shape: non-finite points dropped, the rest clamped and sorted by x, 2…MAX_LINE_POINTS of
// them (one: a flat line; none: the default), the first at x 0 and the last at x 1
LineShape sanitizedLineShape(const LineShape& shape);
// the value (-1…1) at phase 0…1 (wrapped; non-finite: 0); for a sanitized shape (any other still gives a finite value)
double lineShapeValue(const LineShape& shape, double phase);
// {"points": [[x, y, curve]…], "smooth": bool}
Json lineShapeToJson(const LineShape& shape);
// the shape back from lineShapeToJson's JSON, sanitized; a damaged one gives the default (and a debug line)
LineShape lineShapeFromJson(const Json& json);

}  // namespace subsynth
