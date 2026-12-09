// The title bar (transport_bar.py's successor): ONE row across the top of the main window, in place of the menu bar,
// the toolbar and the window manager's title bar. Left to right, as the design (docs/research/redesign-plan.md) places
// them at 1920 px:
//
//   ≡ the main menu (File, Edit, Playback, Help as submenus) · ⚙ Options · 👁 View · ✎ the timeline's draw tool ·
//   ▶ Play · ● Record · ■ Stop · the metronome toggle (its bar turns on every beat: ui/metronome_turn.h) ·
//   the time signature "4 │ 4" · "120 BPM" and TAP · the position "1 . 1 . 1" · the time "00:00:000" ·
//   "Exbit - <project>" centred · the master's spectrum and waveform (ScopeViews) · "CPU %" and its bar ·
//   minimise, maximise, close.
//
// The left group keeps its place from the left edge, the right group from the right edge, the title the window's
// middle; when the window is too narrow for all of it, the spectrum, the waveform, the CPU bar and then the title
// give way (in that order), never overlapping the controls.
//
// IT IS THE WINDOW'S TITLE BAR when the window has Exbit's own frame (Options → Window frames: Exbit's own; the main
// window's frame keeps its border only, Window::setTitleBarInside): a press on its empty room moves the window (the
// window manager does, so it snaps and tiles: _NET_WM_MOVERESIZE, or Windows' own caption drag), a double click
// maximises or restores it, a right-click shows the window's menu; its own minimise, maximise and close buttons.
// With the system's frame those three are hidden (the window manager's title bar has them).
//
// The old toolbar's controls the design leaves out (Back to the start, Loop, Follow, the computer keyboard, Capture,
// Add file, Bars and beats, Triplets, the grid, Key, Swing, Sync, the recording and metronome settings) keep their
// actions and keyboard shortcuts here (their buttons hidden), and are in the menus: ≡ → Playback (fillPlaybackMenu),
// File → Add audio or MIDI file, Edit → Capture, Options → Computer keyboard; and the command palette.
//
// THE MAIN WINDOW connects the actions (as before) and sets menus[] (the ≡, ⚙ and 👁 menus), the scopes, the title
// (setTitleText), the load (showCpu). setTime() every frame follows the beat while playing (the metronome's turn).
//
// Styled as Transport (its box: the bar's background), IconButton (::icon: color, width = the icon's size; #menu,
// #options, #view, #draw, #play, #record, #stop, #minimise, #maximise, #close), MetronomeToggle, TitleField (#signature
// ::divider, #bpm, #position, #time), Button#tap, Label#title, Scope#spectrum / #waveform, TitleCpu (::track, ::bar):
// default.css gives every skin its look from its variables; data/skins/exbit-titlebar.css the design's greys.
#pragma once
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "model/timing.h"
#include "ui/toolkit/controls.h"
#include "ui/toolkit/menu.h"
#include "ui/toolkit/style.h"

namespace commands {
class Registry;
}
class MetronomeToggle;
class ScopeView;

