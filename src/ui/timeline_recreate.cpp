// The timeline's "Recreate with AI…" (timeline.h): the window, and the MIDI track it makes on Keep.
#include <algorithm>
#include <cmath>

#include "config.h"
#include "core/util.h"
#include "ui/recreate_dialog.h"
#include "ui/timeline.h"

// the window, modeless; on Keep, the track
recreate_dialog::RecreateDialog* Timeline::recreateWithAi(const ClipPtr& clip) {
    if (!clip || clip->kind != Kind::Audio || !clip->data) return nullptr;
    auto* dialog = new recreate_dialog::RecreateDialog(dialogParent(), clip, engine);
    std::shared_ptr<bool> alive = alive_;
    dialog->finished.connect([this, dialog, alive](int result) {
        if (*alive && result == ui::Dialog::Accepted && project.clips.contains(dialog->clip))
            makeRecreatedTrack(dialog->clip, dialog->result);
    });
    dialog->open();
    return dialog;
}

// the track (the built-in synth with the patch, the volume matching the level: past the fader's top, the rest in the
// patch's own output), the clip with the note (a MIDI note and cents) where the clip's note starts
TrackPtr Timeline::makeRecreatedTrack(const ClipPtr& clip, const ai::RecreationResult& result) {
    if (!clip || !result.ok) return nullptr;
    std::string name = util::stem(clip->name);
    if (name.empty()) name = "Recreation";
    TrackPtr owner = clip->track;
    TrackPtr track = addTrack(Kind::Midi, owner ? owner->group : nullptr, owner);
    track->name = name + " (AI)";
    track->needsInstrument = false;
    subsynth::Patch patch = result.note.patch;
    patch.name = name + " (AI)";
    track->volumeDb = std::clamp(result.gainDb, (double)config::MIN_DB + 1, (double)config::MAX_DB);
    // shortcut: the level past the fader's top goes into the synth's output, before its effects (a distortion then
    // hears it louder than the search did); when that matters, let the search move the output itself
    patch.v[subsynth::OUTPUT] = subsynth::clampValue(subsynth::OUTPUT, result.gainDb - track->volumeDb);
    std::atomic_store(&track->synth, subsynth::PatchPtr(std::make_shared<const subsynth::Patch>(patch)));
    Note note;
    note.start = 0, note.end = result.note.lengthSeconds, note.velocity = result.note.velocity;
    note.pitch = std::nearbyint(result.note.pitch);
    note.fine = std::clamp((result.note.pitch - note.pitch) * 100, -100.0, 100.0);
    ClipPtr made = makeMidiClip(name, {note}, result.note.lengthSeconds, engine.sr);
    placeClip(made, clip->start + (int64_t)std::llround(result.onsetSeconds * engine.sr), track);
    tracksChanged.emit();
    util::debugf("recreate: %s kept as the track %s (score %.1f, volume %+.1f dB, output %+.1f dB)\n", clip->name.c_str(),
                 track->name.c_str(), result.score, track->volumeDb, patch[subsynth::OUTPUT]);
    return track;
}
