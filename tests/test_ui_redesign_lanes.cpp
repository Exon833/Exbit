// The redesign's track headers and master section (ui/lane_panel_header.h THE HEADER, ui/lanes.h THE MASTER
// SECTION; the design: Exbit-Style.svg at 1920 × 1080) in the Exbit skin's lane rules (data/skins/exbit-lanes.css):
// each control where the design has it (±2 px), every control the design leaves out still reachable (a menu entry or
// a tooltip), ✕ undone by Edit → Undo, and the --tui's rows (M S ● FX, the master's). Pictures of it at 1920 × 1080
// and enlarged crops go to build/ui-samples/redesign/lanes*.png.
#include <algorithm>
#include <cstdio>
#include <functional>
#include <string>

#include "audio/engine.h"
#include "check.h"
#include "core/css.h"
#include "core/util.h"
#include "gfx/image.h"
#include "model/history.h"
#include "ui/lane_panel.h"
#include "ui/lanes.h"
#include "ui/master_strip.h"
#include "ui/record_arm.h"
#include "ui/solo_button.h"
#include "ui/theme.h"
#include "ui/timeline.h"
#include "ui/timing_rows.h"
#include "ui/toolkit/menu.h"
#include "ui/transport_bar.h"
#include "ui/widgets.h"

namespace {

const std::string SAMPLES = "build/ui-samples/redesign";

// every widget of type T under root
template <class T>
std::vector<T*> findAll(ui::Widget* root) {
    std::vector<T*> out;
    std::function<void(ui::Widget*)> walk = [&](ui::Widget* w) {
        for (auto& c : w->children()) {
            if (auto* t = dynamic_cast<T*>(c.get())) out.push_back(t);
            walk(c.get());
        }
    };
    walk(root);
    return out;
}

// the visible button of a row showing `text` ("" with an icon: the first of them that is checkable or not, as asked)
ui::Button* buttonOf(ui::Widget* row, const std::string& text, bool checkable = false) {
    for (auto* b : findAll<ui::Button>(row))
        if (b->isVisible() && b->text() == text && (!text.empty() || b->isCheckable() == checkable)) return b;
    return nullptr;
}

// the row's button of that objectName ("automation", "remove")
ui::Button* named(ui::Widget* row, const std::string& name) {
    for (auto* b : findAll<ui::Button>(row))
        if (b->objectName == name) return b;
    return nullptr;
}

// a widget's place in its row against the design's (px from the row's top left), within ±2 px
void nearDesign(ui::Widget* w, double x, double y, double width, double height, const char* what) {
    CHECK(w != nullptr);
    if (!w) return;
    Rect g = w->geometry();
    bool ok = std::fabs(g.x - x) <= 2 && std::fabs(g.y - y) <= 2 && std::fabs(g.w - width) <= 2 &&
              std::fabs(g.h - height) <= 2;
    if (!ok)
        std::fprintf(stderr, "  %s at (%d, %d, %d × %d), the design's (%.1f, %.1f, %.1f × %.1f)\n", what, g.x, g.y, g.w,
                     g.h, x, y, width, height);
    CHECK(ok);
}

// the menu's entries starting with `prefix` (in its submenus too)
bool hasEntry(const ui::Menu& menu, const std::string& prefix) {
    for (auto& a : menu.actions()) {
        if (a->text.compare(0, prefix.size(), prefix) == 0) return true;
        if (a->submenu && hasEntry(*a->submenu, prefix)) return true;
    }
    return false;
}

// the Exbit skin over default.css (exbit.css, which imports the lane rules; without it, the lane rules alone)
void useExbitLanes() {
    std::string text, file = "exbit.css";
    if (!util::readFile("data/skins/" + file, text)) CHECK(util::readFile("data/skins/" + (file = "exbit-lanes.css"), text));
    std::printf("  the skin: %s\n", file.c_str());
    std::vector<css::Problem> problems;
    css::ParseOptions options;
    options.baseDir = "data/skins";
    options.readFile = [](const std::string& path, std::string& out) { return util::readFile(path, out); };
    css::SheetPtr lanesSheet = css::parse(text, file, problems, options);
    for (auto& p : problems) std::fprintf(stderr, "  exbit-lanes.css: %s\n", p.message.c_str());
    CHECK(problems.empty());
    theme::setStyles({theme::builtinSheet(), lanesSheet});
}

// an image `scale` times as large, each pixel a block (no blurring: the crops are looked at closely)
Image enlarged(const Image& img, int scale) {
    Image out(img.width() * scale, img.height() * scale);
    for (int y = 0; y < out.height(); ++y)
        for (int x = 0; x < out.width(); ++x) out.setPixel(x, y, img.pixel(x / scale, y / scale));
    return out;
}

struct Screen {  // the design's layout at 1920 × 1080: the timeline, the master section's rows and the track rows
    Project project;
    audio::Engine engine{project};
    TrackPtr audio, midi;
    ui::Window win{plat::WindowOptions{}};
    Timeline* timeline = nullptr;
    std::unique_ptr<MasterStrip> master;
    TimingLaneRow* bpm = nullptr;
    TimingLaneRow* volume = nullptr;  // (Master - Volume, Master - Pan: under it)
    TimingLaneRow* pan = nullptr;
    LanePanel* panel = nullptr;
    Screen() {
        audio = project.addTrack(Kind::Audio);
        audio->name = "Audio lane 1";
        midi = project.addTrack(Kind::Midi);
        midi->name = "MIDI lane 1";
        midi->needsInstrument = false;
        lanes::setTempoLaneShown(true);
        win.resizeWindow(1920, 1080);
        auto* scroll = win.add<TimelineView>();
        scroll->setGeometry(288, 25, 1920 - 288 - lane_panel::panelWidth(), 1080 - 25);
        timeline = scroll->makeContent<Timeline>(project, engine, scroll);
        master = std::make_unique<MasterStrip>(engine, [] {});
        win.adopt(master->releaseFrame());
        ui::Widget* masterRow = master->frame;
        int x = 1920 - lane_panel::panelWidth();
        masterRow->setGeometry(x, 25, lane_panel::panelWidth(), lanes::masterHeight());
        bpm = win.add<TimingLaneRow>(TimingLaneRow::Kind::Tempo, *timeline, [] { lanes::setTempoLaneShown(false); });
        bpm->setGeometry(x, 25 + lanes::tempoLaneTop(), lane_panel::panelWidth(), lanes::tempoLaneHeight());
        volume = win.add<TimingLaneRow>(TimingLaneRow::Kind::Volume, *timeline, [] { lanes::setTempoLaneShown(false); });
        volume->setGeometry(x, 25 + lanes::masterLanesTop(), lane_panel::panelWidth(), lanes::tempoLaneHeight());
        pan = win.add<TimingLaneRow>(TimingLaneRow::Kind::Pan, *timeline, [] { lanes::setTempoLaneShown(false); });
        pan->setGeometry(x, 25 + lanes::masterLanesTop() + lanes::tempoLaneHeight(), lane_panel::panelWidth(),
                         lanes::tempoLaneHeight());
        panel = win.add<LanePanel>(project, *timeline, *master, engine.channels, [](const TrackPtr&) {});
        panel->instruments.fill = [](ui::Menu& m, const TrackPtr&) { m.addAction("Built-in synth"); };
        panel->rebuild();
        panel->setGeometry(x, 25 + lanes::lanesTop() - lanes::dividerHeight(), lane_panel::panelWidth(), panel->height());
        win.showWindow();
        ui::App::get().doLayouts();
        ui::App::get().collectGarbage();
    }
    void picture(const std::string& name) {
        win.update();
        ui::App::get().tick();
        savePng(SAMPLES + "/" + name + ".png", win.framebuffer());
    }
};

}  // namespace

