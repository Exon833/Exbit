// The MIDI editor (double-click a MIDI clip): a piano roll with the notes' velocities under it
// (midi_editor.py).
//
//     +------+--------------------------------------------+--+
//     |      | ruler: bars and beats, both cursors        |  |
//     | keys | notes: time across, pitch up               |sb|
//     |      |                                            |  |
//     +------+--------------------------------------------+--+
//     | vel. | one bar per note: its velocity             |  |
//     |      | horizontal scroll bar                      |  |
//     +------+--------------------------------------------+--+
//
// Editing (a change goes into the clip when the mouse is let go, so it is rendered once):
//     double-click empty spot  a new note there, one grid step long (drag to make it longer); a single click
//                              (or drag) on an empty spot only selects
//     drag a note              move it in time and pitch (all selected notes together)
//     drag a note's right end  change its length
//     click / Ctrl+click       select / add to the selection; Delete deletes the selected notes
//     Ctrl+D                   duplicate the selected notes right after them (the copies are selected)
//     0 / Switch off           the selected notes stop playing but stay where they are (drawn as an outline;
//                              0 again switches them back on)
//     Ctrl+U / Quantize        the selected notes (none selected: all) start on the grid at this zoom,
//                              keeping their lengths; ▾ for a gentler strength (75 / 50 / 25 %: part
//                              of the way) and for quantizing their ends too
//     right-click a note       delete it
//     Stamp ▾                  a chord: a double-click places all of it, rooted on the key clicked (dragging lengthens
//                              it); "In the scale" stacks the song's scale in thirds (needs a scale)
//     drag an empty spot       a box: the notes it touches are selected (Ctrl adds them to the selection); a
//                              click there clears the selection
//     Ctrl+drag a note         copies of the selected notes go where they are dropped (Ctrl+click: select)
//     arrows                   the selected notes a grid step earlier / later (Left, Right), a semitone up / down
//                              (Up, Down; folded, a row); Shift+Up / Down an octave, Shift+Left / Right shorter /
//                              longer by a grid step
//     Ctrl+C / Ctrl+X / Ctrl+V copy / cut the selected notes, paste them at the selection cursor (when it is over
//                              the clip, else after its last note); from one clip to another too
//     velocity lane            click or drag across the bars to set velocities
//     Lane ▾ (the lane's left) what the lane shows and edits: each note's Velocity, Chance (% of the times it
//                              plays), Repeats (hits across its length: a roll), Pan or Fine tuning (cents).
//                              Click or drag across the bars to set them; dragging the bar of a note that is
//                              one of several selected changes all the selected notes by as much (relative).
//                              Right-click the lane: the same choices, Slide, and putting the selected notes'
//                              value back to its default
//     G / Slide                the selected notes glide from the previous note's pitch (again: not); drawn as
//                              a short tail into the note
//     Steps                    the clip as steps instead of the piano roll (see the Steps view below)
//     Tools ▾ / F2 → Tools…    the note tools on the selected notes (none: all), previewed ghosted until
//                              Apply (ui/note_tools_panel.h); its ▾: Remove overlaps (same pitch), Legato, Join
//     K                        the knife: a click or a drag cuts the notes it crosses at the line (Enter: at the
//                              keyboard's cursor); K again, or Esc, puts it away
//     Ctrl+J                   join the selected notes of a pitch that touch or overlap into one
//     B (Tools ▾ → Paint)      the paint tool: press and drag across the roll to add a note a grid step long in
//                              each step passed (Shift: monophonic, the other notes in the step go)
//     * / /                    double / halve the selected notes' timing (Tools ▾ also: Reverse, Invert); Ctrl+Shift+
//                              Left / Right rotate them a grid step (wrapping round the clip)
//     I (Tools ▾)              step input: keys played on a MIDI keyboard go in at the keyboard's cursor (a chord
//                              once all are let go), which moves on a grid step
//     the chord name           over the keys (the ruler's corner): the chord the selected notes make (C, Am7, G/B)
//     Stamp ▾ → Voice-led      a stamped chord takes the inversion that moves least from the chord before it
//     Shift+click a key / P    select every note of that pitch (Ctrl too: added; P: the keyboard's cursor's row)
//     keys on the left         press to play a pitch; drag over them to play every key passed
//     wheel / Shift+wheel / Ctrl+wheel / Alt+wheel: scroll up and down / sideways / zoom / key height
//     ⤢ Expand                 the editor fills the screen (Keys − / + change the key height)
//     Ghosts ▾                 other clips' notes, faint behind this clip's (as they play: loops repeated,
//                              MIDI effects applied): every track's, this track's, or none (remembered).
//                              Right-click one for its clip's editor
//     Scale (key, scale)       the song's key and scale (saved with the project, under "timing"), or the
//                              clip's own when it has one (the clip menu's Scale ▸; ui/song_scale.h): the
//                              rows of notes outside it are shaded, its root rows tinted. Fold ▾ shows
//                              only the scale's rows (or only the pitches the clip uses: drums), so
//                              every row is a right one; Fit to scale moves the selected notes (none:
//                              all) to the nearest note of the scale. Snap to scale: notes being added or
//                              moved (mouse or arrows) land on the scale's notes; Alt places one outside
//                              it (and off the grid); notes not moved stay where they are
//     F2 (Steps), right-click a row's name: its swing (the track's, or its own: ui/song_scale.h), Fill every 2 / 4 /
//                              8 steps, Euclidean…, Rotate left / right, Clear
// The ruler shows the timeline's two cursors, as on the timeline: the selection cursor (blue,
// where Play starts) and the playback cursor (red, what is heard). Click or drag on the ruler to
// move the selection cursor (while playing, playback jumps there too).
// Notes sound through the track itself: its VST instrument (or the built-in synth or sampler), its MIDI
// effects, effects and volume (audio/live.h). A pressed key, a new note or a grabbed note sounds while
// the mouse is held; moving a note to another pitch plays the pitches it passes; a note moved with the
// arrow keys sounds briefly.
// In bars and beats, times snap to the project's grid at this zoom (hold Alt to place freely).
//
// Note times count from the start of the clip's notes, which is (clip.start - clip.offset) on the
// timeline. The part outside the clip's window (after splitting it) is shaded: those notes don't play.
// A looping clip shows a dashed line where each pass of its notes ends, and the later passes faintly;
// a note written past the loop lengthens it by whole bars.
//
// Rows: the roll shows rows() top to bottom, all 128 pitches or, folded, some of them; rowAt / pitchAt /
// yOf convert between rows, pitches and y. A note on a hidden pitch (folded away) isn't drawn.
// The keys show what a key plays when the track says (Track::keyLabel: a Pad Kit's pad names), else
// note names.
//
// The Steps view (Steps in the toolbar, again for the piano roll): the clip as a grid of pads, a row per
// pitch its notes use (named as the piano roll's keys), a column per grid step (the editor's grid: 1/16 when
// Steps opens on a grid that follows the zoom; Ctrl+wheel zooms, and the grid with it). Click a pad to add a
// note one step long there, click a lit one to remove the notes starting in that step; drag along to paint
// (or clear) more. Ctrl+click a lit pad selects its notes (for the lane, G, Delete…). "+ Row" adds a row
// for another pitch. It edits the clip's ordinary notes (the same working copy, undo, lane and keys as the
// piano roll), so MIDI effects, freezing, export and ghost notes all work as they do; notes not on the grid
// show where they are. It shares the piano roll's time axis (scroll bar, zoom, cursors).
//
// It is a normal (non-modal) window: the program keeps playing and editing while it is open, and the
// transport's application-wide shortcuts (Space, Home…) work in it.
//
// Styles (default.css, "Panels, meters and editors"; the parts' states are their own, see ui/panel_style.h):
//   PianoRoll   ::row:white / :black (the lanes behind the notes), ::row:outside (over a row outside the scale),
//               ::row:tonic (over the scale's root rows), ::octave (the line between octaves: background-color,
//               height), ::below (under the last row when folded), ::shade (outside the clip), ::grid:fine / :beat /
//               :bar (color, width), ::note (border-width: the outline), ::note:selected (border-color, border-width),
//               ::slide and ::slide-head (stroke-width: a sliding note's tail and its arrow), ::loop-end (a looping
//               clip's pass ends: color, width), ::selection-box (background-color, border-color), ::cursor and
//               ::playhead (color, width); the keys: ::keys (the keyboard: the white keys), ::key:black (width, a
//               share of the keys' width) with :folded and :named, ::key:sounding, ::key-line (the line under a key:
//               background-color, height), ::key-label (its name: color, font, padding-right), ::keys-edge (the
//               line right of the keys: background-color, width).
//   Steps       (the Steps view, a box) ::row, ::pad (background-color, border-radius, margin) and ::pad:odd
//               (--darken: the pads of odd beats, as QColor::darker), ::shade, ::note (margin; border-width) and
//               ::note:selected, ::slide, ::slide-head, ::cursor, ::playhead; ::keys, ::key:black (width),
//               ::key:sounding, ::key-line, ::key-label, ::keys-edge as the piano roll's; ::add-row ("+ Row":
//               color, font, padding).
// Surfaces (rows, shades, keys, the lane's and ruler's backgrounds, label column and corner, the selection box's
// fill) are boxes (ui::style::box: background, border, border-radius); lines, grid lines, notes and the Steps
// pads (fractional rectangles) are plain fills.
//   VelocityLane (background-color, border-top), ::grid:fine / :beat / :bar, ::grid:middle (pan and fine's middle
//               line), ::bar (width) and ::bar:selected (background-color), ::cap (the bar's top: width, height),
//               ::label (the left column: background-color, color, font, padding, height), ::chooser (Lane ▾:
//               margin), ::cursor, ::playhead.
//   EditorRuler (background-color, color, font), ::tick (height) with :bar and :second, ::label (padding-left;
//               top: the labels' baseline), ::corner (over the keys' column), ::cursor, ::playhead.
//   MidiEditor  (the window) ::toolbar (padding; column-gap), ::scale (margin-left: before the scale tools),
//               ::hint (padding).
// The layout's sizes are :root's --piano-keys-width, --velocity-lane-height, --editor-ruler-height and
// --step-row-height (keysW() … below).
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "audio/engine.h"
#include "model/model.h"
#include "model/note_tools.h"
#include "ui/toolkit/controls.h"
#include "ui/panel_style.h"
#include "ui/toolkit/menu.h"
#include "ui/toolkit/widget.h"

