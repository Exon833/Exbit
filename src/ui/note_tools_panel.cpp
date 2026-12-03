#include "ui/note_tools_panel.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <random>

#include "core/util.h"
#include "model/chords.h"
#include "ui/midi_editor.h"
#include "ui/song_scale.h"
#include "ui/toolkit/layout.h"
#include "ui/toolkit/menu.h"
#include "ui/widgets.h"

using note_tools::Tool;

namespace {

// the note values a rate or grid can be, in beats
const char* const VALUES[] = {"1/4", "1/8", "1/16", "1/32"};
const double VALUE_BEATS[] = {1.0, 0.5, 0.25, 0.125};

struct Spin {
    const char* label = nullptr;  // null: not used by the tool
    double lo = 0, hi = 0, def = 0;
    const char* suffix = "";
    const char* tip = "";
};
struct Choice {
    const char* label = nullptr;
    std::vector<const char*> items;
    int def = 0;
};
struct ToolControls {
    Spin spins[NoteToolsPanel::SPINS];
    Choice choices[NoteToolsPanel::CHOICES];
    bool ends = false;  // Quantize's "ends too"
    int seedSpin = -1;  // the spin box New seed rolls (-1: none)
};

const char* const NOTE_TIP = "The note's MIDI number (60: C4, 36: C2, the usual kick)";
const char* const LOWEST_TIP = "The lowest note (its MIDI number; 60: C4)";
const char* const SEED_TIP = "Another number, other notes (the same number: the same notes)";
const Choice RATE = {"Rate", {VALUES[0], VALUES[1], VALUES[2], VALUES[3]}, 2};

const ToolControls& controlsOf(Tool t) {
    static const std::vector<ToolControls> all = [] {
        std::vector<ToolControls> v(note_tools::TOOL_COUNT);
        v[(int)Tool::Strum].spins[0] = {"Time per note", 1, 500, 30, " ms", "How much later each note of a chord starts"};
        v[(int)Tool::Strum].spins[1] = {"Curve", -100, 100, 0, " %", "0: even; above: slow then fast; below: fast then slow"};
        v[(int)Tool::Strum].choices[0] = {"Direction", {"Up (lowest first)", "Down (highest first)"}, 0};
        v[(int)Tool::Arpeggiate].spins[0] = {"Gate", 5, 100, 80, " %", "How long each note is, of the step"};
        v[(int)Tool::Arpeggiate].spins[1] = {"Seed", 0, 9999, 1, "", "Random: another number, another order"};
        v[(int)Tool::Arpeggiate].choices[0] = {"Rate", {VALUES[0], VALUES[1], VALUES[2], VALUES[3]}, 2};
        v[(int)Tool::Arpeggiate].choices[1] = {"Style", {"Up", "Down", "Up and down", "Random"}, 0};
        v[(int)Tool::Chop].spins[0] = {"Pieces", 2, 64, 2, "", "Into how many equal pieces"};
        v[(int)Tool::Chop].choices[0] = {"Chop into", {"Pieces", "Grid steps (the editor's grid)"}, 0};
        v[(int)Tool::Flam].spins[0] = {"Time", 1, 200, 20, " ms", "How long before the note its grace note starts"};
        v[(int)Tool::Flam].spins[1] = {"Velocity", 1, 100, 60, " %", "The grace note's velocity, of the note's"};
        v[(int)Tool::Quantize].spins[0] = {"Strength", 0, 100, 100, " %", "How far towards the grid (100 %: onto it)"};
        v[(int)Tool::Quantize].choices[0] = {"Grid", {"The editor's grid", VALUES[0], VALUES[1], VALUES[2], VALUES[3]}, 0};
        v[(int)Tool::Quantize].ends = true;
        v[(int)Tool::Humanize].spins[0] = {"Timing \xc2\xb1", 0, 100, 10, " ms", "Starts moved by up to this much"};
        v[(int)Tool::Humanize].spins[1] = {"Velocity \xc2\xb1", 0, 64, 10, "", "Velocities changed by up to this much"};
        v[(int)Tool::Humanize].spins[2] = {"Seed", 0, 9999, 1, "", "Another number, other changes"};
        v[(int)Tool::VelocityShape].spins[0] = {"From", 1, 127, 40, "", "The first note's velocity"};
        v[(int)Tool::VelocityShape].spins[1] = {"To", 1, 127, 120, "", "The last note's velocity"};
        v[(int)Tool::VelocityShape].spins[2] = {"Curve", -100, 100, 0, " %", "0: straight; above: rises early; below: late"};
        v[(int)Tool::Stretch].spins[0] = {"Factor", 10, 800, 200, " %", "200 %: twice as long (from the first note's start); 50 %: half"};
        ToolControls& rhythm = v[(int)Tool::Rhythm];
        rhythm.spins[0] = {"Note", 0, 127, 36, "", NOTE_TIP};
        rhythm.spins[1] = {"Steps", 1, 64, 16, "", "How long the pattern is before it repeats"};
        rhythm.spins[2] = {"Hits", 0, 64, 5, "", "How many of its steps play"};
        rhythm.spins[3] = {"Seed", 0, 9999, 1, "", "Which steps play: another number, another pattern"};
        rhythm.choices[0] = RATE;
        rhythm.seedSpin = 3;
        ToolControls& euclid = v[(int)Tool::Euclidean];
        euclid.spins[0] = rhythm.spins[0];
        euclid.spins[1] = rhythm.spins[1];
        euclid.spins[2] = {"Hits", 0, 64, 5, "", "How many of its steps play, spread as evenly as they go"};
        euclid.spins[3] = {"Rotation", 0, 63, 0, " steps", "The pattern turned round by so many steps"};
        euclid.choices[0] = RATE;
        ToolControls& seed = v[(int)Tool::Seed];
        seed.spins[0] = {"Lowest note", 0, 127, 60, "", LOWEST_TIP};
        seed.spins[1] = {"Range", 1, 48, 12, " semitones", "How far above the lowest note they may go"};
        seed.spins[2] = {"Density", 1, 100, 50, " %", "How many of the steps get a note"};
        seed.spins[3] = {"Seed", 0, 9999, 1, "", SEED_TIP};
        seed.choices[0] = RATE;
        seed.seedSpin = 3;
        ToolControls& shape = v[(int)Tool::Shape];
        shape.spins[0] = seed.spins[0];
        shape.spins[1] = seed.spins[1];
        shape.spins[2] = {"Seed", 0, 9999, 1, "", "Random walk: another number, another line"};
        shape.choices[0] = {"Contour", {"Rise", "Fall", "Arch", "Valley", "Wave", "Random walk"}, 0};
        shape.choices[1] = RATE;
        shape.seedSpin = 2;
        ToolControls& stacks = v[(int)Tool::Stacks];
        stacks.spins[0] = {"Lowest note", 0, 127, 48, "", "Where the chords start (MIDI number; 48: C3)"};
        stacks.spins[1] = {"Adventure", 0, 100, 30, " %", "0 %: the usual chord moves; 100 %: surprising ones"};
        stacks.spins[2] = {"Seed", 0, 9999, 1, "", "Another number, another progression"};
        stacks.choices[0] = {"Chords", {"Triads", "Sevenths"}, 0};
        stacks.seedSpin = 2;
        ToolControls& riff = v[(int)Tool::Riff];
        riff.spins[0] = seed.spins[0];
        riff.spins[1] = seed.spins[1];
        riff.spins[2] = {"Density", 1, 100, 70, " %", "How many of the steps play (a bar's first always does)"};
        riff.spins[3] = {"Seed", 0, 9999, 1, "", "Another number, another riff (chords and pattern)"};
        riff.choices[0] = RATE;
        riff.choices[1] = {"Chords", {"Conventional", "Adventurous"}, 0};
        riff.seedSpin = 3;
        ToolControls& pick = v[(int)Tool::Select];
        pick.spins[0] = {"Lowest note", 0, 127, 0, "", "Notes below this aren't picked (MIDI number; 60: C4)"};
        pick.spins[1] = {"Highest note", 0, 127, 127, "", "Notes above this aren't picked"};
        pick.spins[2] = {"Lowest velocity", 1, 127, 1, "", "Quieter notes aren't picked"};
        pick.spins[3] = {"Highest velocity", 1, 127, 127, "", "Louder notes aren't picked"};
        pick.choices[0] = {"Which", {"Every one", "Every 2nd", "Every 3rd", "Every 4th"}, 0};
        pick.choices[1] = {"Where", {"Anywhere", "On a beat", "Off the beats"}, 0};
        return v;
    }();
    return all[(size_t)std::clamp((int)t, 0, note_tools::TOOL_COUNT - 1)];
}

// each tool's controls as last set (the spins, the choices, ends), while the program runs
constexpr size_t VALUES_KEPT = NoteToolsPanel::SPINS + NoteToolsPanel::CHOICES + 1;
using Values = std::array<double, VALUES_KEPT>;
std::map<int, Values>& remembered() {
    static std::map<int, Values> m;
    return m;
}
int gLastTool = 0;

// a tool's controls as they start
Values defaults(Tool t) {
    const ToolControls& c = controlsOf(t);
    Values v{};
    for (int i = 0; i < NoteToolsPanel::SPINS; ++i) v[(size_t)i] = c.spins[i].def;
    for (int i = 0; i < NoteToolsPanel::CHOICES; ++i) v[(size_t)(NoteToolsPanel::SPINS + i)] = c.choices[i].def;
    return v;
}

// the grid notes go to: `beats` long (0: the editor's grid at its zoom, as Quantize in its toolbar)
void gridOf(const MidiEditor& ed, double beats, note_tools::Params& p) {
    const Timing& timing = ed.project.timing;
    double origin = ed.originS();
    if (beats > 0) {
        p.onGrid = [&timing, origin, beats](double t) {
            return timing.secondsAt(std::nearbyint(timing.beatAt(origin + t) / beats) * beats) - origin;
        };
        p.stepAt = [&timing, origin, beats](double t) {
            return timing.secondsAt(timing.beatAt(origin + t) + beats) - origin - t;
        };
        return;
    }
    double step = ed.stepS(), pps = ed.pps;
    p.onGrid = [&timing, origin, step, pps](double t) {
        return timing.beats ? timing.snap(origin + t, pps) - origin : std::nearbyint((origin + t) / step) * step - origin;
    };
    p.stepAt = [&ed](double t) { return ed.stepS(t); };
}

}  // namespace

