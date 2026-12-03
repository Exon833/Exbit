// Automating more than Volume and Pan (audio/automation.h MIXER LANES): a track's Mute, its sends ("Send: <return>"),
// and each effect slot's Mix and on / off ("Slot mix", "Slot on"), played by the mixer; saved and read back.
#include <cmath>
#include <string>
#include <vector>

#include "audio/automation.h"
#include "audio/mixer.h"
#include "audio/plugin_audio.h"
#include "check.h"
#include "config.h"
#include "core/util.h"
#include "effects/effects.h"
#include "model/model.h"
#include "model/project_io.h"

static const int SR = 48000;

static ClipPtr constantClip(const TrackPtr& track, int64_t frames, float value) {
    auto buffer = std::make_shared<AudioBuffer>();
    buffer->samples.assign((size_t)frames * 2, value);
    auto clip = std::make_shared<Clip>();
    clip->kind = Kind::Audio;
    clip->track = track;
    clip->data = clip->source = buffer;
    clip->sourceSr = SR;
    return clip;
}

static AutomationPtr laneOf(const SlotPtr& slot, const std::string& param, std::vector<AutoPoint> points) {
    auto lane = std::make_shared<Automation>();
    lane->slot = slot;
    lane->param = param;
    lane->setPoints(std::move(points));
    return lane;
}

// the left channel of one 256-frame buffer mixed from `start` (playing)
static float levelAt(Project& project, mixer::MixState& state, int64_t start) {
    std::vector<float> out(256 * 2, 0.0f);
    mixer::mixClips(project, out.data(), 2, 256, true, start, state, nullptr, SR);
    return out[100 * 2];
}

static void testMute() {
    Project project;
    TrackPtr track = project.addTrack(Kind::Audio);
    project.addClip(constantClip(track, SR * 2, 0.5f));
    track->automation = std::vector<AutomationPtr>{laneOf(track->controls, automation::MUTE, {{0, 0}, {1.0, 1}})};  // muted from 1 s
    mixer::MixState state;
    CHECK_NEAR(levelAt(project, state, 0), 0.5, 1e-6);
    CHECK_NEAR(levelAt(project, state, SR + 1000), 0.0, 1e-9);
    CHECK(automation::stepsOf(*track->automation[0]) == 1);  // (a switch)
    // while it has points the lane decides, the button too (as a Volume lane decides over the fader)
    track->muted = true;
    CHECK_NEAR(levelAt(project, state, 0), 0.5, 1e-6);
    CHECK(automation::muteAt(*track, false, 0, SR) < 0);  // (stopped: the button decides)
    CHECK(automation::controlText(automation::MUTE, 1.0) == "Muted");
}

static void testSend() {
    Project project;
    TrackPtr track = project.addTrack(Kind::Audio);
    TrackPtr reverb = project.addTrack(Kind::Return);
    reverb->name = "Reverb";
    project.addClip(constantClip(track, SR * 2, 0.5f));
    track->volumeDb = config::MIN_DB;  // (only the pre-fader send is heard, through the return)
    track->sends = std::vector<Send>{Send{reverb, 0.0, true}};
    track->automation = std::vector<AutomationPtr>{laneOf(track->controls, std::string(automation::SEND) + "Reverb", {{0, 0}, {1.0, 0}, {1.0, automation::volumeValue(0)}})};
    automation::resolve(project);
    mixer::MixState state;
    CHECK_NEAR(levelAt(project, state, 0), 0.0, 1e-9);           // the send turned right down by its lane
    CHECK_NEAR(levelAt(project, state, SR + 1000), 0.5, 1e-4);  // …then up to 0 dB
    // a send whose own level is -inf still plays when its lane turns it up
    track->sends = std::vector<Send>{Send{reverb, (double)config::MIN_DB, true}};
    CHECK_NEAR(levelAt(project, state, SR + 2000), 0.5, 1e-4);
    // a renamed return keeps its lane, and saving names it as it is now
    reverb->name = "Hall";
    automation::resolve(project);
    CHECK_NEAR(levelAt(project, state, SR + 3000), 0.5, 1e-4);
    const std::string dir = "build/test-tmp/mixer_automation";
    util::makeDirs(dir);
    project_io::MasterSettings master;
    std::string path = dir + "/Renamed.json", error, text;
    CHECK(project_io::saveProject(path, project, SR, master, error));
    CHECK(util::readFile(path, text) && text.find("\"Send: Hall\"") != std::string::npos);
}

