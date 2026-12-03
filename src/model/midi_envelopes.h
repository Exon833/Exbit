// MIDI CLIP ENVELOPES (Ableton Live's clip envelopes for MIDI controllers): a MIDI clip's own curves for control
// changes (CC 0…127: modulation, expression, a filter's CC 74…) and pitch bend, played with its notes to the
// track's instrument. They live in the clip (Clip::midiEnvelopes), so they go wherever the clip goes (another
// track, a copy, a split: each piece keeps them under its own notes).
//
// TIME. A point's time is seconds from the clip's note time 0, as its notes' are. A looping clip plays its
// envelopes again every pass (lengthS); an UNLINKED envelope (loopS > 0) repeats on its own length instead, so a
// one-bar loop can carry a four-bar sweep.
//
// PLAYING. While the clip plays, each envelope sends its value every STEP frames of the clip's window as a
// Control (or PitchBend) message, in time order among the notes (addMessages: the mixer's and the renders' note
// messages): VST instruments get them as MIDI, the built-in synth played in real time as its controllers
// (modulation wheel, CC 74 timbre, pitch bend), an External synth on its MIDI port (audio/midi_out.h). Pitch bend
// goes back to the middle where the clip ends (it would stick otherwise: Live's MIDI envelope auto-reset).
// Fallback: instruments rendered ahead of time (the classic built-in synth, the sampler, a Pad Kit) play their
// notes without them.
//
// EDITING. Right-click a MIDI clip → MIDI envelopes… (ui/midi_envelope_dialog.h): the controller, its own length,
// and the points typed as a list; the window and the terminal alike. Saved with the clip as "midi_envelopes" (only
// when it has some), undone as one step ("MIDI envelope").
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "audio/plugin_audio.h"
#include "core/json.h"
#include "model/model.h"

namespace midi_envelopes {

constexpr int PITCH_BEND = 128;  // MidiEnvelope::controller for pitch bend
constexpr int STEP = 64;         // frames between two of an envelope's messages

using Envelopes = std::shared_ptr<const std::vector<MidiEnvelope>>;

// "Pitch bend", "CC 1 (Modulation)", "CC 74 (Brightness)", "CC 20"
std::string controllerName(int controller);
// an envelope's value (0…1) as its message's: 0…127 for a control change, -8192…8191 for pitch bend
int messageValue(int controller, double value);
// the envelope's value at timeline frame `frame` of the clip (looped with the clip, or on its own length)
double valueAt(const Clip& clip, const MidiEnvelope& envelope, int64_t frame, int sr);
// The clips' envelope messages for frames [start, start + frames) added to `out` (time ordered, after an
// all-notes-off at its start). Nothing while stopped. Audio thread: no allocation once `out` has grown.
void addMessages(const Clip* const* clips, size_t count, bool hasStart, int64_t start, int frames, int sr,
                 plugin_audio::Messages& out);
// in project files: [{"controller": 74, "points": [[s, value], [s, value, bend]…], "loop": s}], and back (null: none)
Json describe(const std::vector<MidiEnvelope>& envelopes);
Envelopes read(const Json& entries);

}  // namespace midi_envelopes