// =================================================================================================
// the panel
// =================================================================================================

NoteToolsPanel::NoteToolsPanel(MidiEditor* editor_) : ui::Dialog(editor_, "Note tools", 320, 260), editor(editor_) {
    deleteOnClose = true;
    ui::FormLayout* form = ui::styleRoom(ui::form(this, 11, 6), computedStyle());
    tool = add<ui::ComboBox>();
    for (int i = 0; i < note_tools::TOOL_COUNT; ++i) tool->addItem(note_tools::toolName((Tool)i));
    tool->setToolTip("What to do to the notes: the result shows ghosted in the editor until Apply");
    form->addRow("Tool", tool);
    target = add<ui::Label>("");
    form->addRow(target);
    for (int i = 0; i < SPINS; ++i) {
        labels[i] = add<ui::Label>("");
        spins[i] = add<ui::SpinBox>();
        spins[i]->setKeyboardTracking(true);
        spins[i]->valueChanged.connect([this](double) { updatePreview(); });
        form->addRow(labels[i], spins[i]);
    }
    for (int i = 0; i < CHOICES; ++i) {
        labels[SPINS + i] = add<ui::Label>("");
        choices[i] = add<ui::ComboBox>();
        choices[i]->currentIndexChanged.connect([this](int) { updatePreview(); });
        form->addRow(labels[SPINS + i], choices[i]);
    }
    ends = add<ui::CheckBox>("Quantize the ends too");
    ends->toggled.connect([this](bool) { updatePreview(); });
    form->addRow(ends);
    dice = add<ui::Button>("New seed");
    dice->setToolTip("Roll the dice: another seed, other notes");
    dice->clicked.connect([this] {
        int which = controlsOf((Tool)tool->currentIndex()).seedSpin;
        if (which >= 0) spins[which]->setValue((double)(std::random_device{}() % 10000));
    });
    form->addRow(dice);
    auto* buttons = add<ui::ButtonBox>(ui::ButtonBox::Cancel);
    applyButton = buttons->addButton("Apply", 1);
    buttons->accepted.connect([this] { apply(); });
    buttons->rejected.connect([this] { reject(); });
    form->addRow(buttons);
    setTool((Tool)gLastTool);
    tool->currentIndexChanged.connect([this](int i) {
        remember();
        setTool((Tool)i);
    });
}