// The part of a QAction the bar needs: a button in the bar plus its keyboard shortcut.
// triggered: clicked or its shortcut pressed (a checkable one is toggled first: toggled(on)).
class TransportAction {
public:
    TransportAction(ui::Button* button, const std::string& text);
    ~TransportAction();
    ui::Button* button;                       // the button showing it (hidden for the controls the design leaves out)
    std::string text;                         // (the action's name; an IconButton shows it only in its tooltip)
    void setText(const std::string& t);
    void setToolTip(const std::string& t) { button->setToolTip(t); }
    std::string toolTip() const { return button->toolTip(); }
    void setShortcut(const std::string& keys, ui::ShortcutScope scope = ui::ShortcutScope::Window);
    void setShortcutContext(ui::ShortcutScope scope);  // ApplicationWide: also from the plugins (FX) windows
    std::string iconText;                     // what its (text) button shows ("+ Audio"); text is for menus ("Audio track")
    void setIconText(const std::string& t);
    ui::Widget* shortcutOwner = nullptr;      // its shortcut works while this is shown (the bar: hidden buttons too)
    const ui::KeySequence& shortcut() const { return seq_; }
    ui::ShortcutScope shortcutScope() const { return scope_; }
    // the keymap's (ui/commands.h) keys take over: its own shortcut dropped, `k` only shown
    void showShortcut(const ui::KeySequence& k) {
        shortcut_.reset();
        seq_ = k;
    }
    void setCheckable(bool on) { button->setCheckable(on); }
    bool isCheckable() const { return button->isCheckable(); }
    void setChecked(bool on) { button->setChecked(on); }   // emits toggled when it changes
    void setCheckedSilently(bool on) { button->setCheckedSilently(on); }
    bool isChecked() const { return button->isChecked(); }
    void setEnabled(bool on) { button->setEnabled(on); }
    bool isEnabled() const { return button->isEnabled(); }
    void trigger();                           // as its shortcut: toggles a checkable one, then triggered
    ui::Signal<> triggered;
    ui::Signal<bool> toggled;
    bool signalsBlocked = false;              // (QObject::blockSignals: show_timing)

private:
    ui::KeySequence seq_;
    ui::ShortcutScope scope_ = ui::ShortcutScope::Window;
    std::unique_ptr<ui::Shortcut> shortcut_;
};

namespace transport_bar {
extern std::string iconFolder;  // "" = the program's own: plat::dataDir() + "/icons" (tests set another)
std::string iconDir();
// icons/<name>.svg drawn px pixels square in `color`; an empty image without the file (cached)
const Image& tinted(const std::string& name, Color color, int px);
// a stand-in glyph (no icon file) drawn so its ink's larger side is px and its ink is in the box's middle: the
// symbols' fonts draw ▶ ⌨ ⟲ at unlike sizes and offsets
void drawFittedGlyph(Painter& p, const Rect& box, const std::string& glyph, Font font, Color color, int px);
// "00:00:000": minutes, seconds, milliseconds (the title bar's time)
std::string clockText(double seconds);
// "1 . 1 . 1": bar, beat, part (the title bar's position)
std::string positionText(double seconds, const Timing& timing);

// where an element of the title bar is at 1920 px wide (its order and widths from the design, Exbit-Style.svg)
struct Place {
    const char* name;
    double x, y, w, h;
    bool fromRight;  // kept as far from the right edge as at 1920 (else from the left)
};
extern const std::vector<Place> PLACES;  // menu, options, view, draw, play, record, stop, metronome, signature, bpm,
                                         // tap, position, time, spectrum, waveform, cpu, minimise, maximise, close
constexpr double DESIGN_WIDTH = 1920, DESIGN_HEIGHT = 24.598;
// even padding (the user's request): every element PADDING from the bar's top and bottom, its neighbours and the
// window's edges; the transport group starts PADDING after TRANSPORT_START (the Explorer's edge in the design)
constexpr int PADDING = 5, ROW_HEIGHT = 15, TRANSPORT_START = 288;
Rect placeAt(const Place& place, int width);  // its rect in a bar `width` wide
}  // namespace transport_bar

// A square button showing icons/<icon>.svg (or `glyph` without the file) in the skin's colour for its state
// (IconButton::icon: color; width: the icon's size, else --transport-icon-size); its action's text and shortcut are
// only in its tooltip.
class IconButton : public ui::Button {
public:
    IconButton(const std::string& icon, const std::string& glyph);
    void setIcon(const std::string& icon, const std::string& glyph);
    const std::string& iconName() const { return icon_; }
    const std::string& glyph() const { return glyph_; }
    void paint(Painter& p) override;

private:
    std::string icon_, glyph_;
};

