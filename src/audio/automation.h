// Automation: a plugin parameter, or a track's own volume or pan, following a curve over time
// (model.h's Automation, one lane each under its track), automation.py. No GUI.
//
// A track's volume and pan are automated like a plugin's parameters: their lanes' slot is the track's
// `controls` (model.h), with the parameters "Volume" (0: silence … 1: MAX_DB, the fader's range) and
// "Pan" (0 left, ½ centre, 1 right). The mixer reads them where it applies the fader (mixerValues()),
// gliding across each buffer, so they work on frozen tracks too and, like the fader, aren't part of
// freezes and bounces; while a lane has points it decides, and the fader and knob on the track's row
// show its value as it plays (mixerValues(track, true, engine.heardPos(), sr, …) every frame).
//
// A track's automation lanes belong to its instrument and effects. Parameters are found by name in
// the plugin's parameter list (plugin_audio::Parameter), which is quick even for big synths.
//
// While a plugin's window is open, TweakWatcher notes which parameters you change there (the
// plugin tells the host about each change made with the mouse; the parameter chooser lists the last
// ones first). Several changing at once is a preset being loaded, not a tweak; parameters that
// automation is moving don't count either. While playing, the changes to a parameter whose lane is
// armed ("Write") write its curve (automation_write.h).
//
// While playing (and when rendering), apply() sets each automated parameter to the curve's value
// at the start of every buffer, before the plugin processes it.
//
// DELAY COMPENSATION. Automation keeps time with the sound it changes, as the delay compensation keeps the
// tracks in time: an effect behind plugins with look-ahead gets sound that is late (by plugin_audio::inputLatency),
// so its curve is read that much earlier; the fader and pan, after all the track's effects, are read as late as
// the track's effects make its sound (plugin_audio::trackLatency). Done silently, in playback and renders alike.
//
// A parameter with a few values only (a switch: On / Off; a choice of 3 styles…; its `steps`, from
// the plugin) has a stepped curve: its points take one of those values (snap()), and it holds each
// point's value until the next point, jumping there, rather than sloping through values it can't
// take. A lane without points leaves its parameter alone. While stopped, nothing is set, so a
// plugin's own controls can still be moved.
//
// The GUI calls resolve(project) every frame (cheap when nothing is new): it looks up each lane's
// parameter id in its plugin (Automation::targetPlugin / targetParam / targetSteps / hasTarget).
#pragma once
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "audio/plugin_audio.h"
#include "model/model.h"