NoteToolsPanel::~NoteToolsPanel() {
    if (editor && editor->toolsPanel == this) editor->toolsPanel = nullptr;
}

void NoteToolsPanel::remember() {
    Values v{};
    for (int i = 0; i < SPINS; ++i) v[(size_t)i] = spins[i]->value();
    for (int i = 0; i < CHOICES; ++i) v[(size_t)(SPINS + i)] = (double)choices[i]->currentIndex();
    v[VALUES_KEPT - 1] = ends->isChecked() ? 1.0 : 0.0;
    remembered()[gLastTool] = v;
}

void NoteToolsPanel::setTool(Tool t) {
    gLastTool = (int)t;
    tool->setCurrentIndexSilently((int)t);
    const ToolControls& c = controlsOf(t);
    auto it = remembered().find((int)t);
    Values v = it != remembered().end() ? it->second : defaults(t);
    for (int i = 0; i < SPINS; ++i) {
        const Spin& s = c.spins[i];
        bool used = s.label != nullptr;
        labels[i]->setVisible(used);
        spins[i]->setVisible(used);
        if (!used) continue;
        labels[i]->setText(s.label);
        spins[i]->setRange(s.lo, s.hi);
        spins[i]->setSuffix(s.suffix);
        spins[i]->setToolTip(s.tip);
        spins[i]->setValueSilently(std::clamp(v[(size_t)i], s.lo, s.hi));
    }
    for (int i = 0; i < CHOICES; ++i) {
        const Choice& ch = c.choices[i];
        bool used = ch.label != nullptr;
        labels[SPINS + i]->setVisible(used);
        choices[i]->setVisible(used);
        if (!used) continue;
        labels[SPINS + i]->setText(ch.label);
        choices[i]->clear();
        for (const char* item : ch.items) choices[i]->addItem(item);
        choices[i]->setCurrentIndexSilently(std::clamp((int)v[(size_t)(SPINS + i)], 0, (int)ch.items.size() - 1));
    }
    ends->setVisible(c.ends);
    ends->setCheckedSilently(c.ends && v[VALUES_KEPT - 1] != 0);
    dice->setVisible(c.seedSpin >= 0);
    adjustSize();
    updatePreview();
}