namespace midi_editor {
constexpr int KEYS_W = 56;          // px: the keyboard on the left (and the velocity lane's label)
constexpr int ROW_H = 12;           // px per pitch, to start with
constexpr int MIN_ROW_H = 6, MAX_ROW_H = 32;  // the key height can be changed between these (Keys − / +, Alt+wheel)
constexpr int VELOCITY_H = 90;      // px: the velocity lane
constexpr int RULER_H = 22;         // px: the editor's ruler
constexpr int CURSOR_MS = 33;       // how often the cursors are checked for having moved
constexpr int EDGE_PX = 5;          // px: grabbing this close to a note's right end changes its length (narrow: less)
constexpr double NOTE_MIN_PX = 3.0; // a note is drawn (and grabbed) at least this wide
constexpr int DEFAULT_VELOCITY = 100;
constexpr double GLIDE_S = 0.12;    // a key passed while dragging over the keys sounds this long
constexpr double NOTE_SOUND_S = 0.25;  // a note moved with the arrows sounds this long
constexpr int GHOST_ALPHA = 120;    // of 255: how strongly other clips' notes show behind this clip's
constexpr int ROOT_TINT_ALPHA = 22; // of 255: the scale's root rows, tinted in the selected-note colour
bool isBlackKey(int pitch);         // pitch % 12 in {1, 3, 6, 8, 10}
std::string noteName(int pitch);    // 60 = "C4"

// notes copied (Ctrl+C): times from the first one's start; shared by every editor (copy in one, paste in another)
struct CopiedNote {
    double start, end, pitch, velocity;
    bool off;  // switched off
    Note note; // the note itself, for its own properties (chance, repeats, slide, pan, fine)
};
extern std::vector<CopiedNote> noteClipboard;

// (mode, menu text): "all" every track's notes, "track" this track's other clips, "off" none
const std::vector<std::pair<std::string, std::string>>& ghostModes();
// the chord stamp's choices: "Off", the Chord effect's chords (not "Octave down"), "In the scale: triad" / "…: 7th"
const std::vector<std::string>& stamps();
// (fold, menu text): "off" every key, "scale" the scale's rows, "used" the pitches the notes use
const std::vector<std::pair<std::string, std::string>>& folds();

// --- the scales and chords of the MIDI effects (audio/midi_effects.h) the editor uses ---
extern const char* const* const KEYS;  // "C" … "B"
// the Chord effect's chords, in their saved order: name, semitones added above the root
const std::vector<std::pair<std::string, std::vector<int>>>& chords();
// SCALES: name, steps from the root
const std::vector<std::pair<std::string, std::vector<int>>>& scales();
using Steps = std::set<int>;  // pitch classes 0 = C … 11 = B
// the pitch classes of `scale` (a SCALES name) on `root` (0…11); empty for an unknown scale
Steps scaleSteps(int root, const std::string& scale);
// the note of the scale nearest to `pitch` (the lower one, when two are as near), within 0…127
int nearestInScale(int pitch, const Steps& steps);
// the chord of `notes` notes stacked in thirds of the scale on the scale note nearest to `root`, lowest first
std::vector<int> inScaleChord(int root, const Steps& steps, int notes = 3);

// --- the notes' own properties in the lane, and the Steps view ---
// what the lane under the notes shows and edits (Lane ▾)
enum class Lane { Velocity, Chance, Repeats, Pan, Fine, VelocityRange, Release };
struct LaneInfo {
    Lane lane;
    const char* name;     // in the chooser ("Velocity")
    const char* range;    // under it ("1–127")
    double low, high;     // the values it takes
    double step;          // values are rounded to this
    bool centred;         // drawn from a middle line (pan, fine)
};
const std::vector<LaneInfo>& lanes();  // in Lane order
const LaneInfo& laneInfo(Lane lane);
double laneValue(const Note& n, Lane lane);
void setLaneValue(Note& n, Lane lane, double value);  // kept in its range, rounded to its step
constexpr int STEP_ROW_H = 22;        // px: a row of the Steps view
constexpr int STEP_FIRST_PITCH = 60;  // the Steps view's row for a clip without notes
constexpr double STEP_CELL_PX = 24;   // px a step is wide when the Steps view opens

// the layout's sizes as the stylesheets set them (:root's variables; the constants above when not set). Kept
// until the stylesheets change: cheap enough to ask for every note.
int keysW();      // --piano-keys-width (KEYS_W)
int velocityH();  // --velocity-lane-height (VELOCITY_H)
int rulerH();     // --editor-ruler-height (RULER_H)
int stepRowH();   // --step-row-height (STEP_ROW_H)

// what the piano roll, the Steps view and the velocity lane draw their notes, grid and cursors with (from their
// parts: ::note, ::slide, ::grid, ::cursor…)
struct NoteLook {
    Color selected;                  // ::note:selected border-color
    float selectedW = 2, edgeW = 1;  // ::note:selected and ::note border-width
    float slideW = 2, headW = 1.5f;  // ::slide and ::slide-head stroke-width
    Color grid[3];                   // ::grid:fine, :beat, :bar color
    int gridW = 1;                   // ::grid width
    Color cursor, playhead;          // ::cursor, ::playhead color
    int cursorW = 1, playheadW = 1;  // … width
    Color playheadShadow;            // ::playhead-shadow color: a line right of the playhead (transparent: none)
    Color lane;                      // ::row:black background-color: what a quiet note's fill sinks toward
    // from these parts of `parts`' widget
    void read(panel_style::Parts& parts);
};
// a note's fill at this velocity (1…127): from near the lane's colour (quiet) to the note's own, at least 3:1 on the
// lane (loud)
Color velocityFill(Color lane, Color note, double velocity);
// a note's outline: its own colour (at least 3:1 on the lane) when quiet, darker when loud (notes side by side apart)
Color velocityEdge(Color lane, Color note, double velocity);
}  // namespace midi_editor

