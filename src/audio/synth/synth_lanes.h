// THE BUILT-IN SYNTH'S CONTROLS AS AUTOMATION LANES. A lane on a track's own controls (model.h Track::controls, beside
// its Volume and Pan) named as the synth window names a control (its section and name: "Filter 1 Cutoff") moves that
// control while the song plays (live_synth_tracks.h automated(), heard through LiveSynth::render); four more move
// the mod wheel, pitch bend, aftertouch and timbre (CC 74), so a song plays them back as it plays its notes. A lane's values are
// 0…1 of the control's range (toNorm / fromNorm); the bend's 0 is all the way down, 0.5 the centre, 1 all the way up.
#pragma once
#include <string>

#include "audio/synth_patch.h"

namespace subsynth {

constexpr int LANE_MODWHEEL = PARAMS, LANE_BEND = PARAMS + 1, LANE_PRESSURE = PARAMS + 2, LANE_TIMBRE = PARAMS + 3,
              LANES = PARAMS + 4;

// the lane's name for a control (0…PARAMS-1), or for LANE_MODWHEEL / LANE_BEND / LANE_PRESSURE / LANE_TIMBRE
std::string laneName(int what);
// what a lane of this name moves; -1: none of the synth's (allocates nothing: the audio thread asks)
int laneOf(const std::string& name);
// a control's value in `patch` as 0…1 (the mod wheel, bend, aftertouch and timbre: at rest)
double laneValue(const Patch& patch, int what);
// a lane's value (0…1) as the window shows it: "1.20 kHz", "Saw"; the bend "+0.50"; the wheels "40 %"
std::string laneText(int what, double value);

}  // namespace subsynth