note_tools::Params NoteToolsPanel::params() const {
    note_tools::Params p;
    p.tool = (Tool)std::clamp(tool->currentIndex(), 0, note_tools::TOOL_COUNT - 1);
    double a = spins[0]->value(), b = spins[1]->value(), c = spins[2]->value(), d = spins[3]->value();
    int x = std::max(0, choices[0]->currentIndex()), y = std::max(0, choices[1]->currentIndex());
    if (!editor) return p;
    const Timing& timing = editor->project.timing;
    // shortcut: rates and bars in seconds at the tempo where the clip starts (a tempo change inside it isn't followed)
    double beatS = timing.beatSAt(editor->originS());
    if (std::optional<midi_editor::Steps> steps = editor->scale()) p.scale = *steps;
    p.key = song_scale::keyOf(editor->project, *editor->clip);
    if (note_tools::generates(p.tool)) {  // (across the part of the clip that plays)
        editor->toolSpanS(p.fromS, p.toS);
        p.beatS = beatS;
        p.beatsPerBar = timing.beatsPerBar;
        p.velocity = editor->lastVelocity;
        p.stepS = VALUE_BEATS[std::min(x, 3)] * beatS;
    }
    switch (p.tool) {
    case Tool::Strum:
        p.strumS = a / 1000;
        p.curve = b / 100;
        p.down = x == 1;
        break;
    case Tool::Arpeggiate:
        p.gate = a / 100;
        p.seed = (uint32_t)std::max(0.0, b);
        p.rateS = VALUE_BEATS[std::min(x, 3)] * beatS;
        p.style = (note_tools::ArpStyle)std::min(y, 3);
        break;
    case Tool::Chop: {
        p.pieces = (int)std::lround(a);
        if (x == 1) {  // (the grid step where the first of the notes starts)
            double first = 1e300;
            for (int i : editor->toolTargets()) first = std::min(first, editor->notes[(size_t)i].start);
            p.chopStepS = editor->stepS(first < 1e300 ? first : 0.0);
        }
        break;
    }
    case Tool::Flam:
        p.flamS = a / 1000;
        p.flamVelocity = b / 100;
        break;
    case Tool::Quantize:
        p.strength = a / 100;
        p.ends = ends->isChecked();
        gridOf(*editor, x == 0 ? 0.0 : VALUE_BEATS[std::min(x - 1, 3)], p);
        break;
    case Tool::Humanize:
        p.timingS = a / 1000;
        p.velocityRange = b;
        p.seed = (uint32_t)std::max(0.0, c);
        break;
    case Tool::VelocityShape:
        p.from = a;
        p.to = b;
        p.curve = c / 100;
        break;
    case Tool::Stretch: p.factor = a / 100; break;
    case Tool::Rhythm: case Tool::Euclidean:
        p.pitch = (int)a;
        p.steps = (int)b;
        p.pulses = (int)c;
        if (p.tool == Tool::Rhythm) p.seed = (uint32_t)std::max(0.0, d);
        else p.rotation = (int)d;
        break;
    case Tool::Seed: case Tool::Riff:
        p.pitch = (int)a;
        p.range = (int)b;
        p.density = c / 100;
        p.seed = (uint32_t)std::max(0.0, d);
        p.adventure = y == 1 ? 0.8 : 0.2;
        break;
    case Tool::Shape:
        p.pitch = (int)a;
        p.range = (int)b;
        p.seed = (uint32_t)std::max(0.0, c);
        p.contour = (note_tools::Contour)std::min(x, 5);
        p.stepS = VALUE_BEATS[std::min(y, 3)] * beatS;
        break;
    case Tool::Stacks:
        p.pitch = (int)a;
        p.adventure = b / 100;
        p.seed = (uint32_t)std::max(0.0, c);
        p.chordNotes = x == 1 ? 4 : 3;
        break;
    case Tool::Select:
        p.lowPitch = (int)std::min(a, b);
        p.highPitch = (int)std::max(a, b);
        p.lowVelocity = std::min(c, d);
        p.highVelocity = std::max(c, d);
        p.everyNth = x + 1;
        p.where = y;
        gridOf(*editor, 1.0, p);  // (on a beat: a beat's line nearest)
        break;
    default: break;  // (Legato, Reverse, Invert: nothing to set)
    }
    return p;
}