class MidiEditor;
class NoteToolsPanel;

// The keys (left) and the notes; all its editing goes through the MidiEditor.
class PianoRoll : public ui::Widget {
public:
    explicit PianoRoll(MidiEditor* editor);
    void paint(Painter& p) override;
    bool mousePress(ui::MouseEvent& e) override;
    bool mouseMove(ui::MouseEvent& e) override;
    bool mouseRelease(ui::MouseEvent& e) override;
    bool mouseDoubleClick(ui::MouseEvent& e) override { return press(e, true); }
    bool wheel(ui::WheelEvent& e) override;
    void resized() override;
    // the roll takes the editing keys itself (Delete, arrows, 0, Ctrl+A/C/V/X/D/U…), before any shortcut
    bool overridesShortcut(const ui::KeyEvent& e) const override;
    // (as text) the bars, then a row per pitch around the keyboard's cursor: its name, the notes (selected ones
    // reversed, switched-off ones shaded), the beats; the cursor reversed
    bool textCells(int cols, int rows, std::vector<ui::TextCell>& cells) const override;
private:
    MidiEditor* ed_;
    // a press; `twice`: the second of a double-click, which alone adds a note on an empty spot (one click selects)
    bool press(ui::MouseEvent& e, bool twice);
    void paintGrid(Painter& p, int h);
    void paintKeys(Painter& p, int h);
    void paintGhosts(Painter& p, int w);
    void paintRepeats(Painter& p, int w, int h);
    // what it is drawn with (kept: it repaints at frame rate while playing)
    struct Look {
        midi_editor::NoteLook notes;
        // the surfaces, drawn as boxes (ui::style::box): their styles, kept by parts_
        const css::Style *rowWhite = nullptr, *rowBlack = nullptr, *outside = nullptr, *tonic = nullptr,
                         *below = nullptr, *shade = nullptr, *selectionBox = nullptr, *keys = nullptr,
                         *keyBlack = nullptr, *sounding = nullptr;
        Color octave, loopEnd, boxEdge, keyLine, label, keysEdge;
        int octaveH = 1, loopEndW = 1;
        int keyLineH = 1, labelPad = 4, keysEdgeW = 1;
        double blackShare = 0.62, foldedShare = 0.4, namedShare = 0.18;  // of the keys' width
        Font font;
    };
    const Look& look();
    panel_style::Parts parts_{*this};
    Look look_;
};

