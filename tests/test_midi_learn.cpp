// MIDI learn (ui/midi_learn.h): a control change links a parameter while learning, then moves it (its value
// 0…127 → 0…1 of the parameter): a built-in effect's knob, the test VST3 plugin's, a track's fader and pan;
// modulation's base follows; other channels, channel mode messages and Escape; the links saved with the
// project and read back (older files unchanged), removed (one, by parameter, in the links window), gone
// with their track; MIDI input's control hook; all of it on the calling (GUI) thread.
#include <cmath>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "audio/engine.h"
#include "audio/modulation.h"
#include "audio/automation.h"
#include "audio/automation_write.h"
#include "audio/synth/synth_lanes.h"
#include "check.h"
#include "gfx/image.h"
#include "core/util.h"
#include "effects/effects.h"
#include "model/project_io.h"
#include "plugins/library.h"
#include "plugins/plugin.h"
#include "ui/midi_input.h"
#include "ui/midi_learn.h"
#include "ui/toolkit/menu.h"

namespace {

const int SR = 48000;
std::string scratch;

SlotPtr loaded(const std::string& path) {
    std::string error;
    std::unique_ptr<plug::Plugin> p = plug::Plugin::load(path, "", error);
    if (!p) {
        fprintf(stderr, "cannot load %s: %s\n", path.c_str(), error.c_str());
        return nullptr;
    }
    p->prepare(SR);
    auto slot = std::make_shared<PluginSlot>();
    slot->path = path;
    slot->kind = "effect";
    slot->name = p->name();
    slot->instance = std::shared_ptr<plug::Plugin>(std::move(p));
    return slot;
}

effects::Effect* fx(const SlotPtr& s) { return s ? effects::asEffect(aload(s->instance).get()) : nullptr; }

// the first continuous parameter of a built-in effect
int continuous(const SlotPtr& s) {
    effects::Effect* e = fx(s);
    for (size_t i = 0; e && i < e->params().size(); i++)
        if (e->params()[i].steps() == 0 && e->params()[i].choices.empty()) return (int)i;
    return -1;
}

midi_in::Event cc(int number, int value, int channel = 0) { return midi_in::Event::control(number, value, channel); }

void pump(const std::shared_ptr<plug::Plugin>& p) {
    float a[64] = {}, b[64] = {}, c[64], d[64];
    const float* in[2] = {a, b};
    float* out[2] = {c, d};
    p->process(in, nullptr, out, 64);
    p->idle();
}

void testLearning() {
    Project project;
    TrackPtr track = project.addTrack(Kind::Audio);
    track->name = "Bass";
    SlotPtr eq = loaded("builtin:eq");
    SlotPtr lfo = loaded("builtin:mod_lfo");
    CHECK(eq && lfo);
    if (!eq || !lfo) return;
    track->effects = std::vector<SlotPtr>{eq, lfo};
    track->cables = chain({eq});
    int k = continuous(eq);
    CHECK(k >= 0);
    std::string param = fx(eq)->params()[k].name;
    midi_learn::Learner learner(project);
    std::vector<std::string> said;
    std::thread::id gui = std::this_thread::get_id();
    bool sameThread = true;
    int mixerMoves = 0;
    learner.status = [&](const std::string& t, int) {
        said.push_back(t);
        sameThread = sameThread && std::this_thread::get_id() == gui;
    };
    learner.mixerMoved = [&](const TrackPtr& t) {
        mixerMoves += t == track;
        sameThread = sameThread && std::this_thread::get_id() == gui;
    };
    // nothing linked: control changes aren't used
    CHECK(!learner.handle(cc(74, 100)));
    // learning: the first control change links it (not moving it yet)
    double was = fx(eq)->getParam((uint32_t)k);
    learner.learn(track, eq, param);
    CHECK(learner.waiting() && learner.waitingFor() == "Bass \xe2\x80\xba EQ \xe2\x80\xba " + param);
    CHECK(!said.empty() && said.back().find("Esc cancels") != std::string::npos);
    CHECK(!learner.handle(cc(123, 0)) && learner.waiting());  // (all notes off: never learnt)
    CHECK(!learner.handle(midi_in::Event::noteOff(60)) && learner.waiting());  // (a note let go: of one held before)
    CHECK(learner.handle(cc(74, 10, 2), "Knobs 49"));
    CHECK(!learner.waiting() && project.midiLinks.size() == 1);
    if (project.midiLinks.size() != 1) return;
    const MidiLink& link = project.midiLinks[0];
    CHECK(link.cc == 74 && link.channel == 2 && link.controller == "Knobs 49" && link.track == track &&
          link.slot == eq && link.param == param);
    CHECK(midi_learn::controlName(link) == "CC 74, channel 3 (Knobs 49)");
    CHECK_NEAR(fx(eq)->getParam((uint32_t)k), was, 1e-12);
    // then it moves the parameter: 0…127 → 0…1
    CHECK(learner.handle(cc(74, 127, 2)));
    CHECK_NEAR(fx(eq)->getParam((uint32_t)k), 1.0, 1e-9);
    CHECK(learner.handle(cc(74, 0, 2)));
    CHECK_NEAR(fx(eq)->getParam((uint32_t)k), 0.0, 1e-9);
    CHECK(learner.handle(cc(74, 64, 2)));
    CHECK_NEAR(fx(eq)->getParam((uint32_t)k), 64.0 / 127, 1e-9);
    CHECK(fx(eq)->edited().empty());  // (no window open: its edits were taken here, for modulation)
    // another channel, another number: not this link
    CHECK(!learner.handle(cc(74, 127, 0)) && !learner.handle(cc(75, 127, 2)));
    CHECK_NEAR(fx(eq)->getParam((uint32_t)k), 64.0 / 127, 1e-9);
    // with its window open, its TweakWatcher hears it as a turn of the knob
    learner.windowOpen = [&](const PluginSlot* s) { return s == eq.get(); };
    CHECK(learner.handle(cc(74, 32, 2)));
    std::vector<uint32_t> edited = fx(eq)->edited();
    CHECK(edited.size() == 1 && edited[0] == (uint32_t)k);
    learner.windowOpen = nullptr;
    // Escape cancels learning
    learner.learn(track, eq, param);
    learner.cancel();
    CHECK(!learner.waiting() && said.back().find("cancelled") != std::string::npos);
    CHECK(learner.handle(cc(74, 127, 2)) && project.midiLinks.size() == 1);  // (the link as it was)

    // a modulated knob: its base follows the controller
    ModCable m;
    m.from = lfo.get();
    m.to = eq.get();
    m.param = param;
    m.depth = 0.5;
    track->modCables = std::vector<ModCable>{m};
    modulation::resolve(project);
    CHECK(m.state->hasTarget);
    CHECK(learner.handle(cc(74, 127, 2)));
    CHECK_NEAR(m.state->base.load(), 1.0, 1e-9);
    CHECK(learner.handle(cc(74, 0, 2)));
    CHECK_NEAR(m.state->base.load(), 0.0, 1e-9);

    // the track's fader and pan
    learner.learn(track, track->controls, "Volume");
    CHECK(learner.handle(cc(7, 50)));
    learner.learn(track, track->controls, "Pan");
    CHECK(learner.handle(cc(10, 50)));
    CHECK(project.midiLinks.size() == 3);
    CHECK(learner.handle(cc(7, 127)) && track->volumeDb == config::MAX_DB);
    CHECK(learner.handle(cc(7, 0)) && track->volumeDb == config::MIN_DB);
    CHECK(learner.handle(cc(10, 0)) && track->pan == -1);
    CHECK(learner.handle(cc(10, 127)) && track->pan == 1);
    CHECK(learner.handle(cc(10, 64)));
    CHECK_NEAR(track->pan, 0.01, 1e-12);
    CHECK(mixerMoves == 5);
    // learning again replaces a parameter's link
    learner.learn(track, track->controls, "Pan");
    CHECK(learner.handle(cc(11, 0)));
    CHECK(project.midiLinks.size() == 3 && learner.linksOf(track->controls.get(), "Pan").size() == 1);
    CHECK(!learner.handle(cc(10, 0)) && learner.handle(cc(11, 0)) && track->pan == -1);
    // one knob may move several parameters
    MidiLink both = project.midiLinks[1];  // (Volume)
    both.cc = 11;
    both.slot = track->controls;
    both.param = "Volume";
    learner.add(both);
    CHECK(project.midiLinks.size() == 3);  // (Volume's link replaced)
    CHECK(learner.handle(cc(11, 127)) && track->pan == 1 && track->volumeDb == config::MAX_DB);
    // a frozen track's plugins are locked (its fader isn't)
    auto frozen = std::make_shared<Clip>();
    track->frozen = frozen;
    double before = fx(eq)->getParam((uint32_t)k);
    CHECK(!learner.handle(cc(74, 127, 2)));
    CHECK_NEAR(fx(eq)->getParam((uint32_t)k), before, 1e-12);
    track->frozen = nullptr;

    // removal: by parameter, by index
    learner.removeLinksOf(track->controls.get(), "Pan");
    CHECK(project.midiLinks.size() == 2 && learner.linksOf(track->controls.get(), "Pan").empty());
    learner.remove(0);
    CHECK(project.midiLinks.size() == 1 && project.midiLinks[0].param == "Volume");
    CHECK(sameThread);
}

// --- saved with the project, read back; older files and projects without links unchanged ---

void testSaving() {
    Project project;
    TrackPtr a = project.addTrack(Kind::Audio);
    a->name = "Drums";
    TrackPtr b = project.addTrack(Kind::Midi);
    b->name = "Keys";
    SlotPtr eq = loaded("builtin:eq"), comp = loaded("builtin:compressor"), master = loaded("builtin:limiter");
    CHECK(eq && comp && master);
    if (!eq || !comp || !master) return;
    b->effects = std::vector<SlotPtr>{eq, comp};
    b->cables = chain({eq, comp});
    project.masterEffects = std::vector<SlotPtr>{master};
    project.masterCables = chain({master});
    project_io::MasterSettings ms;
    Json plainJson = project_io::describe(project, SR, ms);
    CHECK(!plainJson.has("midi_links"));  // (no links: saved as before)
    midi_learn::Learner learner(project);
    learner.learn(b, comp, fx(comp)->params()[1].name);
    learner.handle(cc(21, 0, 0), "Knobs");
    learner.learn(a, a->controls, "Pan");
    learner.handle(cc(10, 0, 15), "Knobs");
    learner.learn(nullptr, master, fx(master)->params()[0].name);
    learner.handle(cc(22, 0, 1), "Knobs");
    CHECK(project.midiLinks.size() == 3);
    std::string path = util::joinPath(scratch, "linked.json"), error;
    CHECK(project_io::saveProject(path, project, SR, ms, error));
    std::string text;
    util::readFile(path, text);
    Json data = Json::parse(text);
    const Json& links = static_cast<const Json&>(data)["midi_links"];
    CHECK(links.size() == 3);
    CHECK(links[size_t(0)]["track"] == Json(1) && links[size_t(0)]["plugin"] == Json(1));
    CHECK(links[size_t(1)]["plugin"] == Json("track"));
    CHECK(links[size_t(2)]["track"] == Json("master"));
    Project loadedProject;
    CHECK(project_io::loadProject(path, loadedProject, SR, ms, error));
    CHECK(loadedProject.midiLinks.size() == 3);
    if (loadedProject.midiLinks.size() == 3) {
        const MidiLink& l0 = loadedProject.midiLinks[0];
        CHECK(l0.track == loadedProject.tracks[1] && l0.slot == loadedProject.tracks[1]->effects[1] &&
              l0.param == fx(comp)->params()[1].name && l0.cc == 21 && l0.channel == 0 && l0.controller == "Knobs");
        const MidiLink& l1 = loadedProject.midiLinks[1];
        CHECK(l1.track == loadedProject.tracks[0] && l1.slot == loadedProject.tracks[0]->controls && l1.param == "Pan" &&
              l1.channel == 15);
        const MidiLink& l2 = loadedProject.midiLinks[2];
        CHECK(!l2.track && l2.slot == loadedProject.masterEffects[0] && l2.cc == 22);
    }
    // they move the loaded project's parameters (its fader here: no plugins loaded)
    midi_learn::Learner again(loadedProject);
    CHECK(again.handle(cc(10, 127, 15)) && loadedProject.tracks[0]->pan == 1);
    CHECK(!again.handle(cc(21, 127, 0)));  // (its compressor isn't loaded: nothing moves)
    // a file without links: none; links naming what isn't there: left out
    data.erase("midi_links");
    CHECK(project_io::writeJson(path, data, error) && project_io::loadProject(path, loadedProject, SR, ms, error));
    CHECK(loadedProject.midiLinks.empty());
    Json bad = Json::parse("[{\"cc\": 5, \"channel\": 0, \"track\": 9, \"plugin\": 0, \"param\": \"x\"},"
                           " {\"cc\": 300, \"channel\": 0, \"track\": 0, \"plugin\": \"track\", \"param\": \"Pan\"},"
                           " {\"cc\": 5, \"channel\": 0, \"track\": 0, \"plugin\": \"track\", \"param\": \"Pan\"}]");
    std::vector<MidiLink> read = project_io::readMidiLinks(bad, *loadedProject.tracks, *loadedProject.masterEffects);
    CHECK(read.size() == 1 && read[0].param == "Pan" && read[0].cc == 5);
    // a link whose track is gone: shown so, moves nothing, not saved (undo may bring the track back)
    project.removeTrack(a);
    CHECK(!midi_learn::present(project, project.midiLinks[1]));
    CHECK(!learner.handle(cc(10, 127, 15)));
    CHECK(project_io::describeMidiLinks(project).size() == 2);
    // the links window: each listed (the gone one said so), removable
    midi_learn::LinksDialog d(nullptr, learner);
    CHECK(d.list->count() == 3 && d.list->item(1).text.find("(gone)") != std::string::npos);
    CHECK(!d.list->item(0).tooltip.empty() && !d.removeButton->toolTip().empty());
    d.list->setCurrentRow(1);
    d.removeSelected();
    CHECK(project.midiLinks.size() == 2 && d.list->count() == 2);
}

// --- the test VST3 plugin's parameter, the menu entries, MIDI input's control hook ---

void testPluginAndInput() {
    Project project;
    TrackPtr track = project.addTrack(Kind::Audio);
    SlotPtr v = loaded(std::string(check::testDir()) + "/TinyTestFx.vst3");
    CHECK(v != nullptr);
    if (!v) return;
    track->effects = std::vector<SlotPtr>{v};
    track->cables = chain({v});
    midi_learn::Learner learner(project);
    midi_learn::setActive(&learner);
    std::vector<std::string> names = midi_learn::parameterNames(*v);
    CHECK(std::find(names.begin(), names.end(), "Gain") != names.end());
    CHECK((midi_learn::parameterNames(*track->controls) == std::vector<std::string>{"Volume", "Pan"}));
    // the menu entries (with tooltips), as a knob's right-click shows them
    ui::Menu menu;
    midi_learn::fillParamMenu(menu, track, v, "Gain");
    CHECK(menu.actions().size() == 1 && menu.actions()[0]->text == "Link to a MIDI controller\xe2\x80\xa6" &&
          !menu.actions()[0]->tooltip.empty());
    menu.actions()[0]->triggered();
    CHECK(learner.waiting());
    // through the MIDI input, as the main window wires it
    audio::Engine engine(project);
    midi_input::MidiInput input(engine, project, [] { return TrackPtr(); }, nullptr);
    input.controlHook = [&](const midi_in::Event& e) { return learner.handle(e, "Knobs"); };
    input.handle(cc(30, 0));
    CHECK(project.midiLinks.size() == 1 && project.midiLinks[0].param == "Gain");
    auto inst = aload(v->instance);
    input.handle(cc(30, 127));
    pump(inst);
    CHECK_NEAR(inst->getParam(100), 1.0, 1e-6);
    input.handle(cc(30, 0));
    pump(inst);
    CHECK_NEAR(inst->getParam(100), 0.0, 1e-6);
    // notes and the pedal still play as before
    input.handle(midi_in::Event::noteOn(60, 100));
    input.handle(midi_in::Event::noteOff(60));
    CHECK(input.log.size() == 2);
    ui::Menu linked;
    midi_learn::fillParamMenu(linked, track, v, "Gain");
    CHECK(linked.actions().size() == 2 && linked.actions()[1]->text.find("CC 30") != std::string::npos);
    linked.actions()[1]->triggered();
    CHECK(project.midiLinks.empty());
    midi_learn::setActive(nullptr);
    ui::Menu none;
    midi_learn::fillParamMenu(none, track, v, "Gain");
    CHECK(none.isEmpty());  // (no learner: not offered)
}

}  // namespace