std::vector<int> NoteToolsPanel::targets() const {
    if (!editor) return {};
    if (!note_tools::generates((Tool)tool->currentIndex())) return editor->toolTargets();
    std::vector<int> out;
    for (int i : editor->selected)
        if (i >= 0 && i < (int)editor->notes.size()) out.push_back(i);
    return out;
}

void NoteToolsPanel::updatePreview() {
    if (!editor) return;
    std::vector<int> on = targets();
    note_tools::Params p = params();
    size_t all = editor->notes.size();
    std::string count = std::to_string(on.size()), whichNotes;
    if (note_tools::generates(p.tool)) {
        whichNotes = on.empty() ? "Adds to the clip's " + std::to_string(all) + " notes"
                                : "Replaces the " + count + " selected notes";
        if (p.scale.empty()) whichNotes += " (no scale chosen: C major)";
    } else {
        whichNotes = std::string(p.tool == Tool::Select ? "Picks from " : "On ") +
                     (editor->selected.empty() ? "all " + count + " notes" : "the " + count + " selected notes");
    }
    target->setText(whichNotes);
    editor->preview.clear();
    if (p.tool == Tool::Select) {  // (the notes it would pick, drawn over themselves)
        for (int i : note_tools::select(editor->notes, on, p)) editor->preview.push_back(editor->notes[(size_t)i]);
    } else {
        note_tools::Result r = note_tools::apply(editor->notes, on, p);
        std::vector<char> isTarget(all, 0);
        for (int i : on) isTarget[(size_t)i] = 1;
        for (size_t k = 0; k < r.notes.size(); ++k)
            if (r.from[k] < 0 || isTarget[(size_t)r.from[k]]) editor->preview.push_back(r.notes[k]);
    }
    editor->refresh();
}

void NoteToolsPanel::apply() {
    if (editor) {
        note_tools::Params p = params();
        remember();
        MidiEditor* ed = editor;
        ed->preview.clear();
        if (p.tool == Tool::Select) {
            std::vector<int> picked = note_tools::select(ed->notes, targets(), p);
            ed->selected = std::set<int>(picked.begin(), picked.end());
            util::debugf("MIDI editor: Select picked %zu notes\n", picked.size());
            ed->refresh();
        } else {
            ed->applyResult(note_tools::apply(ed->notes, targets(), p), note_tools::toolName(p.tool));
        }
    }
    accept();
}

void NoteToolsPanel::done(int result) {
    if (editor) {
        remember();
        if (editor->toolsPanel == this) editor->toolsPanel = nullptr;
        editor->preview.clear();
        editor->refresh();
        util::debugf("note tools: %s\n", result == Accepted ? "applied" : "cancelled (the preview dropped)");
    }
    editor = nullptr;
    ui::Dialog::done(result);
}

// =================================================================================================
// the MIDI editor's tool commands (midi_editor.h)
// =================================================================================================