// A bar per note at its start, as tall as its velocity (or the property Lane ▾ chose); click or drag across
// to set them.
class VelocityLane : public ui::Widget {
public:
    explicit VelocityLane(MidiEditor* editor);
    bool textCells(int cols, int rows, std::vector<ui::TextCell>& cells) const override;  // (as text: a block per note)
    int velocityAt(int y) const;
    // the chosen lane's value at y (rounded: as it is set; else as it lies, for relative drags)
    double valueAt(int y, bool rounded = true) const;
    // set the value of the notes whose bar is under (or within 6 px of) the mouse
    bool setUnder(Point pos);
    std::vector<int> barsUnder(Point pos) const;  // those notes (the nearest bars)
    void paint(Painter& p) override;
    bool mousePress(ui::MouseEvent& e) override;
    bool mouseMove(ui::MouseEvent& e) override;
    bool mouseRelease(ui::MouseEvent& e) override;
    bool mouseDoubleClick(ui::MouseEvent& e) override { return mousePress(e); }
    bool wheel(ui::WheelEvent& e) override;
    void resized() override;
    std::string toolTipAt(Point p) const override;
    ui::Button* chooser = nullptr;  // Lane ▾ (top left)
    ui::Menu* context = nullptr;    // its right-click menu
private:
    MidiEditor* ed_;
    struct Look {
        midi_editor::NoteLook notes;
        const css::Style* self = nullptr;   // (background and border)
        const css::Style* label = nullptr;  // (the left column: a box)
        Color middle, selected, labelText;
        int barW = 4, capW = 8, capH = 3, labelH = 16;
        ui::style::Insets labelPad, chooserMargin;
        Font font;
    };
    const Look& look();
    panel_style::Parts parts_{*this};
    Look look_;
};

