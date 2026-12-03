// Markers you can jump to, and what the transport does on reaching one (FL Studio's time marker actions).
// No GUI code.
//
// NAVIGATION. Next / previous marker (Edit → Markers, Alt+→ / Alt+←), Go to marker 1–9 (Alt+1…9) and Loop to the
// next marker move the cursor (and the playhead while playing): menu entries, so they are commands to rebind or run
// from the palette, in the window and in the terminal alike (ui/commands.h).
//
// ACTIONS (Marker::action, chosen from the marker's right-click menu on the ruler):
//   Loop   a section that loops: reaching the next marker, playback goes back to this one
//   Skip   reaching it, playback goes on from the next marker (what lies between is skipped)
//   Pause  reaching it, playback stops there (unless the marker before it loops: the loop wins, as in FL)
//   Start  where Back to the start (Home) goes, instead of 0 s
// The transport (audio::Engine::advance) jumps exactly at the marker's frame, as it does at the loop's end (jumpIn);
// the loop range's end, when it comes first or at the same frame, goes first. Not while recording (as the loop).
// Fail-safe: a Loop or Skip marker with no marker after it is only a label. Playback that starts on a marker plays
// past it (only markers reached after the start count), so playing again from a Pause marker goes on.
//
// Saved beside the markers as "marker_actions" (one name per marker, "" for none), only when one has an action, so
// the markers themselves stay [seconds, name] and older versions read them as before.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "model/model.h"

namespace markers {

constexpr MarkerAction ACTIONS[] = {MarkerAction::None, MarkerAction::Loop, MarkerAction::Skip, MarkerAction::Pause,
                                    MarkerAction::Start};
const char* actionName(MarkerAction action);                 // in project files: "", "loop", "skip", "pause", "start"
MarkerAction actionFromName(const std::string& name);       // (anything else: None)
const char* actionLabel(MarkerAction action);                // in menus: "None (a label)", "Loop to the next marker"…
std::string flagText(const Marker& marker);                  // its name on the ruler: "Chorus", "Chorus [loop]"

// the first marker after `seconds` (-1: none)
int nextIndex(const std::vector<Marker>& markers, double seconds);
// the last marker more than `slack` seconds before `seconds` (-1: none); while playing, a slack lets a second press
// go further back than the marker just jumped to
int previousIndex(const std::vector<Marker>& markers, double seconds, double slack = 1e-6);
// where Back to the start goes: the first Start marker's time, else 0
double startSeconds(const std::vector<Marker>& markers);

// a jump the transport makes: at frame `at` it goes on from `to`, or stops there (pause)
struct Jump {
    int64_t at = 0, to = 0;
    bool pause = false;
};
// The first marker action reached in frames (from, until]: true and `jump` if there is one. No allocation (the
// audio thread's).
bool jumpIn(const std::vector<Marker>& markers, int64_t from, int64_t until, int sr, Jump& jump);

}  // namespace markers