void MidiEditor::toolSpanS(double& from, double& to) const {
    windowS(from, to);  // (a MIDI clip's window also covers its notes' release tail: its length is the music)
    if (clip->lengthS > 0) to = std::min(to, std::max(from, clip->lengthS));
    from = std::max(0.0, from);
}

std::vector<int> MidiEditor::toolTargets() const {
    std::vector<int> out;
    for (int i : selected)
        if (i >= 0 && i < (int)notes.size()) out.push_back(i);
    if (out.empty())
        for (int i = 0; i < (int)notes.size(); ++i) out.push_back(i);
    return out;
}

void MidiEditor::openTools() {
    if (!toolsPanel) {
        toolsPanel = new NoteToolsPanel(this);
        toolsPanel->open();
        Rect g = screenGeometry();  // (beside the editor, at its right)
        toolsPanel->moveWindow(g.x + g.w + 8, g.y);
        util::debugf("note tools: opened on \"%s\"\n", clip ? clip->name.c_str() : "");
    }
    toolsPanel->updatePreview();
    toolsPanel->raiseWindow();
}

void MidiEditor::cancelPreview() {
    if (toolsPanel) toolsPanel->reject();  // (done(): the preview goes)
    toolsPanel = nullptr;
    preview.clear();
}

bool MidiEditor::applyResult(const note_tools::Result& r, const char* what) {
    bool changed = r.notes.size() != notes.size();
    for (size_t k = 0; !changed && k < r.notes.size(); ++k) {
        if (r.from[k] < 0) {  // (a note made: a generator's)
            changed = true;
            break;
        }
        const Note &a = r.notes[k], &b = notes[(size_t)r.from[k]];
        changed = a.start != b.start || a.end != b.end || a.pitch != b.pitch || a.velocity != b.velocity;
    }
    util::debugf("MIDI editor: %s: %zu notes -> %zu%s\n", what, notes.size(), r.notes.size(),
                 changed ? "" : " (nothing changed)");
    if (!changed) return false;
    std::set<int> chosen, offs;
    for (size_t k = 0; k < r.notes.size(); ++k) {
        if (r.from[k] < 0 || selected.count(r.from[k])) chosen.insert((int)k);  // (notes made: selected, to edit on)
        if (off.count(r.from[k])) offs.insert((int)k);
    }
    notes = r.notes;
    selected = std::move(chosen);
    off = std::move(offs);
    commit();
    return true;
}

void MidiEditor::quantize(double strength) {
    note_tools::Params p;
    p.tool = Tool::Quantize;
    p.strength = strength;
    p.ends = quantizeEnds && quantizeEnds->checked;
    gridOf(*this, 0.0, p);
    applyResult(note_tools::apply(notes, toolTargets(), p), "Quantize");
}

void MidiEditor::splitNotes(double at, const std::vector<int>& which) {
    applyResult(note_tools::split(notes, which, at), "Split");
}

void MidiEditor::splitAtKeyCursor() {
    startKeyCursor();
    std::vector<int> which;
    for (int i : selected)
        if (i < (int)notes.size()) which.push_back(i);
    if (which.empty()) which = note_tools::row(notes, keyPitch);  // (none selected: the cursor's row)
    splitNotes(keyT, which);
}

void MidiEditor::joinNotes() { applyResult(note_tools::join(notes, toolTargets()), "Join"); }

void MidiEditor::selectRow(int pitch, bool add) {
    if (!add) selected.clear();
    for (int i : note_tools::row(notes, pitch)) selected.insert(i);
    util::debugf("MIDI editor: the row of %s selected (%zu notes)\n", midi_editor::noteName(pitch).c_str(),
                 selected.size());
    refresh();
}

void MidiEditor::removeOverlaps() { applyResult(note_tools::removeOverlaps(notes, toolTargets()), "Remove overlaps"); }

void MidiEditor::legatoAll() { applyResult(note_tools::legato(notes, toolTargets()), "Legato"); }

void MidiEditor::transform(Tool t, double factor) {
    note_tools::Params p;
    p.tool = t;
    p.factor = factor;
    if (std::optional<midi_editor::Steps> steps = scale()) p.scale = *steps;  // (Invert stays on the scale)
    applyResult(note_tools::apply(notes, toolTargets(), p),
                t != Tool::Stretch ? note_tools::toolName(t) : factor > 1 ? "Double" : "Halve");
}

void MidiEditor::rotateNotes(int dir, std::vector<int> which) {
    if (which.empty()) which = toolTargets();
    double from = 0, to = 0;
    toolSpanS(from, to);
    applyResult(note_tools::rotate(notes, which, dir * stepS(from), from, to), "Rotate");
}