// The Steps view: the clip's notes as pads, a row per pitch, a column per grid step (see the top).
class StepGrid : public ui::Widget {
public:
    explicit StepGrid(MidiEditor* editor);
    int rowAt(int y) const;             // index into MidiEditor::stepRows(); its size: the "+ Row" row; -1: none
    std::optional<int> yOfRow(int row) const;  // the top of a row (none: scrolled away)
    void paint(Painter& p) override;
    bool mousePress(ui::MouseEvent& e) override;
    bool mouseMove(ui::MouseEvent& e) override;
    bool mouseRelease(ui::MouseEvent& e) override;
    bool mouseDoubleClick(ui::MouseEvent& e) override { return mousePress(e); }
    bool wheel(ui::WheelEvent& e) override;
    void resized() override;
    bool overridesShortcut(const ui::KeyEvent& e) const override;
    std::string toolTipAt(Point p) const override;
    // (as text) a row per pitch, a column per step: lit pads filled, the keyboard's cursor reversed
    bool textCells(int cols, int rows, std::vector<ui::TextCell>& cells) const override;
    ui::Menu* rowMenu = nullptr;  // "+ Row": the pitches to add a row for
    void rowSwingMenu(int pitch, Point globalPos);  // a row's menu (right-click its name, F2): its swing
private:
    MidiEditor* ed_;
    struct Look {
        midi_editor::NoteLook notes;
        // the surfaces, drawn as boxes (ui::style::box): their styles, kept by parts_
        const css::Style *self = nullptr, *row = nullptr, *shade = nullptr, *keys = nullptr, *keyBlack = nullptr,
                         *sounding = nullptr;
        Color pad, keyLine, label, addRow, keysEdge;  // (the pads: rounded fills of fractional rectangles)
        int padDarken = 112, keyBlackW = 6, keyLineH = 1, labelPad = 4, keysEdgeW = 1;
        float padRadius = 2;
        ui::style::Insets padMargin, noteMargin, addRowPad;
        Font font, addRowFont;
    };
    const Look& look();
    panel_style::Parts parts_{*this};
    Look look_;
};

// Bars and beats (or seconds) over the piano roll, with both cursors and their arrows. Click or
// drag to move the selection cursor.
class EditorRuler : public ui::Widget {
public:
    explicit EditorRuler(MidiEditor* editor);
    void paint(Painter& p) override;
    bool mousePress(ui::MouseEvent& e) override;
    bool mouseMove(ui::MouseEvent& e) override;
    bool mouseDoubleClick(ui::MouseEvent& e) override { return mousePress(e); }
    bool wheel(ui::WheelEvent& e) override;
private:
    MidiEditor* ed_;
    struct Look {
        const css::Style *self = nullptr, *corner = nullptr;  // (boxes: its background, the keys' column)
        Color text, cursor, playhead, playheadShadow;
        int playheadW = 1, tick = 4, barTick = 8, secondTick = 6, labelPad = 4, baseline = 15;
        Font font;
    };
    const Look& look();
    panel_style::Parts parts_{*this};
    Look look_;
};

// Edits clip->notes (and clip->mutedNotes); onChange() is called after each change that went into the clip.
class MidiEditor : public ui::Window {
public:
    // The timeline whose selection cursor the ruler shows and moves (the Python `timeline`
    // argument). Leave `cursor` empty for none: then only the playback cursor shows.
    struct TimelineLink {
        std::function<int64_t()> cursor;           // timeline.cursor: the selection cursor (frames)
        std::function<void(int64_t)> setCursor;    // timeline.set_cursor(frame)
        std::function<void(int64_t)> seek;         // timeline.seek(frame): playback jumps there
        std::function<void(ClipPtr)> editNotes;    // timeline.edit_notes.emit(clip): open (or raise) its editor
    };

    // parent: the main window (kept above it, not modal). The editor deletes itself when closed
    // (deleteOnClose); `closed` (ui::Window's) is emitted first, so forget it then.
    MidiEditor(ui::Window* parent, ClipPtr clip, Project& project, audio::Engine& engine,
               std::function<void()> onChange, TimelineLink timeline = {});
    ~MidiEditor() override;

    ClipPtr clip;
    Project& project;
    audio::Engine& engine;
    std::function<void()> onChange;
    TimelineLink timeline;

    // the working copy of the notes (the clip's, then its switched-off ones), and indexes into it
    std::vector<Note> notes;
    std::set<int> selected;
    std::set<int> off;        // the switched-off ones (clip->mutedNotes)
    int lastVelocity = midi_editor::DEFAULT_VELOCITY;
    int rowH = midi_editor::ROW_H;
    double pps = 200.0;
    std::optional<int> held;  // the pitch sounding while the mouse is held
    std::vector<int> sounding;  // the pitches it sounds (through the track's MIDI effects)
    std::string ghostMode = "all";  // ghostModes(); remembered ("options/ghost_notes")
    std::string fold = "off";       // folds()
    std::string stamp = "Off";      // stamps(): the chord a click places ("Off": one note)
    std::set<int> used;             // the pitches of the notes, for folding to them (taken at commit, not mid-drag)

