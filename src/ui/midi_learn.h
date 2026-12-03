// MIDI learn: a knob (or fader, button…) of a MIDI controller moving a parameter of the program, as
// if it were turned in its window.
//
// LEARNING. Right-click a control → "Link to a MIDI controller…" (a built-in effect's knobs in its
// window; a track's fader and pan, and any parameter of its plugins, from the track's right-click menu;
// a plugin's parameter from its unit's menu in the effects window), then turn a knob on the controller:
// the first control change that arrives links it (the status bar says so meanwhile; Escape cancels).
// A parameter has one link (learning again replaces it); a knob may move several parameters.
//
// MOVING. A linked control change (its number and channel) sets the parameter to value / 127 (0…1 of
// its range). Everything happens on the GUI thread: the MIDI input's thread only queues the events
// (audio/midi_in.cpp), MidiInput::poll() hands them to handle() every frame (MidiInput::controlHook), and
// the parameter is set the way a turn of its knob in its window sets it: Plugin::windowEdit, so the
// plugin's edited() lists it (automation's TweakWatcher, and modulation's base: modulation::userEdited;
// with no window open to ask, the edit is handed to modulation::userEdited here). A track's Volume and
// Pan set its fader and pan knob (Track::volumeDb, pan) as dragging them does. Nothing here runs on, waits
// for, or allocates on the audio thread.
//
// BEYOND KNOBS (MidiLink::Source, Mode). Learning takes the first control change, note (a pad, a button) or pitch
// bend that comes. A control change 0-31 followed at once by its fine half (the number + 32) is a 14-bit control.
// A note toggles the parameter between the link's minimum and maximum (or holds it at maximum while pressed:
// Momentary); its note-off is taken too, so a linked pad never plays. A control change may instead be an endless
// encoder's steps (relative: two's complement 1 = +1, 127 = -1; binary offset 64 = none, 65 = +1; sign bit 65 = -1),
// each 1/127 of the range. Each link moves the parameter over its own range (minimum…maximum, upside down when
// maximum is lower), and an absolute one may wait to "pick up" the parameter: it moves it only once the control
// reaches (or passes) the parameter's value, so nothing jumps; moved elsewhere since, it waits again. A link may run a
// command instead (Options → MIDI controller links… → Link a command…: transport, next marker, undo… any command
// of the command list, commands.h): on each press (a note-on, a control change going to 64 or more).
// FEEDBACK: every frame (sendFeedback) each link's value is sent back to its controller's output (by default the
// output of the input's own name; it must be On in Options → MIDI ports…) when it changed, as the control it came
// from, so motor faders and LED rings show what the parameter does (an absolute control's own moves aren't echoed).
//
// THE LINKS are the project's (Project::midiLinks), saved with it (project_io: by track index, plugin
// and parameter name, only when there are any). Options → "MIDI controller links…" lists them (the
// controller, its control number and channel, what it moves) with Remove, and the selected link's settings.
#pragma once
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "audio/midi_in.h"
#include "model/model.h"
#include "ui/toolkit/controls.h"
#include "ui/toolkit/dialogs.h"
#include "ui/toolkit/menu.h"
namespace plug { class Plugin; }

namespace midi_learn {

// channel mode messages (all sound off, reset, all notes off…): never learnt nor linked
constexpr int FIRST_MODE_CC = 120;

// what a link moves, in words: "Bass › EQ › Gain" ("Master › …", "Bass › Volume")
std::string targetName(const Project& project, const TrackPtr& track, const SlotPtr& slot, const std::string& param);
std::string targetName(const Project& project, const MidiLink& link);
// the controller's knob in words: "CC 74, channel 1 (Keystation 49)"
std::string controlName(const MidiLink& link);
// the track holding a slot (its instrument, rack, effects or controls); null for the master's effects or none
TrackPtr ownerOf(const Project& project, const PluginSlot* slot);
// does the link still name a parameter of the project (its track there, the plugin on it)?
bool present(const Project& project, const MidiLink& link);
// the parameters a link can name for a slot: Volume and Pan for a track's controls (and the knobs of `track`'s
// built-in synth while it plays one: synth/synth_lanes.h names), else the automatable parameters of its loaded
// plugin (by name)
std::vector<std::string> parameterNames(const PluginSlot& slot, const Track* track = nullptr);
// an endless encoder's steps in a relative mode's coding (-64…63; 0 for other modes)
int relativeSteps(MidiLink::Mode mode, int value);
// the modes a source offers, in words, for the links window: [(mode, "Absolute")…]
std::vector<std::pair<MidiLink::Mode, std::string>> modesOf(MidiLink::Source source);

class Learner {
public:
    explicit Learner(Project& project);
    Project& project;