void MidiEditor::openToolsOn(Tool t) {
    openTools();
    if (toolsPanel) toolsPanel->setTool(t);
}

void MidiEditor::fillRow(int pitch, int everyN) {
    note_tools::Params p;
    p.tool = Tool::Euclidean;  // (one hit in every N steps)
    p.pitch = pitch;
    p.steps = everyN;
    p.pulses = 1;
    toolSpanS(p.fromS, p.toS);
    p.stepS = stepS(p.fromS);
    p.gate = 1;  // (a pad's note: the whole step)
    p.velocity = lastVelocity;
    applyResult(note_tools::apply(notes, note_tools::row(notes, pitch), p),
                ("Fill every " + std::to_string(everyN) + " steps").c_str());
}

void MidiEditor::euclidRow(int pitch) {
    std::vector<int> row = note_tools::row(notes, pitch);
    selected = std::set<int>(row.begin(), row.end());  // (replaced by what it makes)
    openToolsOn(Tool::Euclidean);
    if (toolsPanel) toolsPanel->spins[0]->setValue(pitch);
}

void MidiEditor::setPaint(bool on) {
    paint = on && !stepsView;  // (the piano roll's; Steps paints already)
    if (paint && knife) setKnife(false);
    syncHint();
    util::debugf("MIDI editor: the paint tool %s\n", paint ? "on" : "off");
    refresh();
}

bool MidiEditor::paintAt(Point pos, int mods) {
    double t = tAt(pos.x);
    if (pos.x < midi_editor::keysW() || t < 0) return false;
    std::vector<int> pitches = stamped(onScale(pitchAt(pos.y), mods));
    bool changed = false;
    if (mods & plat::ModShift) {  // monophonic: the other notes sounding in this step go
        std::pair<double, double> cell = stepCell(t);
        std::set<int> gone;
        for (size_t i = 0; i < notes.size(); ++i)
            if (notes[i].start < cell.second - 1e-9 && notes[i].end > cell.first + 1e-9 &&
                std::find(pitches.begin(), pitches.end(), (int)notes[i].pitch) == pitches.end())
                gone.insert((int)i);
        if (!gone.empty()) eraseNotes(gone), changed = true;
    }
    for (int pitch : pitches)
        if (setCell(pitch, t, true)) {
            selected.insert((int)notes.size() - 1);
            soundBriefly(pitch, lastVelocity, midi_editor::NOTE_SOUND_S);
            changed = true;
        }
    return changed;
}

void MidiEditor::setStepInput(bool on) {
    stepInput = on;
    stepHeld_.clear();
    stepChord_.clear();
    if (on) startKeyCursor();
    syncHint();
    util::debugf("MIDI editor: step input %s (at %.3f s)\n", on ? "on" : "off", keyT);
    refresh();
}

void MidiEditor::stepNote(int pitch, int velocity) {
    if (!stepInput || pitch < 0 || pitch > 127) return;
    if (velocity > 0) {  // (a chord gathers until every key is let go)
        stepHeld_.insert(pitch);
        stepChord_[pitch] = velocity;
        return;
    }
    stepHeld_.erase(pitch);
    if (!stepHeld_.empty() || stepChord_.empty()) return;
    startKeyCursor();
    double start = std::max(0.0, keyT), end = start + stepS(start);
    selected.clear();  // (nothing selected: the arrows go on moving the cursor)
    for (auto& [notePitch, noteVelocity] : stepChord_) {
        Note n;
        n.start = start;
        n.end = end;
        n.pitch = notePitch;
        n.velocity = noteVelocity;
        notes.push_back(n);
    }
    util::debugf("MIDI editor: step input wrote %zu notes at %.3f s\n", stepChord_.size(), start);
    keyPitch = stepChord_.begin()->first;
    stepChord_.clear();
    keyT = end;  // (on to the next step)
    commit();
    refresh();
}

std::string MidiEditor::chordName() const {
    std::vector<int> pitches;
    for (int i : selected)
        if (i >= 0 && i < (int)notes.size()) pitches.push_back((int)notes[(size_t)i].pitch);
    return ::chords::name(pitches);
}

std::vector<int> MidiEditor::chordBefore(double t) const {
    double latest = -1;
    for (const Note& n : notes)
        if (n.start < t - note_tools::CHORD_S) latest = std::max(latest, n.start);
    std::vector<int> out;
    for (const Note& n : notes)
        if (latest >= 0 && n.start >= latest - note_tools::CHORD_S && n.start <= latest) out.push_back((int)n.pitch);
    return out;
}