// a knob of a MIDI controller linked to the fader writes an armed Volume lane while the song plays, as moving
// the fader by hand does (the automation recorder: automation_write.h)
void testWritingAutomation() {
    Project project;
    TrackPtr a = project.addTrack(Kind::Audio);
    auto lane = std::make_shared<Automation>();
    lane->slot = a->controls;
    lane->param = automation::VOLUME;
    lane->armed = true;
    a->automation = std::vector<AutomationPtr>{lane};
    CHECK(automation::armedControlLane(*a, automation::VOLUME) == lane);
    midi_learn::Learner learner(project);
    learner.learn(a, a->controls, automation::VOLUME);
    learner.handle(cc(7, 0), "Knobs");
    CHECK(project.midiLinks.size() == 1);
    double now = 1.0;
    automation::recorder().songTime = [&](double& seconds) {
        seconds = now;
        return true;
    };
    for (int k = 0; k <= 10; k++) {  // turned from 0 up to 127 over half a second of the song
        now = 1.0 + k * 0.05;
        CHECK(learner.handle(cc(7, (int)std::lround(127.0 * k / 10))));
    }
    automation::recorder().releaseAll();
    automation::recorder().songTime = nullptr;
    auto points = lane->points.copy();
    CHECK(points.size() >= 2);
    if (points.size() >= 2) {
        double first = 1e9, last = -1e9;
        for (auto& p : points) first = std::min(first, p.t), last = std::max(last, p.t);
        CHECK(first <= 1.0 + 1e-6 && last >= 1.5 - 1e-6);
        CHECK_NEAR(automation::valueAt(points, 1.5, 0), 1.0, 0.02);
        CHECK(automation::valueAt(points, 1.0, 0) < 0.1);
    }
}