// A keyboard shortcut without a button (QAction added to the bar only for its keys): the grid's keys.
class KeyAction {
public:
    KeyAction(ui::Widget* owner, const std::string& keys, ui::ShortcutScope scope = ui::ShortcutScope::Window);
    ui::Signal<> triggered;
    void trigger() { triggered.emit(); }
    const ui::KeySequence& shortcut() const { return seq_; }
    void showShortcut(const ui::KeySequence& k) {  // (as TransportAction's)
        shortcut_.reset();
        seq_ = k;
    }
private:
    ui::KeySequence seq_;
    std::unique_ptr<ui::Shortcut> shortcut_;
};

// What the Grid menu chose (main_window.py's change_grid arguments)
struct GridChange {
    enum What { Grid, Snap, Finer, Coarser, Follow } what = Grid;
    double grid = 0;    // Grid: the fixed step in beats (0: it follows the zoom)
    bool snap = true;   // Snap: snapping on or off; Follow: automation follows clips or not (auto_follow.h)
};

namespace transport_bar {
// The Grid menu (main_window.py's fill_grid_menu): following the zoom, the fixed steps, snapping, finer / coarser;
// choose(change) for the one chosen.
void fillGridMenu(ui::Menu& menu, const Timing& timing, const std::function<void(const GridChange&)>& choose);
}  // namespace transport_bar

// A box showing a value (the tempo, the time signature's two numbers, the position, the time): the wheel steps it
// (stepped(part, +1 / -1): part 0, or 1 for the signature's right number), a click types it (edit(part)). Its text
// shrinks to fit the box if the font is wider than the design's. Styled as TitleField (box, color, font,
// padding-left: where a left-aligned text starts; text-align: left or center) and ::divider (between two parts).
class TitleField : public ui::Widget {
public:
    TitleField(const std::string& name, const std::string& tip);
    std::vector<std::string> parts;                // one text, or two side by side (the signature: "4", "4")
    std::function<void(int part, int step)> stepped;
    std::function<void(int part)> edit;
    void setParts(const std::vector<std::string>& texts);
    void paint(Painter& p) override;
    bool mousePress(ui::MouseEvent& e) override;
    bool wheel(ui::WheelEvent& e) override;

private:
    int partAt(Point p) const;
};

// The load of the audio thread: "CPU %" and a bar as full as the average load (its tooltip: the numbers, the late
// buffers). Styled as TitleCpu (color, font), ::track (the bar's room: background-color) and ::bar (the load).
class TitleCpu : public ui::Widget {
public:
    TitleCpu();
    double load = 0;  // the average load, 0..1 (none: 0)
    void show(double current, double average, int late, bool running);
    void paint(Painter& p) override;
};