void MidiEditor::toolsMenu(ui::Menu& menu) {
    menu.addAction("Tools\xe2\x80\xa6", [this] { openTools(); });
    menu.addAction("Generate notes\xe2\x80\xa6 (rhythm, euclidean, seed, shape, stacks, riff)",
                   [this] { openToolsOn(note_tools::generates((Tool)gLastTool) ? (Tool)gLastTool : Tool::Riff); });
    menu.addAction("Select notes by\xe2\x80\xa6 (pitch, velocity, every Nth, beat)",
                   [this] { openToolsOn(Tool::Select); });
    menu.addSeparator();
    menu.addAction("Reverse", [this] { transform(Tool::Reverse); });
    menu.addAction("Invert (upside down)", [this] { transform(Tool::Invert); });
    menu.addAction("Double (\xc3\x97" "2)\t*", [this] { transform(Tool::Stretch, 2.0); });
    menu.addAction("Halve (\xc3\xb7" "2)\t/", [this] { transform(Tool::Stretch, 0.5); });
    menu.addAction("Rotate a step later\tCtrl+Shift+Right", [this] { rotateNotes(1); });
    menu.addAction("Rotate a step earlier\tCtrl+Shift+Left", [this] { rotateNotes(-1); });
    menu.addSeparator();
    menu.addAction("Remove overlaps (same pitch)", [this] { removeOverlaps(); });
    menu.addAction("Legato (all pitches)", [this] { legatoAll(); });
    menu.addAction("Join notes\tCtrl+J", [this] { joinNotes(); });
    menu.addAction(std::string(knife ? "Put the knife away" : "Knife: cut notes") + "\tK", [this] { setKnife(!knife); });
    menu.addAction("Split at the cursor", [this] { splitAtKeyCursor(); });
    menu.addAction("Select the cursor's row\tP", [this] {
        startKeyCursor();
        selectRow(keyPitch, false);
    });
    menu.addSeparator();
    menu.addAction(std::string(paint ? "Stop painting" : "Paint: drag to add notes") + "\tB",
                   [this] { setPaint(!paint); });
    menu.addAction(std::string(stepInput ? "Stop step input" : "Step input from a MIDI keyboard") + "\tI",
                   [this] { setStepInput(!stepInput); });
    menu.addSeparator();
    menu.addAction("Group the selected notes: play all or none", [this] { groupSelected(false); });
    menu.addAction("Group the selected notes: play one of them", [this] { groupSelected(true); });
    menu.addAction("Ungroup the selected notes", [this] { ungroupSelected(); });
}

void MidiEditor::groupSelected(bool playOne) {
    int group = 0;  // (a new one: after every group used)
    for (const Note& n : notes) group = std::max(group, n.group);
    bool any = false;
    for (int i : selected)
        if (i >= 0 && i < (int)notes.size()) {
            notes[(size_t)i].group = group + 1;
            notes[(size_t)i].playOne = playOne;
            any = true;
        }
    util::debugf("MIDI editor: %zu notes grouped (group %d, %s)\n", selected.size(), group + 1,
                 playOne ? "play one" : "play all");
    if (any) commit();
}

void MidiEditor::ungroupSelected() {
    bool any = false;
    for (int i : selected)
        if (i >= 0 && i < (int)notes.size() && notes[(size_t)i].group) {
            notes[(size_t)i].group = 0;
            notes[(size_t)i].playOne = false;
            any = true;
        }
    if (any) commit();
}

ui::Button* MidiEditor::buildToolsButton() {
    toolsButton = ui::toolButton(this, "Tools", [this] { openTools(); },
                                 "Strum, arpeggiate, chop, flam, quantize, humanize, reverse, invert or stretch the "
                                 "selected notes (none selected: all), generate new ones (rhythm, euclidean, seed, "
                                 "shape, stacks, riff) or select by criteria, previewed before Apply (F2); \xe2\x96\xbe "
                                 "for one-click reverse, invert, \xc3\x97" "2, \xc3\xb7" "2, rotate, overlaps, join, "
                                 "the knife, paint and step input");
    ui::Menu* menu = widgets::ownedMenu(toolsButton);
    menu->aboutToShow = [this](ui::Menu* m) {
        m->clear();
        toolsMenu(*m);
    };
    toolsButton->setMenu(menu, true);  // (MenuButtonPopup)
    return toolsButton;
}