    // while the mouse is down
    struct Drag {
        // (Velocity: the lane's value set under the mouse; LaneShift: the selected notes' values moved by as
        // much as the mouse; Cells: pads of the Steps view lit or cleared; Paint: the paint tool's notes added)
        enum Kind { None, Keys, Move, Resize, Velocity, Box, Copy, LaneShift, Cells, Cut, Paint } kind = None;
        Point startPos;
        int index = -1;
        std::map<int, Note> origin;  // the dragged notes as they were at the press
        bool changed = false;
        std::set<int> base;          // Box: the selection it adds to
        Point pos;                   // Box: the corner under the mouse
        bool lighting = false;       // Cells: lighting pads (else clearing them)
    } drag;

    PianoRoll* roll;
    VelocityLane* velocity;
    EditorRuler* ruler;
    ui::ScrollBar* hbar;
    ui::ScrollBar* vbar;
    ui::Label* hint;
    ui::Button* expandButton;
    ui::Button* keysButton;        // Keys ▾: taller, shorter (Alt+wheel)
    ui::Button* ghostsButton;
    ui::Button* stampButton;
    ui::ComboBox* keyBox;
    ui::ComboBox* scaleBox;
    ui::Button* foldButton;
    ui::Action* fitAction;         // Snap to scale ▾ → Fit to scale
    ui::Button* snapScaleButton;   // "Snap to scale" (checkable; remembered while the program runs)
    // `pitch` on the scale when snapping to it (Snap to scale on, a scale, no Alt in `mods`): the nearest note of
    // the scale, the one towards `dir` (+1 up, -1 down) when two are as near; else `pitch` itself
    int onScale(int pitch, int mods, int dir = 0) const;
    ui::Button* quantizeButton;
    ui::Button* switchButton;
    ui::Action* quantizeEnds;   // "Quantize the notes' ends too"
    std::map<std::string, ui::Action*> ghostActions, stampActions, foldActions;

    // --- time and pitch ---
    int sr() const { return engine.sr; }
    double originS() const;                  // timeline seconds of note time 0
    void windowS(double& from, double& to) const;  // the part of the notes the clip plays (note time)
    double lengthS() const;                  // note time covered by the view's scroll range
    double xOf(double t) const;
    double tAt(double x) const;
    std::optional<midi_editor::Steps> scale() const;      // the song's scale as pitch classes, or none
    const std::vector<int>& rows() const;    // the pitches shown, top to bottom
    int rowAt(double y) const;
    std::optional<double> yOf(double pitch) const;  // the top of pitch's row, or none when it is folded away
    int pitchAt(double y) const;
    std::optional<int> rowOf(int pitch) const;
    // {index: pitch} of the notes `origin` dragged `rowsDown` rows down (negative: up), as far as the rows let
    // the whole selection go; folded, a note goes so many rows from its own (one folded away: as many semitones as
    // the grabbed note)
    std::map<int, double> movedPitches(const std::map<int, Note>& origin, int grabbed, int rowsDown) const;
    int nearestRow(double pitch) const;      // the row of `pitch`, or of the shown pitch nearest to it
    void visibleRows(int height, int& first, int& last) const;  // rows [first, last) in view
    bool snapping(int mods) const;           // the project's grid snaps (bars and beats, snapping on; Alt: the other way)
    double stepS(double at = 0.0) const;     // the grid step at this zoom where note time `at` is, in seconds
    double stepBeats(double at = 0.0) const; // …in beats
    double shifted(double t, double beats) const;  // note time t moved by `beats` beats (through tempo changes)
    // {index: (start, end)} of the notes `origin` dragged by dt seconds (on the grid: by whole grid steps in
    // beats where the grabbed note is); never before the clip's notes start
    std::map<int, std::pair<double, double>> movedTimes(const std::map<int, Note>& origin, int grabbed, double dt,
                                                        int mods) const;
    double snap(double t, int mods, bool floor = false) const;  // note time t on the project's grid
    // the note under (x, y) in the roll: its index (or -1) and whether it is its right end; later notes on top
    int noteAt(double x, double y, bool* atEnd = nullptr) const;

    // --- view ---
    void fit();                              // the whole clip across, its notes (or middle C) up and down
    void updateRanges();
    void zoom(double factor, double x);
    void setRowHeight(int height);           // taller or shorter keys, keeping the pitch in the middle where it is
    void refold(const std::function<void()>& change);  // change which rows show, keeping the middle pitch
    void setExpanded(bool on);               // fill the screen with the editor (or back)
    bool isExpanded() const { return expanded_; }
    void wheelAt(const ui::WheelEvent& e, double x);
    void refresh();

    // --- the cursors ---
    std::optional<double> cursorX() const;   // x of the timeline's selection cursor in the views
    double playheadX() const;                // x of the playback cursor (what is heard)
    // redraw when a cursor moved, or the clips or the song's scale changed elsewhere (every CURSOR_MS)
    void followCursors();
    // both cursors' lines down a view, in its colours (look: the view's)
    void paintCursorLines(Painter& p, int height, const midi_editor::NoteLook& look);
    void moveCursor(double x, int mods);     // the ruler was clicked at x

