// The built-in synth's window ("Synth…" in a MIDI track's instrument menu, or 🎹 while it plays the built-in
// synth): its patch (audio/synth_patch.h) on one page, a view of its modulation, and its presets. Changes are
// heard at once (live notes use the new patch; the track's clips are rendered again). Like the sampler's window
// it doesn't block anything; one per track. It uses sampler_dialog's Host (the main window sets it).
//
// THE PAGE (SynthPage): every control as a knob (a choice as a box: click it for its list; an on/off: click it),
// in sections (from the patch's table: a section is the controls sharing its name), on five pages (the window's
// buttons, or [ and ] on the page): OSCILLATORS (Osc 1–3, Noise, Unison), FILTERS (Filter 1, Filter 2, Voice),
// ENVELOPES (Env 1–6, Macro 1–4), LFOS (LFO 1–8) and EFFECTS (Distortion … Reverb). Drag a knob up or down (Shift:
// finer), the wheel steps it, double-click puts it back to its default. MODULATION BY DRAGGING: the strip of
// sources along every page's top (Env 1 … Macro 4, each a chip with its ⊕) — a chip dragged onto a knob that
// can be modulated routes that source to it (at MOD_START depth); a ring around the knob, one per routing in its
// source's colour, shows how far it moves it; drag the ring to change the depth (right-click the knob to remove
// a routing, or Modulate…). The keyboard (and exbit --tui, where the page is a list: section, control, value,
// its modulation): Up / Down a control, Left / Right a step (Page Up / Down ten), Home / End its ends,
// Backspace its default, Enter a choice's next, M Modulate…, [ / ] the page before / after. A section's ▾ (E in the
// terminal): Osc's wavetables, Sample's sound, LFO's drawn shape, Voice's tuning (a Scala scale and keyboard map:
// audio/synth/tuning.h; the heading then says "tuned to <its files' names>").
//
// THE SHAPE DISPLAYS: each Osc section shows two cycles of what it plays (its wave or wavetable frame, morphed, through
// its warp: audio/synth/oscillator_cycle.h), each Env section its envelope from the key's press to the end of its
// release (fitted to the strip, the sustain held for a fifth of it), each LFO section two cycles of its shape with its
// phase, fade-in and mode (audio/synth/modulator_shapes.h); faint while not heard (an oscillator at level 0, an
// envelope or LFO no routing uses), redrawn as the knobs move. In the terminal a section's first row ends in its shape
// as a sparkline. Under the page, the window's scope (ui/scope_view.h, keyed to the track): what the track sounds now, as a waveform (its note's name and pitch) or a spectrum; right-click it for
// its options (kept with the program's settings, "options/synth_scope", for every synth window).
//
// THE MODULATION VIEW (the window's "Modulation" button; "Synth" goes back): every routing as a row (source →
// target, depth); Add… and Edit… open MODULATE… (a source, a target and a depth: what the terminal uses
// instead of dragging), Remove takes the routing away.
//
// PRESETS ▾: "Init (classic)" (the classic voice of projects made before this synth: no patch), "Init" (one
// saw), the shipped presets by category, the user's own (Save preset… asks for a name and category).
//
// A track playing the classic voice shows the Init patch's values and a line saying so; changing anything (or
// choosing a preset) gives it that patch.
//
// A DRAWN SYNTH (its patch has Patch::drawn: Instrument ▾ → Drawn synth…): the window shows only its wave, on a
// canvas to draw it on (ui/wave_canvas.h), and Close: no presets, knobs or modulation.
//
// THE MAIN WINDOW: after undo / redo synth_dialog::reloadAll(); when tracks go away synth_dialog::closeGone(project).
//
// Styles (default.css): SynthDialog (padding, row-gap). SynthPage: background-color, color and font (names and
// values); ::section (a section's box), ::title (its title: color, font), ::knob (background-color),
// ::pointer and ::arc (the value: color, stroke-width), ::choice (a choice's box, color), ::current (the
// control with the keyboard: color), ::handle (a source's ⊕: background-color, color), ::target (a knob that
// can take the dragged source: color), ::chip (a source's chip in the strip: background-color, color), ::env1,
// ::env2, ::lfo, ::env3, ::lfo2, ::lfo3, ::velocity, ::key, ::random, ::macro1 … ::macro4, ::modwheel, ::bend,
// ::pressure, ::timbre (each source's ring: color, stroke-width), ::wave (an oscillator's cycle: background-color,
// color, stroke-width).
#pragma once
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "audio/synth_patch.h"
#include "gfx/geom.h"
#include "model/model.h"
#include "ui/toolkit/controls.h"
#include "ui/toolkit/dialogs.h"
#include "ui/toolkit/menu.h"
#include "ui/wave_canvas.h"

