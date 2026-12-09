// The editor's lanes from top to bottom (lanes.py), shared by the timeline, the lane panel and the
// overview so they always line up:
//   a header lane for each group, right above its tracks (headerHeight()); a nested group's inside its parent's;
//   under a group's header, its bus's automation lanes while shown (model.h GROUP BUSES)
//   a lane for each track, as tall as the track; none for the tracks of a folded group
//   under a track showing its automation, a lane for each of its automation lanes
//   under a track showing its takes, a lane for each recorded take (takeHeight(): --take-height), latest last
//   the end of the lanes: a Lane with none of these, 0 px tall (isMaster: once the master lane at the bottom)
// THE MASTER SECTION (the redesign) is above them all: the ruler is the master's row (its bars in a thin strip at its
// top; MasterStrip beside it, with the master scope under it while shown), then the tempo lane ("Master - BPM"), the
// time-signature lane, the master's Volume and Pan lanes ("Master - Volume", "Master - Pan": masterLanes()), then a
// divider (dividerHeight(): --master-divider-height) across the timeline and the rows, then the tracks.
// The heights that aren't the project's own (a track's, an automation lane's) are the skin's: :root variables of
// its stylesheets (theme::metric; the config constants when a stylesheet doesn't set them).
#pragma once
#include <vector>

#include "model/model.h"

struct Lane {
    int top = 0;
    int height = 0;
    TrackPtr track;            // a track's lane
    GroupPtr group;            // a group's header lane
    AutomationPtr automation;  // an automation lane of the track `owner`
    ClipPtr take;              // a recorded take (a clip) of the track `owner`
    TrackPtr owner;
    // none of these: the master lane
    int bottom() const { return top + height; }
    bool isMaster() const { return !track && !group && !automation && !take; }
};

namespace lanes {
// [Lane], starting at y = top; the last one is the master lane
std::vector<Lane> layout(const Project& project, int top = 0);
// the master lane's and row's height: --master-height (MASTER_H), and the master scope's (ui/scope_view.h) while shown
int masterHeight();  // (the ruler's height: the Master row beside it, and the scope under it while shown)
int dividerHeight(); // --master-divider-height: the line between the master section and the tracks (0: none)
int groupHeight();   // --group-height (GROUP_H): a group's header lane and row
int headerHeight(const Group& g);  // a group's header: groupHeight(), or as tall as its bus (Track::height) when it has one
int takeHeight();    // --take-height (TAKE_H): a take lane and its row
int rulerHeight();   // --ruler-height (RULER_H): the timeline's ruler
// the tempo lane under the ruler (View → Tempo lane; the timeline's timeline_tempo.cpp): shown or not, and its
// height (--tempo-lane-height, TEMPO_LANE_H; 0 while hidden)
bool tempoLaneShown();
void setTempoLaneShown(bool on);
int tempoLaneHeight();
int tempoLaneTop();  // under the Master row (and the master scope while shown: masterHeight())
// the time-signature lane under it (View → Time signature lane; timeline_signature.cpp): shown or not, its height
// (--signature-lane-height, SIGNATURE_LANE_H; 0 while hidden) and its top (under the ruler and the tempo lane)
bool signatureLaneShown();
void setSignatureLaneShown(bool on);
int signatureLaneHeight();
int signatureLaneTop();
// THE MASTER'S AUTOMATION (model.h Project::master): its Volume and Pan lanes under the time-signature lane, as tall
// as the tempo lane and shown with it (the Master row's automation button and ✕ show and hide all three): their top,
// and the lanes (owner: the project's master; none while hidden)
int masterLanesTop();
std::vector<Lane> masterLanes(const Project& project);
// where the lanes start: under the master section (the rows beside it are as tall)
int lanesTop();
void setMasterScopeHeight(int px);  // (0: the scope hidden)

}  // namespace lanes