// a knob of the built-in synth: listed under the track's own while it plays its patch; a controller turned
// sets it, and writes its armed lane; a frozen track's stays as it is
void testSynthKnob() {
    using namespace subsynth;
    Project project;
    TrackPtr t = project.addTrack(Kind::Midi);
    t->name = "Lead";
    CHECK((midi_learn::parameterNames(*t->controls, t.get()) == std::vector<std::string>{"Volume", "Pan"}));
    std::atomic_store(&t->synth, PatchPtr(std::make_shared<const Patch>()));
    std::vector<std::string> names = midi_learn::parameterNames(*t->controls, t.get());
    CHECK((int)names.size() == 2 + PARAMS && std::count(names.begin(), names.end(), "Filter 1 Cutoff") == 1);
    midi_learn::Learner learner(project);
    learner.learn(t, t->controls, "Filter 1 Cutoff");
    CHECK(learner.waitingFor() == "Lead \xe2\x80\xba Filter 1 Cutoff");
    learner.handle(cc(74, 0), "Knobs");
    CHECK(project.midiLinks.size() == 1);
    auto lane = std::make_shared<Automation>();
    lane->slot = t->controls, lane->param = "Filter 1 Cutoff", lane->armed = true;
    t->automation = std::vector<AutomationPtr>{lane};
    automation::recorder().songTime = [](double& seconds) { return seconds = 2.0, true; };
    CHECK(learner.handle(cc(74, 127)));
    CHECK(std::atomic_load(&t->synth)->v[CUTOFF] == fromNorm(CUTOFF, 1.0));
    CHECK(automation::recorder().touching(*lane));
    CHECK(learner.handle(cc(74, 0)));
    CHECK_NEAR(std::atomic_load(&t->synth)->v[CUTOFF], fromNorm(CUTOFF, 0.0), 1e-9);
    automation::recorder().releaseAll();
    automation::recorder().songTime = nullptr;
    CHECK(!lane->points.empty());
    PatchPtr before = std::atomic_load(&t->synth);
    std::atomic_store(&t->frozen, std::make_shared<Clip>());
    learner.handle(cc(74, 90));
    CHECK(std::atomic_load(&t->synth) == before);
}