    void updateTitle();

    // --- editing ---
    void commit();                           // put the edited notes into the clip and render it again
    void duplicate(int mods = 0);            // Ctrl+D
    void quantize(double strength = 1.0);    // Ctrl+U / Quantize (▾ 75 / 50 / 25 %)
    void reload();                           // take the clip's notes again (changed elsewhere: undo)
    double wholeBars(double t) const;        // note time t rounded up to whole bars from the notes' start
    void takeUsed();
    void takeMuted();                        // the clip's switched-off notes join the working copy, marked off
    void toggleOff();                        // 0 / Switch off
    void deleteNotes(const std::set<int>& indexes);
    void copyNotes(bool cut = false);        // Ctrl+C / Ctrl+X
    void pasteNotes();                       // Ctrl+V
    std::set<int> notesIn(const RectF& box) const;  // the (shown) notes touching a box of roll pixels
    void startCopyDrag(Point pos, int index);       // Ctrl+drag went past the threshold
    void nudge(int key, bool shift, int mods);      // the arrow keys
    // THE KEYBOARD'S CURSOR (the keyboard alone, exbit --tui): a note time and a pitch. While no note is
    // selected the arrows move it (a grid step, a row; it sounds the pitch); Enter selects the note there, or puts
    // one there a grid step long (selected: the arrows then move it, ',' '.' make it shorter or longer, '+' '-'
    // change its velocity); Esc lets the notes go, the arrows move the cursor again. Starts at the selection
    // cursor (or the notes' start).
    double keyT = -1;   // note time (-1: not placed yet)
    int keyPitch = 60;
    void startKeyCursor();
    void keyNote();                          // Enter
    void moveKeyCursor(int key);             // an arrow, no note selected
    void velocityBy(int amount);             // + / -

    // --- hearing notes, through the track (audio/live.h) ---
    bool builtin() const;                    // the track plays the built-in synth or sampler
    std::string keyLabel(int pitch) const;   // what the key plays (a Pad Kit's pad name); "": its note name
    void hold(int pitch);                    // sound it until release() (or another pitch is held)
    void release();
    void glide(int pitch);                   // the held mouse moved to `pitch`: the pitches passed sound briefly

    Color color() const;                     // the clip's fill colour (notes are drawn in it)

    // --- ghost notes ---
    struct Ghost {
        ClipPtr clip;
        std::string color;             // "#rrggbb"
        std::vector<Note> notes;       // start, end in this clip's note time; pitch (velocity unused)
    };
    void setGhostMode(const std::string& mode);
    const std::vector<Ghost>& ghosts();      // other MIDI clips' notes that play (worked out when they changed)
    ClipPtr ghostAt(double x, double y);     // the clip of the ghost note under (x, y), or null
    void editOther(const ClipPtr& other);

    // --- the chord stamp ---
    void setStamp(const std::string& name);
    void syncStamp();
    std::vector<int> stamped(int root) const;  // the pitches a click on `root` places

    // --- the song's scale ---
    void syncScaleTools();                   // show the song's scale and this editor's fold in the toolbar
    void scaleChosen();
    void setFold(const std::string& fold);
    void fitToScale();

    // --- the notes' own properties, and the Steps view ---
    midi_editor::Lane lane = midi_editor::Lane::Velocity;  // what the lane shows (Lane ▾)
    bool stepsView = false;          // the Steps view instead of the piano roll (Steps)
    std::set<int> extraStepRows;     // Steps rows added ("+ Row", or emptied) that no note uses
    StepGrid* steps = nullptr;
    ui::Button* stepsButton = nullptr;
    ui::Button* slideButton = nullptr;
    std::map<int, ui::Action*> laneActions;  // by (int)Lane
    void setLane(midi_editor::Lane which);
    void setStepsView(bool on);
    void toggleSlide();              // G / Slide: the selected notes slide (all of them did: they don't)
    void resetLane();                // the selected notes' lane value back to its default
    // the selected notes become a group (a new one): they play together or not at all, or (playOne) exactly one of
    // them plays each pass (Note::group); ungrouped: on their own again
    void groupSelected(bool playOne);
    void ungroupSelected();
    bool shows(const Note& n) const; // drawn in the view (the piano roll: not on a row folded away)
    ui::Widget* view() const;        // the piano roll, or the Steps view
    std::vector<int> stepRows() const;  // the Steps view's pitches, top to bottom
    std::pair<double, double> stepCell(double t) const;  // the grid step (note time) t falls in
    std::set<int> notesInCell(int pitch, double t) const;  // the notes of `pitch` starting in t's step
    // light the pad of `pitch` at t (a note one step long there) or clear it (the notes starting in its
    // step); false when it already was (not committed: the drag commits)
    bool setCell(int pitch, double t, bool on);
    void addStepRow(int pitch);
    void syncNoteTools();            // Slide shows whether the selected notes slide