namespace automation {

constexpr int RECENT = 10;        // parameters remembered as recently tweaked, per plugin
constexpr int PRESET_CHANGE = 4;  // more parameters than this changing between two looks: a preset was loaded

bool isPlaceholder(const std::string& name);  // placeholders some plugins expose by the thousand

// --- a track's own Volume and Pan (Track::controls); its built-in synth's controls too (synth/synth_lanes.h) ---
constexpr const char* VOLUME = "Volume";
constexpr const char* PAN = "Pan";
double volumeOf(double value);                         // a Volume lane's value (0…1) in dB: MIN_DB … MAX_DB
double panOf(double value);                            // a Pan lane's value (0…1): -1 … 1
double controlValue(const Track& track, const std::string& name);  // the fader's / knob's value now, as 0…1
std::string controlText(const std::string& name, double value);    // "-inf dB", "+1.5 dB"; "C", "30 L"; "1.20 kHz"
// (volume dB, pan) the track plays with at timeline frame `start` (hasStart false: stopped): its fader and
// pan, or their lanes' values while those have points. Any thread, no allocation.
void mixerValues(const Track& track, bool hasStart, int64_t start, int sr, double& volumeDb, double& pan);
// is the track's Volume (or Pan) automated (a lane with points)?
bool controlAutomated(const Track& track, const std::string& name);

// --- MIXER LANES: a track's Mute and sends, and each effect slot's Mix and on / off (FL Studio automates every
// mixer control). No plugin parameter: the mixer plays them, as Volume and Pan, so they work on any effect, loaded
// or not. Mute and the sends are lanes of the track's `controls`; "Slot mix" / "Slot on" are lanes of the effect's
// slot. While a lane has points (or is being written) it decides while playing; stopped, the control's own setting
// does (the Mute button, the send's knob, the effect's Mix and bypass). A send lane names its return
// ("Send: Reverb"), found by name every frame (resolve(): Automation::sendTo), kept when the return is renamed
// (saved under its new name). Mute and Slot on are switches (stepsOf: 1, on at ½ and above). Saved as any lane.
constexpr const char* MUTE = "Mute";
constexpr const char* SEND = "Send: ";        // + the return's name: its level, as Volume's (0…1: MIN_DB … MAX_DB)
constexpr const char* SLOT_MIX = "Slot mix";  // an effect's Mix: 0 dry … 1 wet
constexpr const char* SLOT_ON = "Slot on";    // an effect on (1) or bypassed (0)
bool isSend(const std::string& param);
bool isMixerLane(const Automation& lane);     // the track's own controls, or an effect slot's Mix / on
double volumeValue(double db);                 // a Volume (or send) lane's value for a level in dB (volumeOf's inverse)
double laneValueNow(const Track& track, const Automation& lane);  // a mixer lane's control as it is set now, 0…1
// what a Mute lane says at `start`: -1 nothing (no points, or stopped), 0 heard, 1 muted. Any thread, no allocation.
int muteAt(const Track& track, bool hasStart, int64_t start, int sr);
// the send's lane (points, or being written; null: none). Any thread, no allocation.
const Automation* sendLane(const Track& track, const Send& send);
// the level (dB) a send plays at, at `start`: its lane's, or its own. Any thread, no allocation.
double sendDb(const Track& track, const Send& send, bool hasStart, int64_t start, int sr);
// Each effect slot's Mix and on / off for the buffer at `start` (PluginSlot::automatedMix / automatedOn), from their
// lanes; -1 (its own) without one or while stopped. Audio thread, every buffer (renders too); tracks as apply().
void applySlots(Track& track, bool hasStart, int64_t start, int sr, const plugin_audio::TrackList* tracks = nullptr);

// what a track's automation can belong to: its own volume and pan (`controls`), its instrument (or those
// of its panel), then its effects
std::vector<SlotPtr> pluginsOf(const Track& track);
// the parameters a plugin can automate, in its own order (GUI thread); Parameter::name is the name. A
// `controls` slot has none here: its parameters are VOLUME and PAN (and the synth's lanes, synth_lanes.h).
std::vector<plugin_audio::Parameter> parameters(const PluginSlot& slot);

// Asks a plugin now and then (poll(), GUI thread) which parameters were changed in its window, and
// keeps their names in slot.recent, latest first.
class TweakWatcher {
public:
    TweakWatcher(SlotPtr slot, Project& project);
    std::set<std::string> automated() const;  // names of its parameters that automation moves (curves with points)
    bool poll();  // true if parameters were changed in its window since the last poll
    SlotPtr slot;
    // --- writing automation (automation_write.cpp): a control of a built-in effect's window held and let go,
    // and edits noted at once (poll() notes the others) ---
    void grab(uint32_t id);
    void letGo(uint32_t id);
    void writeEdits(const std::vector<uint32_t>& ids);  // to their armed lanes, while playing

private:
    Project& project_;
    std::vector<std::pair<uint32_t, std::string>> names_;
    const std::string* nameOf(uint32_t id) const;
};

// Drop the lanes of plugins the track no longer has (its volume and pan lanes, those of an instrument
// patch panel it doesn't play now, or of the instrument it played before, stay). True if any were dropped.
bool prune(Track& track);
// Look up the parameter of every lane whose plugin is (newly) loaded (GUI thread, every frame).
void resolve(Project& project);
int stepsOf(const Automation& lane);  // 0: any value; 1: two values, e.g. Off / On
double snap(double value, int steps);  // at the nearest of the parameter's values: k / steps
// The curve's value (0…1) at `seconds`: lines between points (straight, or curved by the first point's
// bend), flat before the first and after the last. A stepped parameter (steps > 0) holds each point's
// value until the next.
double valueAt(const std::vector<AutoPoint>& points, double seconds, int steps = 0);
// The same, walking forwards: `cursor` (0 at first, kept between calls) moves on to the segment holding `seconds`
// without a search (going back searches once). No allocation: the audio thread's (clip_envelope.h).
double valueAt(const std::vector<AutoPoint>& points, double seconds, size_t& cursor, int steps = 0);
// --- curved segments (AutoPoint::bend) ---
constexpr double BEND_CURVE = 6;  // how far a full bend (±1) curves: e^6 ≈ 400 times faster at one end
// How far along (0…1) a segment rising by `rise` (its end's value minus its start's) is at x (0…1 of its
// time) with `bend`: x itself for no bend; bend > 0 above the straight line, < 0 below; 0 and 1 exact.
double bendShape(double x, double bend, double rise);
// A point added on the curve at `seconds` (between two points: the curve is unchanged, its bend shared
// between the two halves). Nothing changes at or outside the points.
void splitAt(std::vector<AutoPoint>& points, double seconds);
// Set the track's automated plugin parameters to their values at timeline frame `start` (audio thread,
// or the main thread when rendering). Volume and pan lanes are left to the mixer (mixerValues()).
// tracks (the project's, a snapshot): each effect's curve read as late as the sound reaching it (DELAY
// COMPENSATION above); null: at `start`.
void apply(Track& track, int64_t start, int sr, const plugin_audio::TrackList* tracks = nullptr);

}  // namespace automation