class TransportBar : public ui::Widget {
public:
    TransportBar();
    ~TransportBar() override;
    // shown: the title bar's
    std::unique_ptr<TransportAction> menuAction, optionsAction, viewAction, drawAction;  // ≡ ⚙ 👁 ✎
    std::unique_ptr<TransportAction> playAction, recordAction, stopAction;
    std::unique_ptr<TransportAction> minimiseAction, maximiseAction, closeAction;
    ui::Menu* menus[3] = {nullptr, nullptr, nullptr};  // what ≡, ⚙ and 👁 open (the main window's)
    MetronomeToggle* metronome;   // the turning bar: click = metronomeAction
    TitleField* signatureField;   // "4 │ 4"
    TitleField* bpmField;         // "120 BPM"
    ui::Button* tapButton;        // TAP: `pressed` is the tap (T presses it too)
    TitleField* positionField;    // "1 . 1 . 1"
    TitleField* timeField;        // "00:00:000"
    ui::Label* titleLabel;        // "Exbit - Untitled"
    ScopeView* spectrum = nullptr;  // the master's (made by the main window: they need the engine)
    ScopeView* waveform = nullptr;
    TitleCpu* cpu;
    IconButton* playButton;
    IconButton* recordButton;     // right-click (rightClicked): the main window opens its settings
    // kept for their actions and shortcuts, their buttons hidden (the menus have them: fillPlaybackMenu)
    std::unique_ptr<TransportAction> addFileAction, addAudioTrackAction, addMidiTrackAction, addReturnTrackAction;
    std::unique_ptr<TransportAction> startAction, loopAction, followAction;
    std::unique_ptr<TransportAction> keysAction, captureAction;  // ⌨ the computer keyboard (Ctrl+K), Capture (Ctrl+Alt+R)
    std::unique_ptr<TransportAction> metronomeAction;            // the metronome on or off (Ctrl+M)
    std::unique_ptr<TransportAction> beatsAction, thirdsAction;  // Bars and beats (B), Triplets (3)
    ui::Button* metronomeButton;  // (hidden) checkable; rightClicked: its sounds
    ui::SpinBox* bpmBox;          // (hidden) the tempo: the fields set it, the main window listens to it
    ui::SpinBox* signatureBox;    // (hidden) the time signature: beats per bar / unitBox
    ui::ComboBox* unitBox;        // (hidden; its denominator: 1, 2, 4, 8, 16, 32, the item data)
    std::map<std::string, std::unique_ptr<KeyAction>> gridActions;  // "finer", "coarser", "snap", "fixed"
    std::function<void(const GridChange&)> onGridChange;            // the Grid menu's choices (main window)
    // the song's key and scale, swing and what the transport follows: their menus' fillers (main window)
    std::function<void(ui::Menu&)> fillKeyMenu, fillSwingMenu, fillSyncMenu;
    std::string keyText = "Key", swingText = "Swing", syncText = "Sync";  // their menus' titles ("Key: C major")

    // ≡ → Playback: every control the bar doesn't show, with its keys (built each time it opens)
    void fillPlaybackMenu(ui::Menu& menu);
    void askTempo();                      // a click on the tempo: type it
    void askSignature();                  // a click on the time signature: type it ("7/8")
    void showTiming(const Timing& timing);   // the project's tempo and grid settings, without change signals
    // its keys as commands that can be rebound ("Transport/Play"…: ui/commands.h); they then work through it
    void registerCommands(commands::Registry& r);
    void setRecording(bool on);              // ● Rec lit while recording
    void setPlaying(bool playing);
    void setTime(double seconds, const Timing& timing);  // every frame: the position, the time, the metronome's turn
    void setTitleText(const std::string& projectName);  // "Exbit - <name>"
    // the status bar's message (or hint) in the title's place while there is one ("" the title again); `kept`: the
    // status bar's permanent text (the computer keyboard's), in the title's tooltip
    void showMessage(const std::string& message, const std::string& kept = "");
    void showWindowButtons();                // minimise, maximise, close: only while the window has Exbit's frame

    void paint(Painter& p) override;         // the bar's background
    Point sizeHint() const override;
    Point minimumSizeHint() const override;  // the left group and the window buttons
    void resized() override { arrange(); }
    void arrange();                          // every element at its place (PLACES) for the bar's width
    // the window's title bar: its empty room moves the window, a double click maximises, a right-click its menu
    bool mousePress(ui::MouseEvent& e) override;
    bool mouseMove(ui::MouseEvent& e) override;
    bool mouseRelease(ui::MouseEvent& e) override;
    bool mouseDoubleClick(ui::MouseEvent& e) override;
    bool contextMenu(ui::MouseEvent& e) override;

private:
    std::unique_ptr<ui::Shortcut> tapShortcut_;
    const Timing* timing_ = nullptr;      // as last shown (the grid menu is filled from it)
    bool playing_ = false;
    std::string projectName_ = "Untitled", message_, kept_;
    std::unique_ptr<TransportAction> hiddenButton(const std::string& text);
    std::unique_ptr<TransportAction> iconButton(const std::string& text, const std::string& icon, const std::string& glyph);
    void buildTimingControls();
    bool toFrame(ui::MouseEvent& e, bool (ui::Widget::*handler)(ui::MouseEvent&));  // (the window's TitleBar's)
};
