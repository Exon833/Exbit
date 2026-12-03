// MIDI learn: a MIDI controller's knobs moving the program's parameters (midi_learn.h).
#include "ui/midi_learn.h"

#include <algorithm>
#include <cmath>

#include "audio/automation.h"
#include "audio/automation_write.h"
#include "audio/modulation.h"
#include "audio/plugin_audio.h"
#include "audio/synth/synth_lanes.h"
#include "core/util.h"
#include "plugins/plugin.h"
#include "ui/synth_dialog.h"
#include "ui/toolkit/layout.h"

namespace midi_learn {

namespace {
Learner* gActive = nullptr;
const char* ARROW = " \xe2\x80\xba ";  // " › "
}  // namespace

Learner* active() { return gActive; }
void setActive(Learner* learner) { gActive = learner; }

// --- names ---------------------------------------------------------------------------------------

TrackPtr ownerOf(const Project& project, const PluginSlot* slot) {
    if (!slot) return nullptr;
    for (auto& t : project.tracks) {
        if (t->controls.get() == slot || t->instrument.get() == slot) return t;
        for (auto& s : t->rack)
            if (s.get() == slot) return t;
        for (auto& s : t->effects)
            if (s.get() == slot) return t;
    }
    return nullptr;
}

std::string targetName(const Project& project, const TrackPtr& track, const SlotPtr& slot, const std::string& param) {
    (void)project;
    std::string where = track ? track->name : std::string("Master");
    if (slot && slot->isControls()) return where + ARROW + param;
    return where + ARROW + (slot ? slot->name : std::string("?")) + ARROW + param;
}

// a command's id in words: "Transport/Play" → "Command › Transport › Play"
static std::string commandName(const std::string& id) {
    std::string out = "Command";
    for (auto& part : util::split(id, '/')) out += ARROW + part;
    return out;
}

std::string targetName(const Project& project, const MidiLink& link) {
    if (!link.command.empty()) return commandName(link.command);
    return targetName(project, link.track, link.slot, link.param);
}

std::string controlName(const MidiLink& link) {
    std::string s;
    switch (link.source) {
    case MidiLink::Control14: s = "CC " + std::to_string(link.cc) + "/" + std::to_string(link.cc + 32) + " (14-bit)"; break;
    case MidiLink::Note: s = "Note " + std::to_string(link.cc); break;
    case MidiLink::PitchBend: s = "Pitch bend"; break;
    default: s = "CC " + std::to_string(link.cc);
    }
    s += ", channel " + std::to_string(link.channel + 1);
    if (!link.controller.empty()) s += " (" + link.controller + ")";
    return s;
}

int relativeSteps(MidiLink::Mode mode, int value) {
    value &= 127;
    switch (mode) {
    case MidiLink::RelativeTwosComplement: return value < 64 ? value : value - 128;
    case MidiLink::RelativeBinaryOffset: return value - 64;
    case MidiLink::RelativeSignBit: return value & 64 ? -(value & 63) : value;
    default: return 0;
    }
}

std::vector<std::pair<MidiLink::Mode, std::string>> modesOf(MidiLink::Source source) {
    if (source == MidiLink::Note) return {{MidiLink::Toggle, "Toggle"}, {MidiLink::Momentary, "Momentary (while held)"}};
    if (source != MidiLink::Control) return {{MidiLink::Absolute, "Absolute"}};
    return {{MidiLink::Absolute, "Absolute"},
            {MidiLink::RelativeTwosComplement, "Relative (two's complement: 1 up, 127 down)"},
            {MidiLink::RelativeBinaryOffset, "Relative (binary offset: 65 up, 63 down)"},
            {MidiLink::RelativeSignBit, "Relative (sign bit: 1 up, 65 down)"},
            {MidiLink::Toggle, "Toggle (a button)"},
            {MidiLink::Momentary, "Momentary (a button, while held)"}};
}

bool present(const Project& project, const MidiLink& link) {
    if (!link.command.empty()) return true;
    if (!link.slot) return false;
    if (!link.track) return project.masterEffects.contains(link.slot);
    if (!project.tracks.contains(link.track)) return false;
    const Track& t = *link.track;
    return link.slot == t.controls || (t.instrument && link.slot == t.instrument) || t.rack.contains(link.slot) ||
           t.effects.contains(link.slot);
}

std::vector<std::string> parameterNames(const PluginSlot& slot, const Track* track) {
    if (slot.isControls()) {
        std::vector<std::string> names{automation::VOLUME, automation::PAN};
        if (track && subsynth::plays(*track))
            for (int p = 0; p < subsynth::PARAMS; p++) names.push_back(subsynth::laneName(p));
        return names;
    }
    std::vector<std::string> out;
    for (auto& p : automation::parameters(slot)) out.push_back(p.name);
    return out;
}

// --- the learner ---------------------------------------------------------------------------------

Learner::Learner(Project& p) : project(p) {}

void Learner::say(const std::string& text, int ms) {
    if (status) status(text, ms);
}

void Learner::learn(const TrackPtr& track, const SlotPtr& slot, const std::string& param) {
    if (!slot || param.empty()) return;
    waiting_ = Waiting{track, slot, param};
    std::string text = "Turn a knob on your MIDI controller to link it to " + targetName(project, track, slot, param) +
                       " (Esc cancels)";
    if (inputReady && !inputReady()) text += ". No MIDI input is chosen yet: Options \xe2\x86\x92 MIDI input\xe2\x80\xa6";
    say(text, 0);
}

void Learner::learnCommand(const std::string& id) {
    if (id.empty()) return;
    waiting_ = Waiting{nullptr, nullptr, "", id};
    std::string text = "Press a button or pad on your MIDI controller to run " + commandName(id) + " with it (Esc cancels)";
    if (inputReady && !inputReady()) text += ". No MIDI input is chosen yet: Options \xe2\x86\x92 MIDI input\xe2\x80\xa6";
    say(text, 0);
}

void Learner::cancel() {
    if (!waiting_) return;
    waiting_.reset();
    say("Linking to a MIDI controller cancelled", 2500);
}

std::string Learner::waitingFor() const {
    if (waiting_ && !waiting_->command.empty()) return commandName(waiting_->command);
    return waiting_ ? targetName(project, waiting_->track, waiting_->slot, waiting_->param) : std::string();
}

bool Learner::handle(const midi_in::Event& e, const std::string& controller) {
    bool control = e.type == midi_in::Event::Control && e.data1 < FIRST_MODE_CC;
    bool note = e.isNote(), bend = e.type == midi_in::Event::PitchBend;
    if (!control && !note && !bend) return false;
    int channel = e.channel & 15, value = std::max(0, std::min(127, (int)e.data2));
    if (waiting_ && e.type != midi_in::Event::NoteOff) {  // (a note-off: of a note held before learning)
        Waiting w = *waiting_;
        waiting_.reset();
        MidiLink link;
        link.controller = controller;
        link.feedbackPort = controller;  // (the output of the input's name: sent there only while it is On)
        link.channel = channel;
        link.source = control ? MidiLink::Control : note ? MidiLink::Note : MidiLink::PitchBend;
        if (note) link.mode = MidiLink::Toggle;
        link.cc = bend ? 0 : e.data1 & 127;
        link.pressed = !control || value >= 64;  // (the press that learnt it runs nothing)
        link.track = w.track;
        link.slot = w.slot;
        link.param = w.param;
        link.command = w.command;
        if (!present(project, link)) {
            say("Not linked: " + targetName(project, link) + " is gone", 4000);
            return true;
        }
        add(link);
        if (control && link.cc < 32) pairing_ = Pairing{channel, link.cc, e.time};
        say(controlName(link) + (link.command.empty() ? " now moves " : " now runs ") + targetName(project, link), 5000);
        return true;
    }
    if (control && pairing_ && e.data1 == pairing_->cc + 32 && channel == pairing_->channel && e.time - pairing_->time <= 0.5) {
        // the fine half of the control just learnt: a 14-bit control
        for (MidiLink& link : project.midiLinks)
            if (link.source == MidiLink::Control && link.cc == pairing_->cc && link.channel == channel)
                link.source = MidiLink::Control14;
        util::debugf("midi learn: CC %d/%d on channel %d is a 14-bit control\n", pairing_->cc, pairing_->cc + 32, channel + 1);
        pairing_.reset();
        if (changed) changed();
        return true;
    }
    bool used = false;
    std::vector<std::string> commands;  // (run once the links are done with: a command may replace them all)
    for (size_t i = 0; i < project.midiLinks.size(); i++) {
        MidiLink& link = project.midiLinks[i];
        if (link.channel != channel) continue;
        double position = 0;  // where the control is, 0…1
        if (link.source == MidiLink::Control && control && e.data1 == link.cc) {
            position = value / 127.0;
        } else if (link.source == MidiLink::Control14 && control && (e.data1 == link.cc || e.data1 == link.cc + 32)) {
            if (e.data1 == link.cc) link.coarse = value;  // (a coarse half alone: its fine half 0, as the MIDI spec has it)
            position = ((link.coarse << 7) | (e.data1 == link.cc ? 0 : value)) / 16383.0;
        } else if (link.source == MidiLink::Note && note && e.data1 == link.cc) {
            position = e.type == midi_in::Event::NoteOn ? 1 : 0;
        } else if (link.source == MidiLink::PitchBend && bend) {
            position = (e.bend + 8192) / 16383.0;
        } else {
            continue;
        }
        bool wasPressed = link.pressed;
        link.pressed = position >= 0.5;
        bool pressedNow = link.pressed && !wasPressed;
        if (!link.command.empty()) {
            if (pressedNow) commands.push_back(link.command);
            used = true;
            continue;
        }
        if (!present(project, link)) continue;
        double target = 0;
        if (!targetOf(link, position, value, pressedNow, target)) {
            used = true;  // (taken, but it moves nothing now: not yet picked up, a button let go)
            continue;
        }
        MidiLink moved = link;  // (applying may call back into the GUI)
        if (!apply(moved, target)) continue;
        used = true;
        if (i < project.midiLinks.size()) {
            MidiLink& after = project.midiLinks[i];
            after.lastApplied = currentValue(after);
            if (after.mode == MidiLink::Absolute) after.lastSent = feedbackOf(after, nullptr);  // (its own move: not echoed)
        }
    }
    for (const std::string& id : commands) {
        util::debugf("midi learn: running %s\n", id.c_str());
        if (!runCommand || !runCommand(id)) say("Couldn't run " + commandName(id) + " (not there now)", 3000);
    }
    return used;
}

bool Learner::targetOf(MidiLink& link, double position, int value, bool pressedNow, double& target) {
    double current = currentValue(link), span = link.maximum - link.minimum;
    double at = current < 0 || span == 0 ? 0 : (current - link.minimum) / span;  // the parameter, in the control's travel
    MidiLink::Mode mode = link.mode;
    bool relative = mode >= MidiLink::RelativeTwosComplement && mode <= MidiLink::RelativeSignBit;
    if (link.source == MidiLink::Note && mode != MidiLink::Momentary) mode = MidiLink::Toggle;  // (fallback: a note is a button)
    if (link.source != MidiLink::Control && relative) mode = MidiLink::Absolute;  // (only 7-bit CCs are encoders)
    double x = position;
    if (mode == MidiLink::Toggle) {
        if (!pressedNow) return false;
        x = at >= 0.5 ? 0 : 1;
    } else if (mode == MidiLink::Momentary) {
        x = link.pressed ? 1 : 0;
    } else if (mode != MidiLink::Absolute) {
        x = std::max(0.0, std::min(1.0, at + relativeSteps(mode, value) / 127.0));
    } else if (link.pickUp && current >= 0) {
        if (link.lastApplied >= 0 && std::fabs(current - link.lastApplied) > 1e-6) link.pickedUp = false;  // (moved elsewhere)
        bool reached = std::fabs(position - at) <= 1.5 / 127 ||
                       (link.lastPosition >= 0 && (link.lastPosition - at) * (position - at) <= 0);  // (or passed)
        link.lastPosition = position;
        if (!link.pickedUp && !reached) return false;
        link.pickedUp = true;
    }
    link.lastPosition = position;
    target = link.minimum + x * span;
    return true;
}

double Learner::currentValue(const MidiLink& link) {
    if (!link.command.empty() || !present(project, link)) return -1;
    if (link.slot->isControls()) return link.track ? automation::controlValue(*link.track, link.param) : -1;
    auto inst = aload(link.slot->instance);
    uint32_t id = 0;
    if (!inst || !plugin_audio::usable(link.slot) || !findParam(link.slot, inst, link.param, id)) return -1;
    return inst->getParam(id);
}

int Learner::feedbackOf(const MidiLink& link, std::vector<std::vector<uint8_t>>* bytes) {
    double current = currentValue(link), span = link.maximum - link.minimum;
    if (current < 0) return -1;
    double x = span == 0 ? 0 : std::max(0.0, std::min(1.0, (current - link.minimum) / span));
    uint8_t channel = (uint8_t)(link.channel & 15), number = (uint8_t)(link.cc & 127);
    int value;
    std::vector<std::vector<uint8_t>> messages;
    switch (link.source) {
    case MidiLink::Control14:
        value = (int)std::lround(x * 16383);
        messages = {{(uint8_t)(0xB0 | channel), number, (uint8_t)(value >> 7)},
                    {(uint8_t)(0xB0 | channel), (uint8_t)(number + 32), (uint8_t)(value & 127)}};
        break;
    case MidiLink::PitchBend:
        value = (int)std::lround(x * 16383);
        messages = {{(uint8_t)(0xE0 | channel), (uint8_t)(value & 127), (uint8_t)(value >> 7)}};
        break;
    case MidiLink::Note:  // (a pad's light: on at the top half)
        value = x >= 0.5 ? 127 : 0;
        messages = {{(uint8_t)(0x90 | channel), number, (uint8_t)value}};
        break;
    default:
        value = (int)std::lround(x * 127);
        messages = {{(uint8_t)(0xB0 | channel), number, (uint8_t)value}};
    }
    if (bytes) *bytes = std::move(messages);
    return value;
}

void Learner::sendFeedback() {
    if (!sendMidi) return;
    for (size_t i = 0; i < project.midiLinks.size(); i++) {
        MidiLink& link = project.midiLinks[i];
        if (link.feedbackPort.empty() || !link.command.empty()) continue;
        std::vector<std::vector<uint8_t>> messages;
        int value = feedbackOf(link, &messages);
        if (value < 0 || value == link.lastSent) continue;
        link.lastSent = value;
        std::string port = link.feedbackPort;
        for (auto& message : messages) sendMidi(port, message);
    }
}

bool Learner::findParam(const SlotPtr& slot, const std::shared_ptr<plug::Plugin>& inst, const std::string& param,
                        uint32_t& id) {
    auto key = std::make_pair(slot.get(), param);
    auto it = ids_.find(key);
    if (it != ids_.end() && it->second.plugin.lock() == inst) {
        id = it->second.id;
        return true;
    }
    for (auto& p : automation::parameters(*slot))
        if (p.name == param) {
            ids_[key] = Found{inst, p.id};
            id = p.id;
            return true;
        }
    return false;
}

bool Learner::apply(const MidiLink& link, double value) {
    if (!present(project, link)) return false;
    value = std::max(0.0, std::min(1.0, value));
    if (link.slot->isControls()) {  // a track's fader and pan, as dragging them sets them
        if (!link.track) return false;
        if (link.param == automation::VOLUME) {
            link.track->volumeDb = std::round(automation::volumeOf(value) * 10) / 10;  // (0.1 dB steps)
        } else if (link.param == automation::PAN) {
            link.track->pan = std::round(automation::panOf(value) * 100) / 100;  // (as the knob rounds it)
        } else if (int knob = subsynth::laneOf(link.param); knob >= 0 && knob < subsynth::PARAMS) {
            // a knob of its built-in synth, as turning it in its window sets it (the window shows it)
            subsynth::PatchPtr patch = std::atomic_load(&link.track->synth);
            if (!patch || std::atomic_load(&link.track->frozen)) return false;
            if (patch->v[knob] != subsynth::fromNorm(knob, value)) {
                auto moved = std::make_shared<subsynth::Patch>(*patch);
                moved->v[knob] = subsynth::fromNorm(knob, value);
                std::atomic_store(&link.track->synth, subsynth::PatchPtr(moved));
                if (auto* window = synth_dialog::openFor(link.track.get())) window->reload();
            }
        } else {
            return false;
        }
        if (mixerMoved && subsynth::laneOf(link.param) < 0) mixerMoved(link.track);
        // (an armed lane of it writes the movement: automation_write.h; a turn of the knob is a touch ending when
        // the turning stops)
        if (AutomationPtr lane = automation::armedControlLane(*link.track, link.param))
            automation::recorder().move(lane, value);
        return true;
    }
    if (link.track && std::atomic_load(&link.track->frozen)) return false;  // (its plugins are locked)
    auto inst = aload(link.slot->instance);
    if (!inst || !plugin_audio::usable(link.slot)) return false;
    uint32_t id = 0;
    if (!findParam(link.slot, inst, link.param, id)) return false;
    inst->windowEdit(id, value);  // (as a turn of its knob in its window: edited() lists it)
    if (!windowOpen || !windowOpen(link.slot.get())) {
        // no window open, so no TweakWatcher asks the plugin: modulation's base follows here
        std::vector<uint32_t> edited = inst->edited();
        modulation::userEdited(project, link.slot.get(), edited);
        // …and an armed lane of it writes the movement (with the window open, its TweakWatcher does)
        if (AutomationPtr lane = automation::armedLane(project, link.slot.get(), link.param))
            automation::recorder().move(lane, value);
    }
    if (pluginMoved) pluginMoved(link.slot);
    return true;
}

std::vector<size_t> Learner::linksOf(const PluginSlot* slot, const std::string& param) const {
    std::vector<size_t> out;
    for (size_t i = 0; i < project.midiLinks.size(); i++)
        if (project.midiLinks[i].slot.get() == slot && project.midiLinks[i].param == param) out.push_back(i);
    return out;
}

void Learner::remove(size_t index) {
    if (index >= project.midiLinks.size()) return;
    project.midiLinks.erase(project.midiLinks.begin() + (long)index);
    if (changed) changed();
}

void Learner::removeLinksOf(const PluginSlot* slot, const std::string& param) {
    auto& links = project.midiLinks;
    size_t before = links.size();
    links.erase(std::remove_if(links.begin(), links.end(),
                               [&](const MidiLink& l) { return l.slot.get() == slot && l.param == param; }),
                links.end());
    if (links.size() != before && changed) changed();
}

void Learner::add(const MidiLink& link) {
    auto& links = project.midiLinks;
    links.erase(std::remove_if(links.begin(), links.end(),
                               [&](const MidiLink& l) {
                                   return l.slot == link.slot && l.param == link.param && l.command == link.command;
                               }),
                links.end());
    links.push_back(link);
    if (changed) changed();
}

// --- menus ---------------------------------------------------------------------------------------

void fillParamMenu(ui::Menu& menu, const TrackPtr& track, const SlotPtr& slot, const std::string& param,
                   const std::string& label) {
    Learner* learner = active();
    if (!learner || !slot || param.empty()) return;
    std::string target = targetName(learner->project, track, slot, param);
    ui::Action* a = menu.addAction(label.empty() ? "Link to a MIDI controller\xe2\x80\xa6" : label, [track, slot, param] {
        if (Learner* l = active()) l->learn(track, slot, param);
    });
    a->tooltip = "Then turn a knob on your MIDI controller: it moves " + target + " from then on (Esc cancels)";
    std::vector<size_t> links = learner->linksOf(slot.get(), param);
    if (!links.empty()) {
        const MidiLink& link = learner->project.midiLinks[links[0]];
        ui::Action* r = menu.addAction("Remove the MIDI controller link (" + controlName(link) + ")", [slot, param] {
            if (Learner* l = active()) l->removeLinksOf(slot.get(), param);
        });
        r->tooltip = "The controller's knob no longer moves " + target;
    }
}

void chooseAndLearn(ui::Window* parent, const TrackPtr& track, const SlotPtr& slot) {
    Learner* learner = active();
    if (!learner || !slot) return;
    std::vector<std::string> names = parameterNames(*slot, track.get());
    if (names.empty()) {
        ui::msg::information(parent, "Link to a MIDI controller",
                             slot->name + " has no parameters to link (is it loaded?).");
        return;
    }
    std::vector<std::string> shown = names;
    for (auto& n : shown)
        if (!learner->linksOf(slot.get(), n).empty()) n += "   (linked)";
    int index = 0;
    std::string where = slot->isControls() ? (track ? track->name : std::string()) : slot->name;
    if (!ui::getItem(parent, "Link to a MIDI controller",
                     "The parameter of " + where + " to move with a knob of your MIDI controller:", shown, index))
        return;
    if (index < 0 || index >= (int)names.size()) return;
    if (Learner* l = active()) l->learn(track, slot, names[index]);
}

// --- Options → MIDI controller links… -------------------------------------------------------------

LinksDialog::LinksDialog(ui::Window* parent, Learner& l)
    : ui::Dialog(parent, "MIDI controller links", 600, 520), learner(l) {
    setStyleType("LinksDialog");
    ui::VBox* col = ui::styleRoom(ui::vbox(this, 12, 8), computedStyle());
    auto* intro = add<ui::Label>(
        "Knobs, faders, pads and buttons of your MIDI controller and what each moves or runs. To link one, right-click "
        "a knob (an effect's, in its window) or a track's row (its fader, pan or a plugin's parameter) and choose "
        "\xe2\x80\x9cLink to a MIDI controller\xe2\x80\xa6\xe2\x80\x9d, then move the control.");
    intro->setWordWrap(true);
    col->addWidget(intro);
    list = add<ui::ListWidget>();
    list->setMultiSelection(true);
    list->setToolTip("Each link: the controller's control (its number and channel), then what it moves or runs");
    col->addWidget(list, 1);
    empty = add<ui::Label>("No links yet.");
    empty->setProperty("hint", "true");  // (the skin's hint colour: Label.hint)
    col->addWidget(empty);
    // the selected link's settings
    auto settings = std::make_unique<ui::FormLayout>();
    ui::FormLayout* form = settings.get();
    col->addLayout(std::move(settings));
    source = add<ui::ComboBox>();
    for (auto& [kind, text] : std::vector<std::pair<MidiLink::Source, std::string>>{
             {MidiLink::Control, "Control change (CC)"}, {MidiLink::Control14, "14-bit control change (CC n and n+32)"},
             {MidiLink::Note, "Note (a pad or button)"}, {MidiLink::PitchBend, "Pitch bend"}})
        source->addItem(text, (int)kind);
    source->setToolTip("What the controller sends for this control (found when learning; change it if it guessed wrong)");
    form->addRow("Sends", source);
    mode = add<ui::ComboBox>();
    mode->setToolTip("Absolute: the knob's position sets the value. Relative: an endless encoder's steps move it (try "
                     "each coding until it turns smoothly). Toggle and Momentary: a button");
    form->addRow("Mode", mode);
    auto range = std::make_unique<ui::HBox>();
    minimum = add<ui::SpinBox>();
    maximum = add<ui::SpinBox>();
    for (ui::SpinBox* box : {minimum, maximum}) {
        box->setRange(0, 100);
        box->setSuffix(" %");
        box->setKeyboardTracking(false);
        if (box == maximum) range->addWidget(add<ui::Label>("to"));  // ("25 % to 100 %")
        range->addWidget(box);
    }
    minimum->setToolTip("Where the parameter is with the control all the way down (% of its range)");
    maximum->setToolTip("…and all the way up (lower than the minimum: the control works upside down)");
    range->addStretch(1);
    form->addRow("Range", std::move(range));
    pickUp = add<ui::CheckBox>("Pick up: move the parameter only once the control reaches its value");
    pickUp->setToolTip("For knobs and faders that aren't where the parameter is: nothing jumps when you touch them");
    form->addRow(nullptr, pickUp);
    feedback = add<ui::ComboBox>();
    feedback->setToolTip("The value is sent back to this MIDI output when it changes (motor faders, LED rings, pad "
                         "lights); the output must be On in Options \xe2\x86\x92 MIDI ports\xe2\x80\xa6");
    form->addRow("Feedback to", feedback);
    auto row = std::make_unique<ui::HBox>();
    commandButton = add<ui::Button>("Link a command\xe2\x80\xa6");
    commandButton->setToolTip("Choose a command (play, record, next marker, undo\xe2\x80\xa6), then press a button or pad "
                              "on your controller: it runs the command from then on");
    commandButton->clicked.connect([this] { linkCommand(); });
    row->addWidget(commandButton);
    removeButton = add<ui::Button>("Remove");
    removeButton->setToolTip("The selected links go: their controls no longer move or run anything");
    removeButton->clicked.connect([this] { removeSelected(); });
    row->addWidget(removeButton);
    row->addStretch(1);
    auto* close = add<ui::Button>("Close");
    close->setToolTip("Close this window (the links stay)");
    close->clicked.connect([this] { accept(); });
    row->addWidget(close);
    col->addLayout(std::move(row));
    list->currentRowChanged.connect([this](int) { showSelected(); });
    list->itemClicked.connect([this](int) { showSelected(); });
    source->currentIndexChanged.connect([this](int) { changeSelected(); });
    mode->currentIndexChanged.connect([this](int) { changeSelected(); });
    minimum->valueChanged.connect([this](double) { changeSelected(); });
    maximum->valueChanged.connect([this](double) { changeSelected(); });
    pickUp->toggled.connect([this](bool) { changeSelected(); });
    feedback->currentIndexChanged.connect([this](int) { changeSelected(); });
    fill();
}

void LinksDialog::fill() {
    list->clear();
    for (size_t i = 0; i < learner.project.midiLinks.size(); i++) {
        const MidiLink& link = learner.project.midiLinks[i];
        ui::ListWidget::Item item;
        bool there = present(learner.project, link);
        item.text = controlName(link) + "  \xe2\x86\x92  " + targetName(learner.project, link) +
                    (there ? std::string() : "   (gone)");
        item.data = std::to_string(i);
        item.tooltip = !there ? "Its track or plugin was removed (undo may bring it back); it moves nothing now"
                       : link.command.empty() ? "Moving this control moves " + targetName(learner.project, link)
                                              : "Pressing this button runs " + targetName(learner.project, link);
        list->addItem(item);
    }
    empty->setVisible(list->count() == 0);
    showSelected();
}

void LinksDialog::showSelected() {
    int row = list->currentRow();
    bool one = row >= 0 && row < (int)learner.project.midiLinks.size();
    removeButton->setEnabled(!list->selectedRows().empty() || one);
    showing_ = true;  // (the controls set here change nothing)
    MidiLink none;
    const MidiLink& link = one ? learner.project.midiLinks[row] : none;
    bool parameter = one && link.command.empty();
    source->setCurrentIndexSilently(std::max(0, source->findData((int)link.source)));
    mode->clear();
    for (auto& [kind, text] : modesOf(link.source)) mode->addItem(text, (int)kind);
    mode->setCurrentIndexSilently(std::max(0, mode->findData((int)link.mode)));
    minimum->setValueSilently(std::round(link.minimum * 100));
    maximum->setValueSilently(std::round(link.maximum * 100));
    pickUp->setCheckedSilently(link.pickUp);
    feedback->clear();
    feedback->addItem("None", "");
    std::vector<std::string> outputs = learner.outputPorts ? learner.outputPorts() : std::vector<std::string>();
    if (!link.feedbackPort.empty() && std::find(outputs.begin(), outputs.end(), link.feedbackPort) == outputs.end())
        outputs.push_back(link.feedbackPort);  // (not there now: kept)
    for (auto& name : outputs) feedback->addItem(name, name);
    feedback->setCurrentIndexSilently(std::max(0, feedback->findData(link.feedbackPort)));
    source->setEnabled(one);
    for (ui::Widget* w : std::vector<ui::Widget*>{mode, minimum, maximum, feedback}) w->setEnabled(parameter);
    pickUp->setEnabled(parameter && link.mode == MidiLink::Absolute && link.source != MidiLink::Note);
    showing_ = false;
}

void LinksDialog::changeSelected() {
    int row = list->currentRow();
    if (showing_ || row < 0 || row >= (int)learner.project.midiLinks.size()) return;
    MidiLink& link = learner.project.midiLinks[row];
    auto source_ = (MidiLink::Source)source->currentDataInt(MidiLink::Control);
    auto mode_ = (MidiLink::Mode)mode->currentDataInt(MidiLink::Absolute);
    if (source_ != link.source) mode_ = modesOf(source_)[0].first;  // (another source: its first mode)
    link.source = source_;
    link.mode = mode_;
    link.minimum = minimum->value() / 100;
    link.maximum = maximum->value() / 100;
    link.pickUp = pickUp->isChecked();
    link.feedbackPort = feedback->currentData();
    link.pickedUp = false, link.lastSent = -1;  // (picked up afresh; the value sent again)
    util::debugf("midi learn: %s set to source %d, mode %d, %.2f-%.2f, pick-up %d, feedback \"%s\"\n",
                 controlName(link).c_str(), (int)link.source, (int)link.mode, link.minimum, link.maximum,
                 (int)link.pickUp, link.feedbackPort.c_str());
    if (learner.changed) learner.changed();
    fill();  // (its row says the new source)
    list->setCurrentRow(row);
    showSelected();
}

void LinksDialog::linkCommand() {
    std::vector<std::string> ids = learner.commandIds ? learner.commandIds() : std::vector<std::string>();
    if (ids.empty()) {
        ui::msg::information(this, "Link a command", "There are no commands to link here.");
        return;
    }
    int index = 0;
    if (!ui::getItem(this, "Link a command", "The command a button or pad of your MIDI controller runs:", ids, index) ||
        index < 0 || index >= (int)ids.size())
        return;
    accept();  // (then the button is pressed: the status bar says so)
    learner.learnCommand(ids[index]);
}

void LinksDialog::removeSelected() {
    std::vector<int> rows = list->selectedRows();
    if (rows.empty() && list->currentRow() >= 0) rows.push_back(list->currentRow());
    std::sort(rows.rbegin(), rows.rend());  // (from the end: the indices before stay valid)
    for (int r : rows)
        if (r >= 0 && r < (int)learner.project.midiLinks.size()) learner.remove((size_t)r);
    fill();
}

void showLinks(ui::Window* parent, Learner& learner) {
    LinksDialog d(parent, learner);
    d.exec();
}

}  // namespace midi_learn
