#include "model/markers.h"

#include <cmath>

namespace markers {

// a marker's action as project files name it
const char* actionName(MarkerAction action) {
    switch (action) {
    case MarkerAction::Loop: return "loop";
    case MarkerAction::Skip: return "skip";
    case MarkerAction::Pause: return "pause";
    case MarkerAction::Start: return "start";
    default: return "";
    }
}

// the action a project file names (anything else: none)
MarkerAction actionFromName(const std::string& name) {
    for (MarkerAction action : ACTIONS)
        if (action != MarkerAction::None && name == actionName(action)) return action;
    return MarkerAction::None;
}

// a marker's action as menus name it
const char* actionLabel(MarkerAction action) {
    switch (action) {
    case MarkerAction::Loop: return "Loop to the next marker";
    case MarkerAction::Skip: return "Skip to the next marker";
    case MarkerAction::Pause: return "Pause here";
    case MarkerAction::Start: return "Start here (Back to the start)";
    default: return "None (only a label)";
    }
}

// the text on a marker's flag: its name, and its action in brackets
std::string flagText(const Marker& marker) {
    if (marker.action == MarkerAction::None) return marker.name;
    return marker.name + " [" + actionName(marker.action) + "]";
}

// the first marker after the time
int nextIndex(const std::vector<Marker>& markers, double seconds) {
    for (size_t i = 0; i < markers.size(); ++i)
        if (markers[i].seconds > seconds + 1e-6) return (int)i;
    return -1;
}

// the last marker before the time, by more than the slack
int previousIndex(const std::vector<Marker>& markers, double seconds, double slack) {
    for (size_t i = markers.size(); i-- > 0;)
        if (markers[i].seconds < seconds - slack) return (int)i;
    return -1;
}

// where Back to the start goes
double startSeconds(const std::vector<Marker>& markers) {
    for (const Marker& marker : markers)
        if (marker.action == MarkerAction::Start) return marker.seconds;
    return 0;
}

// the first marker action reached after `from`, up to `until`
bool jumpIn(const std::vector<Marker>& markers, int64_t from, int64_t until, int sr, Jump& jump) {
    auto frameOf = [&](size_t i) { return (int64_t)std::llround(markers[i].seconds * sr); };
    for (size_t i = 0; i < markers.size(); ++i) {
        int64_t at = frameOf(i);
        if (at <= from) continue;
        if (at > until) return false;
        bool hasNext = i + 1 < markers.size();
        if (i > 0 && markers[i - 1].action == MarkerAction::Loop) {  // (the end of a looping section: back to it)
            jump = {at, frameOf(i - 1), false};
            return true;
        }
        if (markers[i].action == MarkerAction::Skip && hasNext) {
            jump = {at, frameOf(i + 1), false};
            return true;
        }
        if (markers[i].action == MarkerAction::Pause) {
            jump = {at, at, true};
            return true;
        }
    }
    return false;
}

}  // namespace markers