class ScopeView;

namespace synth_dialog {

constexpr int RENDER_DELAY_MS = 150;  // while a knob is dragged: the clips rendered again this long after a move
constexpr double MOD_START = 0.25;    // a routing made by dragging starts at this depth
constexpr int DRAG_PIXELS = 200;      // of dragging: a knob's whole range (Shift: five times finer)
constexpr int CUSTOM_TABLE_FRAMES = 32;  // a wavetable made from a sound (or drawn): so many frames to start with

class SynthPage : public ui::Widget {
public:
    SynthPage();
    subsynth::Patch patch;  // as shown
    // called on every change made here (final: the mouse let go, or not a drag: render now)
    std::function<void(const subsynth::Patch&, bool final)> changed;
    std::function<void(int target)> modulate;  // M on a control: Modulate… for it
    std::function<void(int param)> automate;    // A on a control: its automation lane (made, and shown)
    std::function<void(int param)> learn;       // L on a control: link it to a MIDI controller's knob
    std::function<void(ui::Menu&, int param)> knobMenu;  // a control's right-click menu: Automate, MIDI link
    std::function<void(int page)> pageChanged;  // [ or ] moved to another page
    // a section's own actions (its title's ▾ clicked, or E on one of its controls): Osc n, Sample, LFO n
    std::function<void(const std::string& section, Point globalAt)> sectionAction;
    static bool hasActions(const std::string& section);
    Rect actionsOf(const std::string& section) const;  // its title's ▾ (empty: none, or not on this page)
    Rect stripOf(const std::string& section) const;  // its shape, under its title (empty: none, or not on this page)

    int current = 0;  // the control with the keyboard (an index into order())
    const std::vector<int>& order() const;  // the page's controls, as it shows them
    static const std::vector<const char*>& pageTitles();  // "Oscillators", "Filters", "Envelopes", "LFOs", "Effects"
    int page() const { return page_; }
    void showPage(int page);  // (the keyboard's control: the page's first)
    int pageOf(int param) const;  // the page a control is on
    // where things are (the page's coordinates)
    Rect cellOf(int param) const;
    Point knobCentre(int param) const;
    int knobRadius() const { return 15; }
    // the ring of source's routing to param around its knob (one per routing, in the order they were made)
    int ringRadius(int param, int source) const;
    Rect handleOf(int source) const;
    int paramAt(Point p) const;  // -1: none
    // a ring at p: its source (and the knob's parameter in `param`); -1: none
    int ringAt(Point p, int& param) const;
    bool dragging() const { return drag_ != Drag::None; }

    void set(int param, double value, bool final);
    void setDepth(int source, int target, double depth, bool final);