midi_in::Event bend(int value, int channel = 0) {
    midi_in::Event e;
    e.type = midi_in::Event::PitchBend;
    e.channel = (uint8_t)channel;
    e.bend = (int16_t)value;
    return e;
}

// beyond absolute CCs: relative encoders (three codings), 14-bit CCs (learnt from the pair), pitch bend, notes
// (toggle, momentary; the note-off taken too, through MIDI input's hook), a range (inverted too), pick-up
void testControllerKinds() {
    Project project;
    TrackPtr t = project.addTrack(Kind::Audio);
    t->name = "Bass";
    midi_learn::Learner learner(project);
    auto volume = [&] { return automation::controlValue(*t, "Volume"); };
    auto linkOf = [&](const std::string& param) -> MidiLink& { return project.midiLinks[learner.linksOf(t->controls.get(), param)[0]]; };
    // relative encoders: the value moves by the steps sent (1/127 each), whatever coding
    learner.learn(t, t->controls, "Volume");
    CHECK(learner.handle(cc(16, 1)) && project.midiLinks.size() == 1);
    linkOf("Volume").mode = MidiLink::RelativeTwosComplement;
    t->volumeDb = automation::volumeOf(0.5);
    CHECK(learner.handle(cc(16, 3)));  // +3
    CHECK_NEAR(volume(), 0.5 + 3 / 127.0, 0.004);
    CHECK(learner.handle(cc(16, 126)));  // -2
    CHECK_NEAR(volume(), 0.5 + 1 / 127.0, 0.004);
    linkOf("Volume").mode = MidiLink::RelativeBinaryOffset;
    CHECK(learner.handle(cc(16, 60)));  // -4
    CHECK_NEAR(volume(), 0.5 - 3 / 127.0, 0.004);
    linkOf("Volume").mode = MidiLink::RelativeSignBit;
    CHECK(learner.handle(cc(16, 2)) && learner.handle(cc(16, 65)));  // +2, -1
    CHECK_NEAR(volume(), 0.5 - 2 / 127.0, 0.004);
    CHECK(midi_learn::relativeSteps(MidiLink::RelativeSignBit, 70) == -6 &&
          midi_learn::relativeSteps(MidiLink::RelativeBinaryOffset, 64) == 0 &&
          midi_learn::relativeSteps(MidiLink::RelativeTwosComplement, 64) == -64);
    // a range: the knob's travel over half the parameter, upside down
    linkOf("Volume").mode = MidiLink::Absolute;
    linkOf("Volume").minimum = 0.75, linkOf("Volume").maximum = 0.25;
    CHECK(learner.handle(cc(16, 0)));
    CHECK_NEAR(volume(), 0.75, 0.002);
    CHECK(learner.handle(cc(16, 127)));
    CHECK_NEAR(volume(), 0.25, 0.002);

    // 14-bit: CC 1 then CC 33 at once while learning make a 14-bit link; both halves move it
    learner.learn(t, t->controls, "Pan");
    CHECK(learner.handle(cc(1, 64)) && learner.handle(cc(33, 0)));
    CHECK(project.midiLinks.size() == 2 && linkOf("Pan").source == MidiLink::Control14 && linkOf("Pan").cc == 1);
    CHECK(learner.handle(cc(1, 127)) && learner.handle(cc(33, 127)));
    CHECK(t->pan == 1);
    CHECK(learner.handle(cc(1, 64)) && learner.handle(cc(33, 0)));
    CHECK_NEAR(t->pan, 0.0, 0.01);
    CHECK(midi_learn::controlName(linkOf("Pan")).find("14-bit") != std::string::npos);
    // a lone CC 2 stays a 7-bit link (its pair never came)
    learner.learn(t, t->controls, "Pan");
    CHECK(learner.handle(cc(2, 0)) && learner.handle(cc(7, 0)) == false);
    CHECK(linkOf("Pan").source == MidiLink::Control && linkOf("Pan").cc == 2);

    // pitch bend learnt; it sets the whole range
    learner.learn(t, t->controls, "Pan");
    CHECK(learner.handle(bend(8191, 3)));
    CHECK(linkOf("Pan").source == MidiLink::PitchBend && linkOf("Pan").channel == 3);
    CHECK(learner.handle(bend(-8192, 3)) && t->pan == -1);
    CHECK(!learner.handle(bend(0, 4)));  // (another channel)

    // notes, through MIDI input: toggle (the note-off taken too, never played), then momentary
    audio::Engine engine(project);
    midi_input::MidiInput input(engine, project, [] { return TrackPtr(); }, nullptr);
    input.controlHook = [&](const midi_in::Event& e) { return learner.handle(e, "Pads"); };
    learner.learn(t, t->controls, "Pan");
    input.handle(midi_in::Event::noteOn(36, 100, 9));
    input.handle(midi_in::Event::noteOff(36, 9));
    CHECK(input.log.empty() && linkOf("Pan").source == MidiLink::Note && linkOf("Pan").mode == MidiLink::Toggle);
    t->pan = -1;
    input.handle(midi_in::Event::noteOn(36, 100, 9));
    CHECK(t->pan == 1);
    input.handle(midi_in::Event::noteOff(36, 9));
    CHECK(t->pan == 1);
    input.handle(midi_in::Event::noteOn(36, 100, 9));
    CHECK(t->pan == -1);
    linkOf("Pan").mode = MidiLink::Momentary;
    input.handle(midi_in::Event::noteOn(36, 100, 9));
    CHECK(t->pan == 1);
    input.handle(midi_in::Event::noteOff(36, 9));
    CHECK(t->pan == -1);
    input.handle(midi_in::Event::noteOn(37, 100, 9));  // (another note still plays)
    CHECK(input.log.size() == 1);
    CHECK(midi_learn::controlName(linkOf("Pan")).find("Note") != std::string::npos);

    // pick-up: a knob far from the value moves nothing until it reaches it (or passes it)
    MidiLink& v = linkOf("Volume");
    v.minimum = 0, v.maximum = 1;
    CHECK(learner.handle(cc(16, 5)));  // (the knob near the bottom)
    v.pickUp = true;
    t->volumeDb = automation::volumeOf(0.5);
    CHECK(learner.handle(cc(16, 10)));  // (taken, but far away)
    CHECK_NEAR(volume(), 0.5, 0.002);
    CHECK(learner.handle(cc(16, 40)));
    CHECK_NEAR(volume(), 0.5, 0.002);
    CHECK(learner.handle(cc(16, 70)));  // passed it: picked up
    CHECK_NEAR(volume(), 70 / 127.0, 0.002);
    CHECK(learner.handle(cc(16, 20)));  // and follows from then on
    CHECK_NEAR(volume(), 20 / 127.0, 0.002);
    t->volumeDb = automation::volumeOf(0.9);  // moved elsewhere (its fader): to be picked up again
    CHECK(learner.handle(cc(16, 25)));
    CHECK_NEAR(volume(), 0.9, 0.002);
    CHECK(learner.handle(cc(16, 115)));  // (within a step of it)
    CHECK_NEAR(volume(), 115 / 127.0, 0.002);
}