static void testGeometry() {
    Screen s;  // (the tempo lane shown)
    // the sizes the skin gives the master section and the rows (the design's, rounded to whole pixels)
    CHECK(lane_panel::panelWidth() == 235 && lanes::rulerHeight() == 47 && lanes::tempoLaneHeight() == 29 &&
          lanes::dividerHeight() == 2 && config::TRACK_H == 48 && header::buttonSize() == 16);
    LaneFrame* track = s.panel->frames[s.audio];
    LaneFrame* midi = s.panel->frames[s.midi];
    CHECK(track && midi);
    if (!track || !midi) return;
    // the rows: x 1684.8 … 1920, the master's at y 25 (46.6 tall), Master - BPM's at 72.7 (27.7), the tracks' 46.6
    CHECK_NEAR(s.master->frame->mapTo(&s.win, Point(0, 0)).x, 1684.8, 2);
    CHECK_NEAR(s.master->frame->mapTo(&s.win, Point(0, 0)).y, 25.0, 2);
    CHECK_NEAR(s.master->frame->height() - 1, 46.6, 2);
    CHECK_NEAR(s.bpm->mapTo(&s.win, Point(0, 0)).y, 72.7, 2);
    CHECK_NEAR(s.bpm->height() - 1, 27.7, 2);
    // Master - Volume (101.6) and Master - Pan (130.6), 27.7 tall, each as its lane on the timeline
    CHECK_NEAR(s.volume->mapTo(&s.win, Point(0, 0)).y, 101.643, 2);
    CHECK_NEAR(s.pan->mapTo(&s.win, Point(0, 0)).y, 130.585, 2);
    CHECK_NEAR(s.volume->height() - 1, 27.7, 2);
    CHECK_NEAR(s.pan->height() - 1, 27.7, 2);
    CHECK(s.volume->name->text() == "Master - Volume" && s.pan->name->text() == "Master - Pan");
    nearDesign(s.pan->close, 214.0, 5.4, 16.45, 16.45, "Master - Pan's ✕");
    std::vector<Lane> masterLanes = lanes::masterLanes(s.project);
    CHECK(masterLanes.size() == 2);
    if (masterLanes.size() == 2) {
        CHECK(masterLanes[0].automation->param == "Volume" && masterLanes[1].automation->param == "Pan");
        CHECK(25 + masterLanes[0].top == s.volume->mapTo(&s.win, Point(0, 0)).y);
        CHECK(25 + masterLanes[1].bottom() == s.pan->mapTo(&s.win, Point(0, s.pan->height())).y);
    }
    CHECK_NEAR(track->height() - 1, 46.6, 2);
    CHECK_NEAR(track->width(), 235.2, 2);
    // the divider (1.634 px of #949494) right above the first track's row, and the second row 47.8 below the first
    int trackTop = track->mapTo(&s.win, Point(0, 0)).y, dividerY = s.panel->mapTo(&s.win, Point(0, 0)).y;
    CHECK(trackTop - dividerY == lanes::dividerHeight());
    CHECK_NEAR(midi->mapTo(&s.win, Point(0, 0)).y - trackTop, 207.713 - 159.928, 2);
    // the divider follows Master - Pan (the design's at 158.3), the tracks under it (159.9)
    CHECK(dividerY == s.pan->mapTo(&s.win, Point(0, s.pan->height())).y);
    CHECK_NEAR(dividerY, 158.294, 2);
    CHECK_NEAR(trackTop, 159.928, 2);
    // a track's row (Exbit-Style.svg, "Audio lane 1" at 1684.8, 159.928)
    nearDesign(buttonOf(track, "M"), 25.8, 5.0, 16.45, 16.45, "M");
    nearDesign(findAll<SoloButton>(track).front(), 45.5, 5.0, 16.45, 16.45, "S");
    nearDesign(findAll<ArmButton>(track).front(), 25.8, 25.3, 16.45, 16.45, "●");
    nearDesign(buttonOf(track, "FX"), 45.5, 25.3, 16.45, 16.45, "FX");
    nearDesign(findAll<LevelMeter>(track).front(), 68.5, 5.0, 15.4, 36.6, "the meters");
    auto columns = findAll<LevelMeter>(track).front();
    CHECK(columns->shown().size() == 2);  // (two columns: the track's output pair)
    nearDesign(findAll<VolumeSlider>(track).front(), 66.6, 30.0, 30, 8.5, "the fader");  // (its ◀ at 0 dB: the design's 1772.6)
    nearDesign(named(track, "automation"), 192.0, 26.0, 16.45, 16.45, "automation");
    nearDesign(named(track, "remove"), 214.1, 26.0, 16.45, 16.45, "✕");
    ui::Widget* icon = findAll<ui::Canvas>(track).front();
    Rect ig = icon->geometry();
    CHECK_NEAR(ig.x + ig.w / 2.0, (1688.697 + 1705.542) / 2 - 1684.8, 2);  // (the waveform's middle)
    CHECK_NEAR(ig.y + ig.h / 2.0, (178.146 + 188.261) / 2 - 159.928, 2);
    NameLabel* name = findAll<NameLabel>(track).front();
    CHECK(name->text() == "Audio lane 1");
    CHECK_NEAR(name->geometry().right(), 1920 - 4.7 - 1684.8, 2);  // (right-aligned, at the top)
    CHECK(name->geometry().y <= 4 && name->geometry().bottom() <= 20);
    // the master's row ("Master" at 1684.8, 24.989): M and FX, the meters, the fader, automation (a chevron) and ✕
    LaneFrame* row = s.master->frame;
    nearDesign(s.master->muteButton, 4.9, 5.0, 16.45, 16.45, "the master's M");
    nearDesign(s.master->fx, 4.9, 25.3, 16.45, 16.45, "the master's FX");
    nearDesign(s.master->meter, 25.8, 5.0, 15.4, 36.6, "the master's meters");
    nearDesign(s.master->volume, 23.9, 30.0, 30, 8.5, "the master's fader");
    nearDesign(s.master->lanesButton, 192.0, 25.1, 16.45, 16.45, "the master's automation");
    nearDesign(named(row, "remove"), 214.0, 25.5, 16.45, 16.45, "the master's ✕");
    // Master - BPM (72.701): its icon, its name, ✕
    nearDesign(s.bpm->close, 214.0, 5.4, 16.45, 16.45, "Master - BPM's ✕");
    CHECK(s.bpm->name->text() == "Master - BPM");
    CHECK_NEAR(s.bpm->name->geometry().x, 1709.39 - 1684.8, 2);
    // a taller row keeps its controls at its top; the smallest is as tall as the design's
    s.timeline->setTrackHeight(*s.audio, 120);
    ui::App::get().doLayouts();
    nearDesign(buttonOf(track, "M"), 25.8, 5.0, 16.45, 16.45, "M (a taller row)");
    s.timeline->setTrackHeight(*s.audio, 1);
    CHECK(s.audio->height == config::MIN_TRACK_H);
    s.picture("lanes-geometry");
}