    // --- the note tools (ui/note_tools_panel.cpp): Tools ▾, the knife, join, a key's row, overlaps ---
    NoteToolsPanel* toolsPanel = nullptr;  // open (Tools ▾); its preview drawn ghosted, never in the clip
    std::vector<Note> preview;       // what the open tool would make of the targets (empty: none)
    ui::Button* toolsButton = nullptr;
    bool knife = false;              // K: clicks and drags cut notes
    std::vector<int> toolTargets() const;  // the selected notes (none selected: all)
    void openTools();                // Tools…: the panel (again: raised)
    void cancelPreview();            // the panel closed without applying (switching clips, closing the editor)
    // the working copy becomes r (the selection and switched-off marks go with the notes made from them),
    // committed: one undo step; false when nothing changed
    bool applyResult(const note_tools::Result& r, const char* what);
    void splitNotes(double at, const std::vector<int>& which);
    void splitAtKeyCursor();         // the knife's Enter: the targets at the keyboard's cursor
    void joinNotes();                // Ctrl+J
    void selectRow(int pitch, bool add);
    void removeOverlaps();           // the same pitch only
    void legatoAll();                // every target ends where the next starts
    void setKnife(bool on);
    void syncHint();                 // the hint for the tool in hand (the knife, paint, step input), else the view's
    void toolsMenu(ui::Menu& menu);  // Tools ▾'s menu, F2's too
    void openToolsOn(note_tools::Tool t);  // Tools… showing that tool
    // the time the generators, rotate and Fill every N work across: the part of the notes the clip plays, no further
    // than its length (a loop: one pass), never before 0
    void toolSpanS(double& from, double& to) const;
    // a one-click transform of the targets: Reverse, Invert (on the scale), Stretch by `factor` (* ×2, / ÷2)
    void transform(note_tools::Tool t, double factor = 2.0);
    // `which` (none: the targets) a grid step later (dir 1) or earlier (-1), wrapping round the part the clip plays
    // (Ctrl+Shift+Right / Left; a Steps row's menu)
    void rotateNotes(int dir, std::vector<int> which = {});
    void fillRow(int pitch, int everyN);  // a Steps row: a note every N steps (its notes replaced)
    void euclidRow(int pitch);       // a Steps row: Tools… on Euclidean for it (its notes selected: replaced)
    // the paint tool (B, Tools ▾ → Paint; the hint says so while it is on): a press or drag on the roll adds a note
    // a grid step long in each step passed (the stamp's chord, on the scale when snapping to it); Shift: monophonic
    // (other notes in the step go); the keyboard's way: the arrows paint where the cursor goes
    bool paint = false;
    void setPaint(bool on);
    bool paintAt(Point pos, int mods);  // the paint tool at roll pixel pos: its notes there; false when none added
    // step input (I, Tools ▾; the hint says so): notes played on a MIDI keyboard (or the computer keyboard) go in at
    // the keyboard's cursor, a chord once every key is let go, a grid step long; the cursor moves on a step (arrows:
    // rests)
    bool stepInput = false;
    void setStepInput(bool on);
    void stepNote(int pitch, int velocity);  // a note played (velocity 0: let go); nothing unless step input is on
    // the chord the selected notes make ("Am7", "C/E"; "": none), shown over the keys (the ruler's corner; the
    // terminal: its hint line)
    std::string chordName() const;
    std::vector<int> chordBefore(double t) const;  // the pitches of the chord starting last before t (Voice-led)
    bool voiceLed = false;           // Stamp ▾ → Voice-led: a stamped chord's inversion moves least from the last

    // ui::Window
    bool keyPress(ui::KeyEvent& e) override;
    void resized() override;
    void close() override;
    // (keys go to the computer keyboard first when it plays: computer_keyboard.h)
    void onEvent(plat::Window* w, const plat::Event& e) override;

private:
    int cursorTimer_ = -1;
    std::pair<std::optional<int>, std::optional<int>> cursorXs_;  // (selection, playback) x as last drawn
    std::pair<int, std::string> seenScale_{-1, "\x01"};
    std::vector<int64_t> seenClips_;
    bool refit_ = false;
    bool expanded_ = false;
    Rect normalGeometry_;
    std::vector<int64_t> ghostKey_;
    bool ghostKeyValid_ = false;
    std::vector<Ghost> ghostList_;
    mutable std::vector<int64_t> rowsKey_;
    mutable bool rowsValid_ = false;
    mutable std::vector<int> shown_;
    mutable std::map<int, int> rowOf_;
    std::shared_ptr<int> life_ = std::make_shared<int>(0);  // (timers posted check it is still alive)
    std::shared_ptr<live::LiveNotes> live() const;
    void soundBriefly(int pitch, int velocity, double seconds);
    ui::Button* buildGhostsButton();
    ui::Button* buildStampButton();
    void buildScaleTools(ui::HBox* tools);
    int rollScroll_ = 0;             // the piano roll's scroll while the Steps view shows
    std::set<int> stepHeld_;         // step input: the keys down
    std::map<int, int> stepChord_;   // step input: the chord gathered (pitch: velocity)
    void eraseNotes(const std::set<int>& gone);
    ui::Button* buildToolsButton();  // (the selection and switched-off marks stay on the others)
};