    // --- the GUI's hooks (all optional) ---
    std::function<void(const std::string& text, int ms)> status;     // the status bar
    std::function<bool(const PluginSlot* slot)> windowOpen;          // its window is open (its TweakWatcher asks it)
    std::function<void(const TrackPtr& track)> mixerMoved;           // a track's fader or pan moved: show it
    std::function<void(const SlotPtr& slot)> pluginMoved;            // a plugin's parameter moved (unsaved settings)
    std::function<void()> changed;                                   // links added or removed
    std::function<bool()> inputReady;                                // a MIDI input is chosen (else learning says how)
    std::function<bool(const std::string& id)> runCommand;           // run a command (commands::Registry::run)
    std::function<std::vector<std::string>()> commandIds;            // the commands a button may run (the list's ids)
    // one MIDI message (3 bytes) to the output of that name, now; false: it isn't there (or not On)
    std::function<bool(const std::string& port, const std::vector<uint8_t>& bytes)> sendMidi;
    std::function<std::vector<std::string>()> outputPorts;           // the MIDI outputs' names (feedback's choices)

    // --- learning ---
    // wait for the first control change, note or pitch bend: it will move this parameter (track null: a master effect's)
    void learn(const TrackPtr& track, const SlotPtr& slot, const std::string& param);
    void learnCommand(const std::string& id);  // …or run this command when pressed
    void cancel();  // (Escape) stop waiting
    bool waiting() const { return waiting_.has_value(); }
    std::string waitingFor() const;  // what it waits to link, in words ("" none)

    // --- MIDI (GUI thread) ---
    // an event from the MIDI input: true if it was used here (learnt, or moving links: then it isn't played)
    bool handle(const midi_in::Event& e, const std::string& controller = "");
    // set a link's parameter to `value` (0…1) as if turned in its window; false if it isn't there now
    bool apply(const MidiLink& link, double value);
    // a link's parameter's value now (0…1); -1 when it isn't there (or a command's)
    double currentValue(const MidiLink& link);
    // (every frame) each link's value to its controller's output, when it changed since last sent
    void sendFeedback();

    // --- the links ---
    // the links moving this parameter (indices in project.midiLinks)
    std::vector<size_t> linksOf(const PluginSlot* slot, const std::string& param) const;
    void remove(size_t index);
    void removeLinksOf(const PluginSlot* slot, const std::string& param);
    void add(const MidiLink& link);  // (replacing any link to the same parameter)

private:
    struct Waiting {
        TrackPtr track;
        SlotPtr slot;
        std::string param, command;
    };
    std::optional<Waiting> waiting_;
    struct Pairing {  // a control change 0-31 just learnt: its fine half coming at once makes it 14-bit
        int channel = 0, cc = 0;
        double time = 0;
    };
    std::optional<Pairing> pairing_;
    // where a link's control (at `position`, 0…1; `value` its 7-bit value) puts its parameter now; false: leave it
    bool targetOf(MidiLink& link, double position, int value, bool pressedNow, double& target);
    // the value feedback sends for a link (and, with `bytes`, the messages); -1 none
    int feedbackOf(const MidiLink& link, std::vector<std::vector<uint8_t>>* bytes);
    struct Found {
        std::weak_ptr<plug::Plugin> plugin;
        uint32_t id = 0;
    };
    std::map<std::pair<const PluginSlot*, std::string>, Found> ids_;  // parameters found by name (per plugin)
    bool findParam(const SlotPtr& slot, const std::shared_ptr<plug::Plugin>& inst, const std::string& param,
                   uint32_t& id);
    void say(const std::string& text, int ms);
};

// the program's learner (set by the main window; null: MIDI learn isn't offered)
Learner* active();
void setActive(Learner* learner);

// Menu entries for one parameter: "Link to a MIDI controller…" (and, when linked, which control moves it
// and "Remove the MIDI controller link"); nothing without an active learner. `label`: the first entry's
// text instead of "Link to a MIDI controller…"
void fillParamMenu(ui::Menu& menu, const TrackPtr& track, const SlotPtr& slot, const std::string& param,
                   const std::string& label = "");
// "Link a knob to a MIDI controller…": choose one of the slot's parameters (a list), then learn it
void chooseAndLearn(ui::Window* parent, const TrackPtr& track, const SlotPtr& slot);

// Options → MIDI controller links…: the links (the controller's knob, what it moves), each removable; the selected
// one's source, mode, range, pick-up and feedback output; Link a command… (a button running a command)
class LinksDialog : public ui::Dialog {
public:
    LinksDialog(ui::Window* parent, Learner& learner);
    Learner& learner;
    ui::ListWidget* list;
    ui::Button* removeButton;
    ui::Button* commandButton;
    ui::Label* empty;
    ui::ComboBox* source;    // data: MidiLink::Source
    ui::ComboBox* mode;      // data: MidiLink::Mode
    ui::SpinBox* minimum;    // % of the parameter's range
    ui::SpinBox* maximum;
    ui::CheckBox* pickUp;
    ui::ComboBox* feedback;  // data: the output's name ("" none)
    void fill();             // the list as the project's links are now
    void removeSelected();   // the selected links go
    void showSelected();     // the selected link's settings in the controls below the list (disabled: none)
    void changeSelected();   // …and the controls' settings to it
    void linkCommand();      // choose a command, then wait for the button that runs it
private:
    bool showing_ = false;
};
void showLinks(ui::Window* parent, Learner& learner);

}  // namespace midi_learn