static SlotPtr utilitySlot() {
    auto slot = std::make_shared<PluginSlot>();
    std::shared_ptr<plug::Plugin> effect(effects::create("utility").release());
    slot->path = "builtin:utility";
    slot->name = effect->name();
    slot->kind = "effect";
    slot->instance = effect;
    return slot;
}

static void testSlots() {
    Track track;
    SlotPtr slot = utilitySlot();
    track.effects = std::vector<SlotPtr>{slot};
    track.automation = std::vector<AutomationPtr>{laneOf(slot, automation::SLOT_MIX, {{0, 0.25}, {2, 0.75}}),
                        laneOf(slot, automation::SLOT_ON, {{0, 1}, {1, 0}})};
    automation::applySlots(track, true, 0, SR);
    CHECK_NEAR(slot->automatedMix.load(), 0.25, 1e-6);
    CHECK(plugin_audio::active(slot.get()));
    automation::applySlots(track, true, SR + SR / 2, SR);  // 1.5 s: mix ⅝, bypassed by its lane
    CHECK_NEAR(slot->automatedMix.load(), 0.625, 1e-6);
    CHECK(!plugin_audio::active(slot.get()));
    CHECK(!slot->bypass);  // (its own switch untouched)
    automation::applySlots(track, false, 0, SR);  // stopped: its own Mix and switch again
    CHECK(slot->automatedMix.load() < 0 && plugin_audio::active(slot.get()));
    track.automation = std::vector<AutomationPtr>{};  // a lane removed: nothing left behind
    automation::applySlots(track, true, SR + SR / 2, SR);
    CHECK(slot->automatedMix.load() < 0 && plugin_audio::active(slot.get()));
    CHECK(automation::isMixerLane(*laneOf(slot, automation::SLOT_ON, {})));
    CHECK(!automation::isMixerLane(*laneOf(slot, "Gain", {})));
    CHECK(automation::controlText(automation::SLOT_ON, 0.0) == "Bypassed");
}

static void testSaved() {
    const std::string dir = "build/test-tmp/mixer_automation";
    util::makeDirs(dir);
    Project project;
    TrackPtr track = project.addTrack(Kind::Audio);
    TrackPtr reverb = project.addTrack(Kind::Return);
    reverb->name = "Reverb";
    SlotPtr slot = utilitySlot();
    track->effects = std::vector<SlotPtr>{slot};
    track->sends = std::vector<Send>{Send{reverb, -6.0, false}};
    track->automation = std::vector<AutomationPtr>{laneOf(track->controls, automation::MUTE, {{0, 1}}),
                         laneOf(track->controls, "Send: Reverb", {{0, 0.5}}), laneOf(slot, automation::SLOT_MIX, {{0, 0.3}})};
    project_io::MasterSettings master;
    std::string path = dir + "/Lanes.json", error;
    CHECK(project_io::saveProject(path, project, SR, master, error));
    Project read;
    CHECK(project_io::loadProject(path, read, SR, master, error));
    TrackPtr again = read.tracks[0];
    CHECK(again->automation.size() == 3);
    CHECK(again->automation[0]->param == automation::MUTE && again->automation[0]->slot == again->controls);
    CHECK(again->automation[1]->param == "Send: Reverb");
    CHECK(again->automation[2]->param == automation::SLOT_MIX && again->automation[2]->slot == again->effects[0]);
}

int main() {
    testMute();
    testSend();
    testSlots();
    testSaved();
    TEST_MAIN_END();
}
