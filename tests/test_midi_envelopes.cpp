// A MIDI clip's own envelopes for a control change or pitch bend (model/midi_envelopes.h): their messages to the
// instrument as the clip plays (looped with it, or on their own length: unlinked), the bend let go at its end, saved
// and read back, undone.
#include <string>
#include <vector>

#include "audio/plugin_audio.h"
#include "check.h"
#include "core/util.h"
#include "model/history.h"
#include "model/midi_envelopes.h"
#include "model/project_io.h"

using plugin_audio::MidiMsg;

static const int SR = 1000;

static ClipPtr clipWith(std::vector<MidiEnvelope> envelopes, double lengthS = 2.0) {
    ClipPtr clip = makeMidiClip("Lead", {Note{0.0, 0.5, 60, 100}}, lengthS, SR);
    clip->midiEnvelopes = std::make_shared<const std::vector<MidiEnvelope>>(std::move(envelopes));
    clip->length = (int64_t)(lengthS * SR);  // (its window: no release tail)
    return clip;
}

// the messages of the clip for frames [start, start + frames)
static plugin_audio::Messages messagesOf(const ClipPtr& clip, int64_t start, int frames) {
    const Clip* clips[1] = {clip.get()};
    plugin_audio::Messages out;
    midi_envelopes::addMessages(clips, 1, true, start, frames, SR, out);
    return out;
}

static void testMessages() {
    ClipPtr clip = clipWith({MidiEnvelope{1, {{0, 0}, {1, 1}}}});
    auto out = messagesOf(clip, 500, 100);
    CHECK(!out.empty() && out[0].type == MidiMsg::Control && out[0].pitch == 1 && out[0].frame == 0);
    CHECK(out[0].value == 64);  // (½ of the way: 63.5, rounded)
    CHECK(out.size() == (size_t)(100 + midi_envelopes::STEP - 1) / midi_envelopes::STEP);  // (one every STEP frames)
    // before the clip, or stopped: nothing
    clip->start = 1000;
    CHECK(messagesOf(clip, 0, 100).empty());
    const Clip* clips[1] = {clip.get()};
    plugin_audio::Messages none;
    midi_envelopes::addMessages(clips, 1, false, 1000, 100, SR, none);
    CHECK(none.empty());
    // in among the notes, in time order (after an all-notes-off at the start)
    plugin_audio::Messages mixed;
    MidiMsg allOff;
    allOff.type = MidiMsg::AllOff;
    MidiMsg late;
    late.frame = 90;
    mixed = {allOff, late};
    midi_envelopes::addMessages(clips, 1, true, 1000, 100, SR, mixed);
    CHECK(mixed[0].type == MidiMsg::AllOff && mixed[1].type == MidiMsg::Control && mixed.back().frame == 90);
}

static void testBend() {
    ClipPtr clip = clipWith({MidiEnvelope{midi_envelopes::PITCH_BEND, {{0, 1}}}}, 1.0);
    auto out = messagesOf(clip, 0, 100);
    CHECK(out[0].type == MidiMsg::PitchBend && out[0].value == 8191);
    CHECK(midi_envelopes::messageValue(midi_envelopes::PITCH_BEND, 0.0) == -8192);
    CHECK(midi_envelopes::messageValue(midi_envelopes::PITCH_BEND, 0.5) == 0);
    // at the clip's end the bend goes back to the middle (it would stick otherwise)
    out = messagesOf(clip, 950, 100);
    CHECK(!out.empty() && out.back().type == MidiMsg::PitchBend && out.back().value == 0 && out.back().frame == 50);
    CHECK(midi_envelopes::controllerName(midi_envelopes::PITCH_BEND) == "Pitch bend");
    CHECK(midi_envelopes::controllerName(1) == "CC 1 (Modulation)");
}

static void testLoops() {
    // a looping clip: its envelope again every pass (lengthS 1 s, clip 3 s long)
    ClipPtr clip = clipWith({MidiEnvelope{7, {{0, 0}, {1, 1}}}}, 1.0);
    clip->loop = true;
    clip->length = 3 * SR;
    CHECK_NEAR(midi_envelopes::valueAt(*clip, (*clip->midiEnvelopes)[0], 1250, SR), 0.25, 1e-9);
    // unlinked: its own length (0.5 s), whatever the clip's loop
    std::vector<MidiEnvelope> own = {MidiEnvelope{7, {{0, 0}, {0.5, 1}}, 0.5}};
    clip->midiEnvelopes = std::make_shared<const std::vector<MidiEnvelope>>(own);
    CHECK_NEAR(midi_envelopes::valueAt(*clip, own[0], 750, SR), 0.5, 1e-9);
    // a clip trimmed at its start (offset): its envelope stays with its notes
    clip->loop = false;
    clip->offset = 200;
    clip->midiEnvelopes = std::make_shared<const std::vector<MidiEnvelope>>(std::vector<MidiEnvelope>{{7, {{0, 0}, {1, 1}}}});
    CHECK_NEAR(midi_envelopes::valueAt(*clip, (*clip->midiEnvelopes)[0], 100, SR), 0.3, 1e-9);
}

static void testSavedAndUndone() {
    const std::string dir = "build/test-tmp/midi_envelopes";
    util::makeDirs(dir);
    Project project;
    TrackPtr track = project.addTrack(Kind::Midi);
    ClipPtr clip = clipWith({MidiEnvelope{74, {{0, 0.25}, {1, 0.75, 0.5}}, 4.0}});
    clip->track = track;
    project.addClip(clip);
    project_io::MasterSettings master;
    std::string path = dir + "/Envelopes.json", error;
    CHECK(project_io::saveProject(path, project, 48000, master, error));
    Project read;
    CHECK(project_io::loadProject(path, read, 48000, master, error));
    CHECK(read.clips.size() == 1 && read.clips[0]->midiEnvelopes && read.clips[0]->midiEnvelopes->size() == 1);
    if (read.clips.size() == 1 && read.clips[0]->midiEnvelopes) {
        const MidiEnvelope& e = (*read.clips[0]->midiEnvelopes)[0];
        CHECK(e.controller == 74 && e.loopS == 4.0 && e.points.size() == 2 && e.points[1].bend == 0.5);
    }
    // one undo step brings the envelope back
    history::History steps(project, 48000);
    clip->midiEnvelopes = nullptr;
    CHECK(steps.check(48000) && steps.labels().back() == "MIDI envelope");
    CHECK(steps.undo(48000));
    CHECK(clip->midiEnvelopes && clip->midiEnvelopes->size() == 1);
}

int main() {
    testMessages();
    testBend();
    testLoops();
    testSavedAndUndone();
    TEST_MAIN_END();
}
