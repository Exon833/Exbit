// The MIDI editor's note tools (Tools ▾, ui/note_tools_panel.h), as pure transforms of a clip's notes: strum,
// arpeggiate, chop, flam, legato, quantize, humanize, velocity shape, reverse, invert and stretch; the generators
// Rhythm, Euclidean, Seed, Shape, Stacks and Riff (new notes, seeded: the same seed, the same notes, on the scale);
// Select (which notes match); and the commands split, join, remove overlaps and rotate. No GUI code: the editor
// previews a Result (drawn ghosted, never put in the clip) and applies it as one edit (one undo step).
//
// Each works on `targets` (indexes into `notes`: the selected notes, or all of them) and leaves the others as
// they are. Times are note time in seconds (0: the clip's notes start). Nothing ever starts before 0, and no
// note is made shorter than MIN_LEN. Notes starting within CHORD_S of each other are a chord (strum, arpeggiate).
// A generator writes across [fromS, toS) and replaces its targets (the selected notes: none, it only adds); the
// notes it makes have `from` -1 in the Result.
#pragma once
#include <cstdint>
#include <functional>
#include <set>
#include <vector>

#include "audio/synth.h"

namespace note_tools {

constexpr double MIN_LEN = 1e-3;     // s: the shortest note a tool makes
constexpr double CHORD_S = 0.03;     // s: notes starting this close together are one chord
constexpr int MAX_PIECES = 256;      // chop: pieces per note at most
constexpr int MAX_ARP_STEPS = 4096;  // arpeggiate: notes per chord at most

constexpr int MAX_MADE = 4096;      // generators: notes made at most

enum class Tool {
    Strum, Arpeggiate, Chop, Flam, Legato, Quantize, Humanize, VelocityShape,  // transforms
    Reverse, Invert, Stretch,                                                 // one-click transforms too (Tools ▾)
    Rhythm, Euclidean, Seed, Shape, Stacks, Riff,                             // generators
    Select                                                                    // changes nothing: selects
};
constexpr int TOOL_COUNT = 18;
const char* toolName(Tool t);  // "Strum" … "Select"
bool generates(Tool t);        // Rhythm … Riff
enum class Contour { Rise, Fall, Arch, Valley, Wave, Walk };  // Shape's line
enum class ArpStyle { Up, Down, UpDown, Random };

struct Params {
    Tool tool = Tool::Strum;
    double curve = 0;          // strum's spacing, velocity shape's bend: -1 … 1 (0: even, straight)
    uint32_t seed = 1;         // arpeggiate (random), humanize
    // strum: each note of a chord this much after the one below it (down: above it)
    double strumS = 0.03;
    bool down = false;
    // arpeggiate: a chord's notes one after another, a note every rateS, gate of it long
    double rateS = 0.125;
    ArpStyle style = ArpStyle::Up;
    double gate = 0.8;
    // chop: into `pieces` equal parts, or (chopStepS > 0) parts that long from the note's start
    int pieces = 2;
    double chopStepS = 0;
    // flam: a grace note flamS before each note, at flamVelocity times its velocity
    double flamS = 0.02;
    double flamVelocity = 0.6;
    // quantize (the editor's own, MidiEditor::quantize): onGrid(t) the grid line nearest t, stepAt(t) the grid
    // step there; part of the way (strength 0…1); the ends too (never shorter than a step)
    std::function<double(double)> onGrid, stepAt;
    double strength = 1;
    bool ends = false;
    // humanize: start moved by up to ±timingS (the length kept), velocity by up to ±velocityRange
    double timingS = 0.01;
    double velocityRange = 10;
    // velocity shape: from the first note's velocity to the last's, along their starts (curve bends it)
    double from = 40, to = 120;
    // invert: pitches mirrored between the targets' lowest and highest (then onto the scale, when one is set);
    // stretch: times scaled by `factor` from the targets' first start (2: twice as long, 0.5: half)
    double factor = 2;
    // the generators: notes across [fromS, toS), a step every stepS (a bar of beatsPerBar beats of beatS), on the
    // scale (`scale` pitch classes on `key`; empty: C major), `velocity` loud, `gate` of their step long
    double fromS = 0, toS = 2, stepS = 0.125, beatS = 0.5;
    int beatsPerBar = 4;
    std::set<int> scale;
    int key = 0;
    double velocity = 100;
    int pitch = 60;            // rhythm, euclidean: the note; seed, shape, stacks, riff: the lowest
    int range = 12;            // seed, shape, riff: semitones above `pitch` they may reach
    int steps = 16, pulses = 5, rotation = 0;  // rhythm, euclidean: a pattern of `steps` steps, `pulses` hits
    double density = 0.5;      // seed, riff: the share of steps with a note
    Contour contour = Contour::Rise;
    double adventure = 0.3;    // stacks, riff: 0 the usual chord moves … 1 surprising ones
    int chordNotes = 3;        // stacks: 3 triads, 4 sevenths
    // select: pitch and velocity within these; every `everyNth` of those (by start); `where` 0 anywhere, 1 on a
    // beat (onGrid: the beat nearest), 2 off the beats
    int lowPitch = 0, highPitch = 127;
    double lowVelocity = 1, highVelocity = 127;
    int everyNth = 1, where = 0;
};

struct Result {
    std::vector<Note> notes;  // every note: the others as they were, then what the tool made of the targets
    std::vector<int> from;    // for each, the index in the input of the note it was made from
};

Result apply(const std::vector<Note>& notes, const std::vector<int>& targets, const Params& p);

// the targets crossing `at` (starting before it, ending after it) cut in two there
Result split(const std::vector<Note>& notes, const std::vector<int>& targets, double at);
// targets of the same pitch that touch or overlap become one (the first's velocity and properties)
Result join(const std::vector<Note>& notes, const std::vector<int>& targets);
// targets of the same pitch never overlap: a note ends where the next one starts (one starting at the same
// time as a longer one is removed)
Result removeOverlaps(const std::vector<Note>& notes, const std::vector<int>& targets);
// every target (any pitch) ends where the next later one starts (a chord's notes together); the last keep theirs
Result legato(const std::vector<Note>& notes, const std::vector<int>& targets);
// the indexes of the notes of `pitch`
std::vector<int> row(const std::vector<Note>& notes, int pitch);
// the indexes of the targets Select's criteria (p.lowPitch … p.where) pick
std::vector<int> select(const std::vector<Note>& notes, const std::vector<int>& targets, const Params& p);
// the targets moved by `byS` (negative: earlier), those leaving [fromS, toS) wrapped round to its other end
Result rotate(const std::vector<Note>& notes, const std::vector<int>& targets, double byS, double fromS, double toS);
// the generators' notes (note_generators.cpp): what p.tool (Rhythm … Riff) writes, nothing else
std::vector<Note> generate(const Params& p);

}  // namespace note_tools
