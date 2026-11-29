// THE BUILT-IN SYNTH PLAYED IN REAL TIME on its tracks (audio/synth/live_synth.h). A MIDI track playing its synth
// patch (subsynth::plays) has a LiveSynth of its own (Track::liveSynth, runtime: never saved, nor undone), made and
// prepared on the main thread at the engine's rate (update(), from Engine::idle and Engine::open; made again when the
// rate changes, let go when the track stops playing the synth or leaves the project, always through the engine's
// keep(), so it is never freed on the audio thread). The mixer plays the track's clips' notes (their events, with
// each note's pan, tuning and slide) and its live notes (LiveNotes: MIDI messages, as for a VST instrument) through
// it, block by block, from the patch as it is then: a knob turned is heard in the next block. Its clips are no
// longer rendered ahead (Clip::prepare: silent, as long as their rendering would be). Renders bring their own
// LiveSynths (render.cpp: freezing, exporting), so they never touch the one playing.
#pragma once
#include <functional>
#include <memory>
#include <vector>

#include "audio/plugin_audio.h"
#include "audio/synth/live_synth.h"
#include "model/model.h"

namespace live_synth {

constexpr int PIECE = 1024;  // frames a LiveSynth is prepared for and renders at once (longer buffers: in pieces)

using Keep = std::function<void(std::shared_ptr<const void>)>;

// does the track play its synth patch in real time (a MIDI track with an instrument, playing its patch)?
bool playsLive(const Track& track);
// (main thread) a LiveSynth prepared for `sr`
std::shared_ptr<subsynth::LiveSynth> make(int sr);
// (main thread, now and then) every track of the project playing the synth given a LiveSynth for `sr` (made again
// when the rate changed) and its idle() called; the others' (and those of tracks in `given`, the ones given one last
// time, no longer in the project) let go; each replaced one handed to `keep`
void update(Project& project, int sr, std::vector<std::weak_ptr<Track>>& given, const Keep& keep);
// (audio thread) MIDI messages as the synth's events into `out` (cleared; reserved: no allocation), sorted by frame
// (kept within 0…frames-1, equal frames in their order); controls other than the mod wheel left out
void toEvents(const plugin_audio::MidiMsg* messages, size_t count, int frames, std::vector<subsynth::NoteEvent>& out);
// (audio thread) the events played on `synth` from `patch`, added into left / right, in pieces of at most PIECE
void play(subsynth::LiveSynth& synth, const subsynth::PatchPtr& patch, const std::vector<subsynth::NoteEvent>& events,
          float* left, float* right, int frames, double beatSeconds, int bendRange);

}  // namespace live_synth
