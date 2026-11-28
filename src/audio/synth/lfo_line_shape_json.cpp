// The Drawn LFO shape to and from JSON (in a patch's file).
#include <cmath>

#include "audio/synth/lfo_line_shape.h"
#include "core/util.h"

namespace subsynth {

// the shape as {"points": [[x, y, curve]…], "smooth": bool}
Json lineShapeToJson(const LineShape& shape) {
    Json points = Json::array();
    for (const LinePoint& point : shape.points) points.push(Json::array({Json(point.x), Json(point.y), Json(point.curve)}));
    return Json::object({{"points", points}, {"smooth", Json(shape.smooth)}});
}

// the shape back (sanitized), or the default when the JSON is not one
LineShape lineShapeFromJson(const Json& json) {
    const Json& points = json["points"];
    if (!json.isObject() || !points.isArray() || points.size() == 0) {
        util::debugf("LFO line shape: not a shape in its JSON: the default\n");
        return defaultLineShape();
    }
    LineShape shape;
    shape.smooth = json["smooth"].toBool(false);
    for (const Json& point : points.items())  // (a point that is not [x, y, curve]: NaN, dropped by the sanitizing)
        shape.points.push_back({point[size_t(0)].toDouble(NAN), point[size_t(1)].toDouble(NAN), point[size_t(2)].toDouble(0)});
    return sanitizedLineShape(shape);
}

}  // namespace subsynth