// a controller's button runs a command (the command list's ids); values are sent back to the controller (feedback)
void testCommandsAndFeedback() {
    Project project;
    TrackPtr t = project.addTrack(Kind::Audio);
    midi_learn::Learner learner(project);
    std::vector<std::string> ran;
    learner.runCommand = [&](const std::string& id) { return ran.push_back(id), true; };
    learner.learnCommand("Transport/Play");
    CHECK(learner.waitingFor().find("Play") != std::string::npos);
    CHECK(learner.handle(midi_in::Event::noteOn(40, 100)));
    CHECK(project.midiLinks.size() == 1 && project.midiLinks[0].command == "Transport/Play");
    CHECK(midi_learn::present(project, project.midiLinks[0]));
    CHECK(ran.empty());  // (the learning press doesn't run it)
    CHECK(learner.handle(midi_in::Event::noteOff(40)) && ran.empty());
    CHECK(learner.handle(midi_in::Event::noteOn(40, 100)) && ran.size() == 1 && ran[0] == "Transport/Play");
    // a CC button: runs when pressed (127), not when let go (0) nor held
    learner.learnCommand("Markers/Next marker");
    CHECK(learner.handle(cc(20, 127)) && learner.handle(cc(20, 0)));
    CHECK(learner.handle(cc(20, 127)) && learner.handle(cc(20, 127)) && learner.handle(cc(20, 0)));
    CHECK(ran.size() == 2 && ran[1] == "Markers/Next marker");
    CHECK(midi_learn::targetName(project, project.midiLinks[1]).find("Next marker") != std::string::npos);

    // feedback: the value to the controller's output, when it changes (from anywhere), once
    std::vector<std::pair<std::string, std::vector<uint8_t>>> sent;
    learner.sendMidi = [&](const std::string& port, const std::vector<uint8_t>& bytes) {
        return sent.push_back({port, bytes}), true;
    };
    learner.learn(t, t->controls, "Pan");
    learner.handle(cc(10, 64, 2), "Knobs");
    CHECK(project.midiLinks.back().feedbackPort == "Knobs");  // (by default: the output of the same name)
    sent.clear();
    t->pan = 1;
    learner.sendFeedback();
    CHECK(sent.size() == 1 && sent[0].first == "Knobs" &&
          (sent[0].second == std::vector<uint8_t>{0xB2, 10, 127}));
    learner.sendFeedback();
    CHECK(sent.size() == 1);  // (unchanged: not sent again)
    t->pan = -1;
    learner.sendFeedback();
    CHECK(sent.size() == 2 && sent[1].second[2] == 0);
    project.midiLinks.back().feedbackPort.clear();  // (off)
    t->pan = 0;
    learner.sendFeedback();
    CHECK(sent.size() == 2);
}