static void testLeftOutControlsReachable() {
    // what the old rows had and the design leaves out: each on the row's menu, or in a tooltip
    Screen s;
    TrackPtr reverb = s.project.addTrack(Kind::Return);
    reverb->name = "Reverb";
    s.panel->rebuild();
    ui::App::get().doLayouts();
    ui::Menu audioMenu, midiMenu;
    s.panel->fillTrackMenu(audioMenu, s.audio);
    s.panel->fillTrackMenu(midiMenu, s.midi);
    for (const char* entry : {"Pan…", "Device outputs", "Input:", "Monitoring:", "Sends…", "Output:", "Track delay…",
                              "Automate a parameter…", "Group tracks…", "Rename track…", "Track colour…"})
        if (!hasEntry(audioMenu, entry)) {
            std::fprintf(stderr, "  the audio track's menu lacks %s\n", entry);
            CHECK(false);
        }
    for (const char* entry : {"Pan…", "Device outputs", "Instrument", "Keyboards play this track", "Lock keyboard focus",
                              "MIDI effects…", "Pitch bend range…"})
        if (!hasEntry(midiMenu, entry)) {
            std::fprintf(stderr, "  the MIDI track's menu lacks %s\n", entry);
            CHECK(false);
        }
    // the fader's dB in its tooltip (the dB reading left the row), the meters' loudest peak in theirs
    VolumeSlider* fader = findAll<VolumeSlider>(s.panel->frames[s.audio]).front();
    CHECK(fader->toolTip().find("dB") != std::string::npos);
    // Pan… sets the pan (every selected track's), shown on the (hidden) knob that presets and automation use
    ui::Action* pan = nullptr;
    for (auto& a : audioMenu.actions())
        if (a->text.rfind("Pan…", 0) == 0) pan = a.get();
    CHECK(pan && pan->text == "Pan… (C)");
    // a device output pair from the menu: the meter shows it
    ui::Menu* outs = nullptr;
    for (auto& a : audioMenu.actions())
        if (a->text == "Device outputs") outs = a->submenu;
    CHECK(outs && !outs->actions().empty() && outs->actions().front()->checked);
    // the master's: its loudness, true peak and dB on its menu
    ui::Menu masterMenu;
    s.master->fillMenu(masterMenu);
    CHECK(hasEntry(masterMenu, "Volume:") && hasEntry(masterMenu, "True peak:") && hasEntry(masterMenu, "Automation lanes"));
    // an automation lane's Write and + on its menu
    auto lane = std::make_shared<Automation>();
    lane->slot = s.audio->controls;
    lane->param = "Volume";
    s.audio->automation = std::vector<AutomationPtr>{lane};
    s.audio->showAutomation = true;
    s.timeline->lanesChanged();
    s.panel->rebuild();
    ui::App::get().doLayouts();
    LaneFrame* laneRow = s.panel->automationFrames[lane];
    CHECK(laneRow != nullptr);
    if (laneRow) {
        ui::Menu laneMenu;
        laneRow->fillMenu(laneMenu);
        CHECK(hasEntry(laneMenu, "Write") && hasEntry(laneMenu, "Automate another parameter…"));
        bool named = false;
        for (auto* l : findAll<ui::Label>(laneRow)) named = named || l->text() == "Audio lane 1 - Volume";
        CHECK(named);
    }
    // the tempo lane's range (Min, Max, Auto) on Master - BPM's menu: the boxes still there, hidden
    CHECK(s.bpm->minBox && !s.bpm->minBox->isVisible() && s.bpm->autoBox && !s.bpm->autoBox->isVisible());
    // the master's ✕ hides its lanes, its automation button shows them again
    s.master->setLanesShown(false);
    CHECK(!lanes::tempoLaneShown());
    s.master->lanesButton->clicked.emit();
    CHECK(lanes::tempoLaneShown());
    s.picture("lanes-menus");
}

