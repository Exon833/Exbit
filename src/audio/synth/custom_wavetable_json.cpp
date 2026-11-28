// Custom wavetables in projects and presets: the name and the frames' points to 4 decimals (the spectra are worked
// out again on reading); a damaged one is refused whole rather than read half.
#include <cmath>

#include "audio/synth/custom_wavetable.h"
#include "core/util.h"

namespace subsynth {

// {"name", "frames": [[points to 4 decimals] ...]}
Json customTableToJson(const CustomTable& table) {
    Json frames = Json::array();
    for (const auto& frame : table.frames) {
        Json points = Json::array();
        for (float value : frame) points.push(Json(std::isfinite(value) ? std::round(value * 1e4) / 1e4 : 0.0));
        frames.push(std::move(points));
    }
    return Json::object({{"name", Json(table.name)}, {"frames", std::move(frames)}});
}

// the saved table finished, or null (logged) when it is not an object of 1..MAX_CUSTOM_FRAMES frames of
// CUSTOM_FRAME_POINTS numbers
CustomTablePtr customTableFromJson(const Json& json) {
    const Json& frames = json["frames"];
    if (!json.isObject() || !frames.isArray() || frames.size() < 1 || frames.size() > (size_t)MAX_CUSTOM_FRAMES) {
        util::debugf("synth: a custom wavetable without 1..%d frames, left out\n", MAX_CUSTOM_FRAMES);
        return nullptr;
    }
    auto table = std::make_shared<CustomTable>();
    table->name = json.str("name", "Custom");
    for (const Json& points : frames.items()) {
        if (!points.isArray() || points.size() != (size_t)CUSTOM_FRAME_POINTS) {
            util::debugf("synth: a custom wavetable frame without %d points, the table left out\n", CUSTOM_FRAME_POINTS);
            return nullptr;
        }
        std::vector<float> frame;
        for (const Json& point : points.items()) {
            if (!point.isNumber()) {
                util::debugf("synth: a custom wavetable point that is not a number, the table left out\n");
                return nullptr;
            }
            frame.push_back((float)point.toDouble());
        }
        table->frames.push_back(std::move(frame));
    }
    finishCustomTable(*table);
    return table;
}

}  // namespace subsynth