    Point sizeHint() const override;
    void paint(Painter& p) override;
    bool mousePress(ui::MouseEvent& e) override;
    bool mouseMove(ui::MouseEvent& e) override;
    bool mouseRelease(ui::MouseEvent& e) override;
    bool mouseDoubleClick(ui::MouseEvent& e) override;
    bool wheel(ui::WheelEvent& e) override;
    bool contextMenu(ui::MouseEvent& e) override;
    bool keyPress(ui::KeyEvent& e) override;
    bool listRows(std::vector<std::string>& rows, int& current) const override;
    std::string toolTipAt(Point p) const override;

private:
    enum class Drag { None, Knob, Ring, Handle };
    Drag drag_ = Drag::None;
    int dragParam_ = -1, dragSource_ = -1;
    Point pressAt_, mouse_;
    double startValue_ = 0;
    bool moved_ = false;
    struct Section {
        std::string title;
        std::vector<int> params;
        Rect box;
    };
    struct Page {
        std::vector<Section> sections;
        std::vector<int> order;  // its controls, section by section
    };
    std::vector<Page> pages_;
    int page_ = 0;
    std::map<int, Rect> cells_;  // the page shown's knobs
    std::map<int, Rect> chips_;  // the sources' chips (every page)
    void layoutCells();
    void chooseFrom(int param);  // a choice's list
    void paintShape(Painter& p, const std::string& section, Color text);  // a section's shape on its strip
};

class SynthDialog : public ui::Dialog {
public:
    SynthDialog(ui::Window* window, TrackPtr track);
    ~SynthDialog() override;
    TrackPtr track;
    SynthPage* page;
    ui::Label *presetName, *classicNote;
    ui::Button *presetsButton, *saveButton, *modulateButton, *synthView, *modView;
    std::vector<ui::Button*> pageButtons;  // one per page (synthView: the first)
    ui::Widget* modPanel;
    ui::ListWidget* modList;
    ui::Button *addMod, *editMod, *removeMod, *playButton;
    WaveCanvas* wave;  // a Drawn synth's (Patch::drawn): all its window shows
    ScopeView* scope;  // what the track sounds now (under the page)
    ui::Menu presetsMenu;

    void apply(const subsynth::Patch& p, bool final);  // the track plays it now (its clips rendered: final, or soon)
    void classic();                                   // back to the classic voice (no patch)
    bool choosePreset(const std::string& path);       // load a preset file onto the track
    void reload();                                    // show the track's patch as it is (after undo or redo)
    void showModulation(bool on);                     // the Modulation view (else the page)
    void showPage(int page);                          // one of the page's pages (the Modulation view hidden)
    void sectionMenu(const std::string& section, Point at);  // a section's actions (SynthPage::sectionAction)
    void tableFromSound(int osc);   // Osc n ▸ Wavetable from a sound…: its own table, from a sound file's cycles
    void drawTable(int osc);        // Osc n ▸ Draw a wavetable…: its first and last frame drawn, morphing between
    void loadSample();              // Sample ▸ Load a sound…
    // Voice ▸ a Scala scale (.scl) or keyboard map (.kbm, by its name) onto the patch; false: refused (and why said)
    bool loadTuning(const std::string& path);
    void drawLfoShape(int lfo);     // LFO n ▸ Draw its shape…: points and curves on a canvas (its shape "Drawn")
    bool modulateFor(int target, int source = -1);    // Modulate… (target -1: any); true if a routing changed
    void automateKnob(int param);   // a knob's automation lane under the track (made if it has none), shown
    void savePreset();
    void playNote();
    void done(int result) override;

private:
    int renderTimer_ = -1;
    bool drawnShown_ = false;  // the canvas shown (a Drawn synth), not the page
    void fillPresets(ui::Menu* menu);
    void showPatch();
    void renderClips();
};

// Modulate…: a source, a target and a depth for `patch` (target / source -1: the first); true if OK changed it
bool modulateDialog(ui::Window* parent, subsynth::Patch& patch, int target = -1, int source = -1);

SynthDialog* openSynth(const TrackPtr& track);  // the track's window (one per track), brought forward if open
SynthDialog* openFor(const Track* track);       // the open one, or null
void reloadAll();
void closeGone(const Project& project);  // windows of tracks gone, or playing something else
void closeAll();  // every synth window (the main window going: their scopes read its engine)

}  // namespace synth_dialog