static void testRemoveUndo() {
    // ✕ removes the track; Edit → Undo (the history) brings it back with its row
    Screen s;
    history::History history(s.project, s.engine.sr);
    ui::Button* remove = named(s.panel->frames[s.midi], "remove");
    CHECK(remove != nullptr);
    if (!remove) return;
    remove->clicked.emit();
    ui::App::get().doLayouts();
    ui::App::get().collectGarbage();
    CHECK(!s.project.tracks.contains(s.midi) && !s.panel->frames.count(s.midi));
    CHECK(history.check(s.engine.sr) && history.canUndo());
    CHECK(history.undo(s.engine.sr));
    bool back = false;
    for (auto& t : s.project.tracks) back = back || t->name == "MIDI lane 1";
    CHECK(back && s.project.tracks.size() == 2);
    s.timeline->tracksChanged.emit();
    ui::App::get().doLayouts();
    CHECK(s.panel->frames.size() == 2);
}

static void testMasterLanes() {
    // Master - Volume and Master - Pan: drawn on the timeline as any automation lane (a double-click adds a point,
    // undone by Edit → Undo), never removed, never the track recorded onto; ✕ and the Master row hide all three
    Screen s;
    history::History history(s.project, s.engine.sr);
    std::vector<Lane> master = lanes::masterLanes(s.project);
    CHECK(master.size() == 2);
    if (master.size() != 2) return;
    const Lane volume = master[0];
    ui::MouseEvent click;
    click.pos = Point(400, volume.top + volume.height / 2);
    click.globalPos = click.pos;
    click.button = click.buttons = plat::LeftButton;
    auto lane = s.timeline->laneAt(click.pos.y);
    CHECK(lane && lane->automation == volume.automation && lane->owner == s.project.master);
    s.timeline->mouseDoubleClick(click);
    s.timeline->mouseRelease(click);
    CHECK(volume.automation->points.size() == 1);
    CHECK(s.timeline->currentTrack != s.project.master);
    s.timeline->removeAutomation(s.project.master, volume.automation);  // (refused: the master's lanes stay)
    CHECK(s.project.master->automation.size() == 2);
    CHECK(history.check(s.engine.sr) && history.undo(s.engine.sr));
    CHECK(volume.automation->points.empty());
    CHECK(history.redo(s.engine.sr) && volume.automation->points.size() == 1);
    s.picture("master-drawn");
    // ✕ on Master - Pan hides BPM, Volume and Pan; the Master row's automation button shows them again
    s.pan->close->clicked.emit();
    CHECK(!lanes::tempoLaneShown() && lanes::masterLanes(s.project).empty());
    CHECK(lanes::lanesTop() == lanes::masterHeight() + lanes::signatureLaneHeight() + lanes::dividerHeight());
    s.volume->fit();
    CHECK(!s.volume->isVisible());
    s.master->lanesButton->clicked.emit();
    CHECK(lanes::tempoLaneShown() && lanes::masterLanes(s.project).size() == 2);
    s.volume->fit();
    CHECK(s.volume->isVisible());
}