// the new settings saved and read back; a link to a command; older links read as absolute CCs
void testSavingKinds() {
    Project project;
    TrackPtr t = project.addTrack(Kind::Audio);
    midi_learn::Learner learner(project);
    MidiLink a;
    a.track = t, a.slot = t->controls, a.param = "Volume", a.cc = 5, a.channel = 1;
    a.source = MidiLink::Control14, a.mode = MidiLink::RelativeBinaryOffset, a.minimum = 0.25, a.maximum = 0.5;
    a.pickUp = true, a.feedbackPort = "Out port";
    learner.add(a);
    MidiLink b;
    b.command = "Edit/Undo", b.source = MidiLink::Note, b.cc = 60, b.mode = MidiLink::Momentary;
    learner.add(b);
    learner.add(b);  // (the same command again: replaced)
    CHECK(project.midiLinks.size() == 2);
    Json saved = project_io::describeMidiLinks(project);
    CHECK(saved.size() == 2);
    std::vector<MidiLink> read = project_io::readMidiLinks(saved, *project.tracks, *project.masterEffects);
    CHECK(read.size() == 2);
    if (read.size() == 2) {
        CHECK(read[0].source == MidiLink::Control14 && read[0].mode == MidiLink::RelativeBinaryOffset &&
              read[0].minimum == 0.25 && read[0].maximum == 0.5 && read[0].pickUp && read[0].feedbackPort == "Out port" &&
              read[0].slot == t->controls);
        CHECK(read[1].command == "Edit/Undo" && read[1].source == MidiLink::Note && read[1].cc == 60 &&
              read[1].mode == MidiLink::Momentary && !read[1].slot);
    }
    Json old = Json::parse("[{\"cc\": 5, \"channel\": 0, \"track\": 0, \"plugin\": \"track\", \"param\": \"Pan\","
                           " \"source\": \"something new\", \"mode\": 99, \"min\": -3}]");
    read = project_io::readMidiLinks(old, *project.tracks, *project.masterEffects);
    CHECK(read.size() == 1 && read[0].source == MidiLink::Control && read[0].mode == MidiLink::Absolute &&
          read[0].minimum == 0 && read[0].maximum == 1 && !read[0].pickUp && read[0].feedbackPort.empty());
    // a plain link saves as before (no new fields)
    project.midiLinks.clear();
    MidiLink plain;
    plain.track = t, plain.slot = t->controls, plain.param = "Pan", plain.cc = 10;
    learner.add(plain);
    Json one = project_io::describeMidiLinks(project).items()[0];
    CHECK(!one.has("source") && !one.has("mode") && !one.has("min") && !one.has("pickup") && !one.has("feedback"));

    // the links window: a link's settings, changed there
    project.midiLinks.push_back(a);
    midi_learn::LinksDialog d(nullptr, learner);
    CHECK(d.list->count() == 2);
    d.list->setCurrentRow(1);
    d.showSelected();
    CHECK(d.source->currentIndex() == (int)MidiLink::Control14 && d.pickUp->isChecked());
    d.mode->setCurrentIndex(d.mode->findData((int)MidiLink::Absolute));
    d.maximum->setValue(100);
    d.pickUp->setChecked(false);
    CHECK(project.midiLinks[1].mode == MidiLink::Absolute && project.midiLinks[1].maximum == 1.0 &&
          !project.midiLinks[1].pickUp);
    // a 7-bit CC offers every mode; a note only the buttons'
    project.midiLinks[1].source = MidiLink::Control;
    d.showSelected();
    CHECK(d.mode->count() == 6 && d.pickUp->isEnabled());
    d.source->setCurrentIndex(d.source->findData((int)MidiLink::Note));
    CHECK(project.midiLinks[1].source == MidiLink::Note && project.midiLinks[1].mode == MidiLink::Toggle);
    CHECK(d.mode->count() == 2 && !d.pickUp->isEnabled() && d.list->currentRow() == 1);
    // its picture (build/ui-samples/midi-learn/links-dialog.png)
    d.showWindow();
    ui::App::get().doLayouts();
    d.update();
    ui::App::get().tick();
    util::makeDirs("build/ui-samples/midi-learn");
    CHECK(savePng("build/ui-samples/midi-learn/links-dialog.png", d.framebuffer()));
    d.hideWindow();
}

int main() {
    scratch = util::absolutePath("build/tests/midi-learn-scratch");
    util::makeDirs(scratch);
    settings::setPath(util::joinPath(scratch, "settings.json"));
    ui::App::get().initHeadless();
    testLearning();
    testSaving();
    testPluginAndInput();
    testWritingAutomation();
    testSynthKnob();
    testControllerKinds();
    testCommandsAndFeedback();
    testSavingKinds();
    TEST_MAIN_END();
}