static void testNoOverlaps() {
    // every kind of row (the master's, an audio and a MIDI track's, a group's, a return's, an automation lane's): no
    // control over another (the fader across the meters' foot is the design's), each inside its row
    Screen s;
    GroupPtr group = s.timeline->groupTracks({s.audio});
    CHECK(group != nullptr);
    s.timeline->addTrack(Kind::Return);
    s.audio->automation = std::vector<AutomationPtr>{std::make_shared<Automation>()};
    s.audio->automation[0]->slot = s.audio->controls;
    s.audio->automation[0]->param = "Volume";
    s.audio->showAutomation = true;
    s.timeline->lanesChanged();
    s.panel->rebuild();
    ui::App::get().doLayouts();
    ui::App::get().collectGarbage();
    std::vector<ui::Widget*> rows{s.master->frame};
    for (auto* row : findAll<LaneFrame>(s.panel)) rows.push_back(row);
    CHECK(rows.size() >= 6);
    for (ui::Widget* row : rows) {
        std::vector<ui::Widget*> parts;
        for (auto& c : row->children())
            if (c->isVisible() && c->width() > 0 && !(c->width() == row->width() && c->geometry().bottom() == row->height()))
                parts.push_back(c.get());  // (not its resize grip along the foot)
        for (size_t i = 0; i < parts.size(); ++i) {
            Rect a = parts[i]->geometry();
            bool inside = row->rect().intersected(a) == a;
            CHECK(inside);
            if (!inside) std::fprintf(stderr, "  row at y %d: %s outside it\n", row->y(), parts[i]->type().c_str());
            for (size_t k = i + 1; k < parts.size(); ++k) {
                Rect b = parts[k]->geometry();
                bool faderOverMeters = (dynamic_cast<LevelMeter*>(parts[i]) && dynamic_cast<VolumeSlider*>(parts[k])) ||
                                       (dynamic_cast<LevelMeter*>(parts[k]) && dynamic_cast<VolumeSlider*>(parts[i]));
                bool apart = faderOverMeters || !a.intersects(b);
                CHECK(apart);
                if (!apart)
                    std::fprintf(stderr, "  row at y %d: %s (%d, %d, %d × %d) over %s (%d, %d, %d × %d)\n", row->y(),
                                 parts[i]->type().c_str(), a.x, a.y, a.w, a.h, parts[k]->type().c_str(), b.x, b.y, b.w, b.h);
            }
        }
    }
    s.picture("lanes-group-return");
}

static void testPictures() {
    // the whole layout at 1920 × 1080, and the headers enlarged 3× (as the design's crop: viewBox 1680 22 240 235)
    Screen s;
    s.picture("lanes");
    Image all = s.win.framebuffer();
    // the fader (the audio track's, at 0 dB) as the design's: its line from x 1751.4 to the ◀, whose tip is at 1772.6
    // and back at 1776.9 (4.3 × 8.5 px); nothing of the line past the ◀
    VolumeSlider* fader = findAll<VolumeSlider>(s.panel->frames[s.audio]).front();
    Point f0 = fader->mapTo(&s.win, Point(0, 0));
    int lineLeft = 9999, lineRight = 0, tip = 9999, back = 0, handleTop = 9999, handleBottom = 0;
    for (int y = f0.y; y < f0.y + fader->height(); y++) {
        int lit = 0;
        for (int x = f0.x; x < f0.x + fader->width(); x++) lit += all.colorAt(x, y).r > 0x38;  // (not the meters' #333)
        for (int x = f0.x; x < f0.x + fader->width(); x++) {
            if (all.colorAt(x, y).r <= 0x38) continue;
            if (lit > 8) lineLeft = std::min(lineLeft, x), lineRight = std::max(lineRight, x);  // (the line's row)
            else tip = std::min(tip, x), back = std::max(back, x), handleTop = std::min(handleTop, y), handleBottom = y;
        }
    }
    printf("the fader: line x %d to %d, the handle x %d to %d, %d px tall\n", lineLeft, lineRight, tip, back,
           handleBottom - handleTop + 1);
    CHECK(std::abs(lineLeft - 1751) <= 1 && lineRight <= back);
    CHECK(tip >= 1772 && tip <= 1774 && std::abs(back - 1776) <= 1 && std::abs(handleBottom - handleTop + 1 - 9) <= 1);
    // Master - Pan without points: its dashed line at the value doesn't run through the hint ("Double-click to add
    // points…"), which stays readable
    Lane panLane = lanes::masterLanes(s.project)[1];
    Point lane0 = s.timeline->mapTo(&s.win, Point(0, panLane.top));
    auto bright = [&](int y, int from, int to) {  // (the dashes' light grey; the hint's text is dimmer)
        int n = 0;
        for (int x = from; x < to; x++) n += all.colorAt(x, y).r > 0xc0;
        return n;
    };
    int dashY = -1;
    for (int y = lane0.y; y < lane0.y + panLane.height; y++)
        if (dashY < 0 || bright(y, 1000, 1600) > bright(dashY, 1000, 1600)) dashY = y;
    int dashesInHint = bright(dashY, lane0.x + 12, lane0.x + 200);
    printf("Master - Pan: its dashes at y %d, %d of their pixels across the hint\n", dashY, dashesInHint);
    CHECK(bright(dashY, 1000, 1600) > 200 && dashesInHint == 0);
    savePng(SAMPLES + "/lanes-headers-3x.png", enlarged(all.copy(Rect(1680, 22, 240, 235)), 3));
    // the MIDI track's sine as wide as the design's (17 px: 1688.7 to 1705.5)
    std::vector<KeyFocusButton*> sines = findAll<KeyFocusButton>(&s.win);
    CHECK(!sines.empty());
    if (!sines.empty()) {
        Point at = sines[0]->mapTo(&s.win, Point(0, 0));
        Rect g(at.x, at.y, sines[0]->width(), sines[0]->height());
        int left = g.right(), right = g.x - 1;
        for (int y = g.y; y < g.bottom(); y++)
            for (int x = g.x; x < g.right(); x++)
                if (all.colorAt(x, y).g > 128) left = std::min(left, x), right = std::max(right, x);
        CHECK(right - left + 1 >= 16);
        printf("the sine: %d px wide\n", right - left + 1);
    }
    savePng(SAMPLES + "/lanes-master-3x.png", enlarged(all.copy(Rect(1680, 22, 240, 90)), 3));
    // the master section as the design's crops have it (viewBox "1680 22 240 140" and "288 22 1632 140"), a point drawn
    // on Master - Volume and Master - Pan each
    for (auto& lane : s.project.master->automation)
        lane->setPoints({{0.5, lane->param == "Volume" ? 0.8 : 0.5, 0}, {4.0, lane->param == "Volume" ? 0.4 : 0.9, 0}});
    s.picture("master");
    Image drawn = s.win.framebuffer();
    savePng(SAMPLES + "/master-right-3x.png", enlarged(drawn.copy(Rect(1680, 22, 240, 140)), 3));
    savePng(SAMPLES + "/master-wide.png", drawn.copy(Rect(288, 22, 1632, 140)));
    savePng(SAMPLES + "/master-wide-left-3x.png", enlarged(drawn.copy(Rect(288, 22, 400, 140)), 3));
    // colours: a row #1a1a1a, a button #4d4d4d, a meter #333, the timeline #333, the divider #949494
    CHECK(all.colorAt(1800, 60) == Color(0x1a, 0x1a, 0x1a));
    Point m = s.master->muteButton->mapTo(&s.win, Point(2, 8));
    CHECK(all.colorAt(m.x, m.y) == Color(0x4d, 0x4d, 0x4d));
    Point meter = s.panel->frames[s.audio]->mapTo(&s.win, Point(70, 10));
    CHECK(all.colorAt(meter.x, meter.y) == Color(0x33, 0x33, 0x33));
    CHECK(all.colorAt(900, 600) == Color(0x33, 0x33, 0x33));
    int dividerY = s.panel->mapTo(&s.win, Point(0, 0)).y;
    CHECK(all.colorAt(1800, dividerY) == Color(0x94, 0x94, 0x94));
    CHECK(all.colorAt(900, 25 + lanes::lanesTop() - 1) == Color(0x94, 0x94, 0x94));
}

int main() {
    ui::App::get().initHeadless();
    util::makeDirs(SAMPLES);
    transport_bar::iconFolder = "data/icons";  // (the program finds them next to itself)
    useExbitLanes();
    testGeometry();
    testLeftOutControlsReachable();
    testRemoveUndo();
    testMasterLanes();
    testNoOverlaps();
    testPictures();
    TEST_MAIN_END();
}
