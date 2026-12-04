// The built-in synth's window, headless: "Synth…" in a MIDI track's instrument menu, drag-to-modulate (a ⊕ dropped
// on a knob, its ring dragged to change the depth), knobs dragged, presets chosen (and the classic voice back),
// the Modulation view, undo shown again, the section actions' dialogs and Modulate… pictured; then in the terminal
// (exbit --tui): the page as a list, Left/Right on a control, M and the Modulate… dialog, the hints and the F1
// list. Pictures go to build/ui-samples/synth/.
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "audio/automation.h"
#include "audio/automation_write.h"
#include "audio/engine.h"
#include "audio/metering.h"
#include "audio/synth/lfo.h"
#include "audio/synth/synth_lanes.h"
#include "audio/synth/wavetable.h"
#include "ui/scope_view.h"
#include "audio/synth/tuning.h"
#include "check.h"
#include "core/util.h"
#include "model/history.h"
#include "paths.h"
#include "platform/platform.h"
#include "tui/app.h"
#include "tui/screen.h"
#include "ui/automation_dialog.h"
#include "ui/instrument_menu.h"
#include "ui/main_window.h"
#include "ui/plugin_host.h"
#include "ui/sampler_dialog.h"
#include "ui/skin.h"
#include "ui/synth_dialog.h"
#include "ui/theme.h"
#include "ui/timeline.h"
#include "ui/toolkit/menu.h"

using namespace subsynth;

namespace {
const int SR = 48000;
const std::string OUT = "build/ui-samples/synth";
const std::string TMP = "build/test-tmp/ui-synth";

void savePicture(ui::Window& w, const std::string& name) {
    w.showWindow();
    ui::App::get().doLayouts();
    w.update();
    ui::App::get().tick();
    savePng(OUT + "/" + name + ".png", w.framebuffer());
}

// open() shows a dialog modally: its picture taken, then it is closed (Cancel); true if one was shown
bool pictureOfDialog(const std::string& name, const std::function<void()>& open) {
    auto keep = ui::App::get().nestedLoop;
    bool shown = false;
    ui::App::get().nestedLoop = [&](const std::function<bool()>&) {
        const auto& windows = ui::App::get().windows();
        for (auto it = windows.rbegin(); it != windows.rend() && !shown; ++it)
            if (auto* dialog = dynamic_cast<ui::Dialog*>(*it); dialog && dialog->isWindowShown()) {
                savePicture(*dialog, name);
                dialog->reject();
                shown = true;
            }
    };
    open();
    ui::App::get().nestedLoop = keep;
    return shown;
}

ui::Action* actionStarting(const ui::Menu& m, const std::string& prefix) {
    for (auto& a : m.actions())
        if (a->text.compare(0, prefix.size(), prefix) == 0) return a.get();
    return nullptr;
}

ui::MouseEvent mouse(Point at, int mods = 0) {
    ui::MouseEvent e;
    e.pos = at;
    e.button = plat::LeftButton;
    e.buttons = plat::LeftButton;
    e.mods = mods;
    return e;
}

// drag on the page from a to b (in steps, as the pointer moves)
void drag(synth_dialog::SynthPage* page, Point a, Point b) {
    ui::MouseEvent e = mouse(a);
    page->mousePress(e);
    for (int i = 1; i <= 8; i++) {
        ui::MouseEvent m = mouse(Point(a.x + (b.x - a.x) * i / 8, a.y + (b.y - a.y) * i / 8));
        page->mouseMove(m);
    }
    ui::MouseEvent r = mouse(b);
    page->mouseRelease(r);
}
}  // namespace

static void testWindow() {
    Project project;
    audio::Engine engine{project};
    ui::Window main;
    main.resizeWindow(1000, 700);
    sampler_dialog::Host h;
    h.window = &main;
    h.project = &project;
    h.engine = &engine;
    sampler_dialog::setHost(h);
    TrackPtr track = project.addTrack(Kind::Midi);
    track->name = "Lead";
    track->needsInstrument = false;
    ClipPtr clip = makeMidiClip("Tune", {{0.0, 0.5, 60, 100}, {0.5, 1.0, 64, 100}}, 1.0, SR);
    clip->track = track;
    project.addClip(clip);
    clip->prepare(SR);
    AudioPtr classic = clip->data;
    history::History hist(project, SR);

    // the instrument menu: "Synth…" while it plays the built-in synth; it opens the window
    util::makeDirs(TMP + "/plugins");
    PluginHost host(&main, project, engine);
    host.folders = {TMP + "/plugins"};
    host.cachePath = util::joinPath(TMP, "plugin_cache.json");
    host.vst2Folders = [] { return std::vector<std::string>{}; };
    ui::Menu menu;
    instrument_menu::fillInstrumentMenu(&menu, &main, host, track, nullptr, nullptr);
    ui::Action* synthAction = actionStarting(menu, instrument_menu::SYNTH);
    CHECK(synthAction != nullptr);
    if (!synthAction) return;
    ui::Menu::activate(synthAction);
    synth_dialog::SynthDialog* d = synth_dialog::openFor(track.get());
    CHECK(d && d->title() == "Synth \xe2\x80\x94 Lead");
    if (!d) return;
    ui::App::get().doLayouts();
    CHECK(!track->synth && d->classicNote->isVisible());  // (the classic voice until something changes)
    savePicture(*d, "classic");
    synth_dialog::SynthPage* page = d->page;
    // the pages: a button each (and the Modulation view); Cutoff is on Filters
    CHECK(d->pageButtons.size() == synth_dialog::SynthPage::pageTitles().size());
    d->showPage(page->pageOf(CUTOFF));
    CHECK(page->page() == 1 && d->pageButtons[1]->isChecked() && !d->pageButtons[0]->isChecked());

    // the LFO's ⊕ dragged onto Cutoff: LFO → Cutoff at MOD_START, the track plays the patch, its clip rendered again
    drag(page, page->handleOf(LFO).center(), page->knobCentre(CUTOFF));
    PatchPtr p = track->synth;
    CHECK(p && p->modOf(LFO, CUTOFF) && std::fabs(p->modOf(LFO, CUTOFF)->depth - synth_dialog::MOD_START) < 1e-9);
    CHECK(!d->classicNote->isVisible());
    CHECK(clip->data != classic && clip->data->samples != classic->samples);
    CHECK(hist.check(SR));
    // dropped where nothing can be modulated (the wave's choice, empty space): nothing
    drag(page, page->handleOf(ENV2).center(), page->knobCentre(F_TYPE));
    drag(page, page->handleOf(ENV2).center(), Point(2, 2));
    CHECK(track->synth->mods.size() == 1);
    // Env 2 onto Cutoff too: a second ring
    drag(page, page->handleOf(ENV2).center(), page->knobCentre(CUTOFF));
    CHECK(track->synth->mods.size() == 2 && track->synth->modOf(ENV2, CUTOFF));
    // the LFO's ring dragged up 50 px: its depth up by 2 × 50 / DRAG_PIXELS
    Point c = page->knobCentre(CUTOFF);
    Point ring(c.x, c.y - page->ringRadius(CUTOFF, LFO));
    int param = -1;
    CHECK(page->ringAt(ring, param) == LFO && param == CUTOFF);
    drag(page, ring, Point(ring.x, ring.y - 50));
    CHECK(std::fabs(track->synth->modOf(LFO, CUTOFF)->depth - (synth_dialog::MOD_START + 0.5)) < 0.02);
    CHECK(track->synth->modOf(ENV2, CUTOFF)->depth == synth_dialog::MOD_START);
    CHECK(hist.check(SR));
    // a knob dragged: Resonance up; double-click: its default again
    double before = track->synth->v[RESO];
    drag(page, page->knobCentre(RESO), Point(page->knobCentre(RESO).x, page->knobCentre(RESO).y - 100));
    CHECK(std::fabs(track->synth->v[RESO] - (before + 0.5)) < 0.02);
    ui::MouseEvent dbl = mouse(page->knobCentre(RESO));
    page->mouseDoubleClick(dbl);
    CHECK(track->synth->v[RESO] == info(RESO).def);
    ui::MouseEvent up = mouse(page->knobCentre(RESO));
    page->mouseRelease(up);
    drag(page, page->knobCentre(RESO), Point(page->knobCentre(RESO).x, page->knobCentre(RESO).y - 40));
    CHECK(hist.check(SR));
    savePicture(*d, "modulated");
    // the section actions' dialogs and Modulate… with its options' rows, pictured (each cancelled: nothing changes)
    PatchPtr unchanged = track->synth;
    CHECK(pictureOfDialog("draw-wavetable", [&] { d->drawTable(0); }));
    CHECK(pictureOfDialog("draw-lfo-shape", [&] { d->drawLfoShape(0); }));
    CHECK(pictureOfDialog("modulate-dialog", [&] { d->modulateFor(CUTOFF, LFO); }));
    CHECK(pictureOfDialog("modulate-dialog-env", [&] { d->modulateFor(CUTOFF, ENV2); }));
    CHECK(track->synth == unchanged);
    // a section's own actions: its ▾ on its page (Osc n, Sample, LFO n), and E on one of its controls opens them
    {
        std::string asked;
        auto keep = page->sectionAction;
        page->sectionAction = [&](const std::string& section, Point) { asked = section; };
        d->showPage(0);
        CHECK(!page->actionsOf("Osc 2").empty() && !page->actionsOf("Sample").empty() && page->actionsOf("Unison").empty());
        page->setFocus();
        page->current = 0;  // (Osc 1's wave)
        ui::KeyEvent e;
        e.key = 'E';
        page->keyPress(e);
        CHECK(asked == "Osc 1");
        ui::MouseEvent click = mouse(page->actionsOf("Sample").center());
        page->mousePress(click);
        CHECK(asked == "Sample");
        d->showPage(page->pageOf(LFO_PARAMS[7].shape));  // (the LFOs' page: LFO 8 among them)
        CHECK(!page->actionsOf("LFO 3").empty() && !page->actionsOf("LFO 8").empty() && page->actionsOf("Osc 1").empty());
        CHECK(page->page() == 3 && !page->actionsOf("LFO 1").empty());
        page->sectionAction = keep;
    }
    // every page, drawn (its sections all there, none past the window)
    for (size_t i = 0; i < synth_dialog::SynthPage::pageTitles().size(); i++) {
        d->showPage((int)i);
        ui::App::get().doLayouts();
        CHECK(page->page() == (int)i && !page->order().empty());
        CHECK(page->sizeHint().x <= page->width() && page->sizeHint().y <= page->height());
        // the terminal's list of it: every row's name and value in the same columns (a long section or name too)
        std::vector<std::string> rows;
        int cur = 0;
        CHECK(page->listRows(rows, cur) && rows.size() == page->order().size());
        auto columnsOf = [&](size_t r) {
            int param = page->order()[r];
            size_t name = rows[r].find(info(param).name, strlen(info(param).section));
            return std::make_pair(name, rows[r].find(valueText(param, page->patch[param]), name + strlen(info(param).name)));
        };
        for (size_t r = 0; r < rows.size(); r++) CHECK(columnsOf(r) == columnsOf(0));
        savePicture(*d, std::string("page-") + synth_dialog::SynthPage::pageTitles()[i]);
    }
    d->showPage(page->pageOf(CUTOFF));

    // undo: the depth as it was, shown in the window again
    PatchPtr dragged = track->synth;
    CHECK(hist.undo(SR) && hist.undo(SR));
    synth_dialog::reloadAll();
    CHECK(track->synth && std::fabs(track->synth->modOf(LFO, CUTOFF)->depth - synth_dialog::MOD_START) < 1e-9);
    CHECK(page->patch == *track->synth);
    CHECK(hist.redo(SR) && hist.redo(SR));
    synth_dialog::reloadAll();
    CHECK(*track->synth == *dragged);

    // the Modulation view: a row per routing; Remove takes the selected one away
    d->showModulation(true);
    CHECK(d->modList->count() == 2 && !page->isVisible() && d->modPanel->isVisible());
    CHECK(d->modList->item(0).text.find("LFO") != std::string::npos);
    savePicture(*d, "modulation");
    d->modList->setCurrentRow(1);
    d->removeMod->click();
    CHECK(track->synth->mods.size() == 1 && d->modList->count() == 1);
    d->showModulation(false);

    // presets: a shipped one by category; "Init (classic)" back to the classic voice, bit for bit
    ui::Menu presets;
    d->presetsMenu.aboutToShow(&presets);
    ui::Action* bass = actionStarting(presets, "Bass");
    CHECK(bass && bass->submenu);
    if (bass && bass->submenu) {
        ui::Action* acid = actionStarting(*bass->submenu, "Acid Bass");
        CHECK(acid != nullptr);
        if (acid) ui::Menu::activate(acid);
    }
    CHECK(track->synth && track->synth->name == "Acid Bass" && page->patch.name == "Acid Bass");
    CHECK(d->presetName->text().find("Acid Bass") != std::string::npos);
    ui::Menu again;
    d->presetsMenu.aboutToShow(&again);
    ui::Action* classicAction = actionStarting(again, "Init (classic)");
    CHECK(classicAction && !classicAction->checked);
    if (classicAction) ui::Menu::activate(classicAction);
    CHECK(!track->synth && clip->data->samples == classic->samples && d->classicNote->isVisible());
    // five routings on Resonance (rings of five sources), then every page in other skins
    page->set(RESO, info(RESO).lo + 0.4 * (info(RESO).hi - info(RESO).lo), true);
    const std::pair<int, double> routings[] = {{ENV1, 0.3}, {ENV2, -0.25}, {LFO, 0.45}, {VELOCITY, -0.35}, {MACRO1_SOURCE, 0.2}};
    for (auto& r : routings) page->setDepth(r.first, RESO, r.second, true);
    d->showPage(page->pageOf(RESO));
    savePicture(*d, "rings");
    skin::setBuiltinDir("data/skins");
    for (const char* name : {"Light", "High contrast", "90s", "Neon District"}) {
        CHECK(skin::apply(skin::find(name)).empty());
        for (size_t i = 0; i < synth_dialog::SynthPage::pageTitles().size(); i++) {
            d->showPage((int)i);
            savePicture(*d, std::string(name) + "-page-" + synth_dialog::SynthPage::pageTitles()[i]);
        }
        CHECK(pictureOfDialog(std::string(name) + "-draw-lfo-shape", [&] { d->drawLfoShape(0); }));
        CHECK(pictureOfDialog(std::string(name) + "-modulate-dialog", [&] { d->modulateFor(RESO, LFO); }));
    }
    skin::apply(skin::find("Dark"));
    // another instrument chosen: the window closes (the patch kept)
    std::atomic_store(&track->synth, PatchPtr(std::make_shared<const Patch>()));
    track->sampler = std::make_shared<SamplerSettings>();
    synth_dialog::closeGone(project);
    ui::App::get().collectGarbage();
    CHECK(!synth_dialog::openFor(track.get()) && track->synth);
}

// --- the terminal ---

namespace {
tui::Key key(int k, int mods = 0, std::string text = "") { return tui::Key{k, mods, std::move(text)}; }
struct Driver {
    tui::Front* f;
    std::vector<tui::Key> queue;
    size_t at = 0;
    tui::Screen screen{120, 40};
    void step(const std::function<bool()>& done) {
        while (at < queue.size() && !done()) {
            ui::App::get().advanceTimers(0.05);
            ui::App::get().tick();
            f->key(queue[at++]);
        }
    }
    void keys(std::vector<tui::Key> ks) {
        queue = std::move(ks);
        at = 0;
        step([] { return false; });
        for (int i = 0; i < 6; i++) {
            ui::App::get().advanceTimers(0.05);
            ui::App::get().tick();
        }
        f->draw(screen);
    }
    void picture(const std::string& name) {
        f->draw(screen);
        std::ofstream(OUT + "/" + name + ".txt") << screen.lines();
    }
    bool shows(const std::string& text) const { return screen.lines().find(text) != std::string::npos; }
};
}  // namespace

static void testTerminal() {
    ui::App& app = ui::App::get();
    app.paintWindows = false;
    auto* w = new MainWindow();
    w->resizeWindow(1280, 800);
    w->showWindow();
    w->askBeforeClosing = false;
    tui::Front f(*w);
    Driver d{&f};
    app.nestedLoop = [&d](const std::function<bool()>& done) { d.step(done); };
    // a MIDI track (the track panel's N), playing the built-in synth: Shift+I opens its window
    d.keys({key(plat::Key_Tab), key('N', 0, "n")});
    TrackPtr midi = w->timeline->currentTrack;
    CHECK(midi && midi->kind == Kind::Midi);
    if (!midi) return;
    midi->needsInstrument = false;
    f.setCurrent(midi);
    d.keys({key('I', plat::ModShift, "I")});
    synth_dialog::SynthDialog* dlg = synth_dialog::openFor(midi.get());
    CHECK(dlg != nullptr);
    if (!dlg) return;
    CHECK(d.shows("Synth") && d.shows("Osc 1  Wave") && d.shows("Saw") && d.shows("Presets"));
    CHECK(d.shows("M: Modulate") && d.shows("E: its actions"));
    CHECK(d.shows("Output") && d.shows("\xe2\x94\x80"));  // (the scope: its caption and its centre line ─)
    d.picture("page");
    // Down to Cutoff, Right: a step brighter (the track now plays the patch)
    dlg->page->setFocus();
    d.keys({key(']', 0, "]")});  // (the next page: Filters)
    const std::vector<int>& order = dlg->page->order();
    size_t at = (size_t)(std::find(order.begin(), order.end(), (int)CUTOFF) - order.begin());
    std::vector<tui::Key> down(at, key(plat::Key_Down));
    d.keys(down);
    CHECK(dlg->page->page() == 1 && dlg->page->order()[(size_t)dlg->page->current] == CUTOFF);
    d.keys({key(plat::Key_Right)});
    CHECK(midi->synth && midi->synth->v[CUTOFF] > info(CUTOFF).def);
    // M: Modulate… for it, drawn as text; Down picks the LFO as the source, Enter: OK
    bool sawDialog = false;
    app.nestedLoop = [&](const std::function<bool()>& done) {
        if (!sawDialog) {
            d.f->draw(d.screen);
            sawDialog = d.shows("Modulate") && d.shows("Source") && d.shows("Depth") && d.shows("Filter 1 Cutoff");
            d.picture("modulate");
        }
        d.step(done);
    };
    d.keys({key('M', 0, "m"), key(plat::Key_Tab, plat::ModShift), key(plat::Key_Tab, plat::ModShift),
            key(plat::Key_Down), key(plat::Key_Down), key(plat::Key_Return)});
    app.nestedLoop = [&d](const std::function<bool()>& done) { d.step(done); };
    CHECK(sawDialog);
    CHECK(midi->synth && midi->synth->mods.size() == 1);
    if (midi->synth && midi->synth->mods.size() == 1) {
        CHECK(midi->synth->mods[0].target == CUTOFF && midi->synth->mods[0].depth == synth_dialog::MOD_START);
        printf("Modulate… in the terminal: %s -> %s\n", sourceName(midi->synth->mods[0].source),
               info(midi->synth->mods[0].target).key);
    }
    d.keys({});
    CHECK(d.shows("~"));  // (the list shows the routing on Cutoff's row)
    d.picture("page-modulated");
    // E on a Voice control: its actions, a Scala scale and keyboard map among them
    {
        size_t glide = (size_t)(std::find(order.begin(), order.end(), (int)GLIDE) - order.begin());
        d.keys(std::vector<tui::Key>(glide - (size_t)dlg->page->current, key(plat::Key_Down)));
        bool sawMenu = false;
        app.nestedLoop = [&](const std::function<bool()>& done) {
            d.f->draw(d.screen);
            if (!sawMenu && d.shows("Load a Scala scale") && d.shows("Load a keyboard map")) sawMenu = true, d.picture("tuning-menu");
            d.step(done);
        };
        d.keys({key('E', 0, "e"), key(plat::Key_Escape)});
        app.nestedLoop = [&d](const std::function<bool()>& done) { d.step(done); };
        CHECK(sawMenu);
        // a scale loaded: the heading names it
        std::string scale = TMP + "/nineteen.scl";
        std::ofstream(scale) << "! nineteen.scl\n19 equal\n19\n63.158\n126.316\n189.474\n252.632\n315.789\n378.947\n"
                                "442.105\n505.263\n568.421\n631.579\n694.737\n757.895\n821.053\n884.211\n947.368\n"
                                "1010.526\n1073.684\n1136.842\n1200.0\n";
        CHECK(dlg->loadTuning(scale));
        d.keys({});
        CHECK(d.shows("tuned to nineteen"));
        d.picture("tuned");
    }
    // the F1 list names the synth's keys
    d.keys({key(plat::Key_F12), key(plat::Key_F1)});
    std::string seen;
    for (int i = 0; i < 10; i++) {
        seen += d.screen.lines();
        d.keys({key(plat::Key_PageDown)});
    }
    CHECK(seen.find("The built-in synth") != std::string::npos && seen.find("Modulate") != std::string::npos &&
          seen.find("its section's actions") != std::string::npos);
    d.keys({key(plat::Key_Escape), key(plat::Key_F12), key('W', plat::ModCtrl)});
    // U on its row (no lanes yet): the chooser, the synth's knobs under the track's own; "cutoff", Enter: a lane
    bool sawChooser = false;
    app.nestedLoop = [&](const std::function<bool()>& done) {
        d.f->draw(d.screen);
        if (!sawChooser && d.shows("Track: volume, pan and synth")) {
            sawChooser = true;
            d.picture("automate");
        }
        d.step(done);
    };
    f.setCurrent(midi);
    d.keys({key('U', 0, "u"), key('c', 0, "c"), key('u', 0, "u"), key('t', 0, "t"), key(plat::Key_Return)});
    app.nestedLoop = [&d](const std::function<bool()>& done) { d.step(done); };
    CHECK(sawChooser);
    CHECK(midi->automation.size() == 1 && midi->automation[0]->param == "Filter 1 Cutoff");
    d.picture("automated-lane");
    CHECK(d.shows("Filter 1 Cutoff"));
    // armed for writing: its row keeps "[W]" whole, however long its name and value
    if (!midi->automation.empty()) midi->automation[0]->armed = true;
    d.keys({});
    CHECK(d.shows("[W]"));
    w->close();
    app.collectGarbage();
    app.nestedLoop = nullptr;  // (it drives this test's terminal: gone with it)
}

// the synth's knobs automated: the chooser lists them under the track's own controls; moving one writes its armed lane
static void testAutomation() {
    ui::App::get().paintWindows = true;  // (the terminal's test turned painting off)
    Project project;
    audio::Engine engine{project};
    ui::Window main;
    main.resizeWindow(1000, 700);
    sampler_dialog::Host h;
    h.window = &main;
    h.project = &project;
    h.engine = &engine;
    sampler_dialog::setHost(h);
    TrackPtr track = project.addTrack(Kind::Midi);
    track->needsInstrument = false;
    std::atomic_store(&track->synth, PatchPtr(std::make_shared<const Patch>()));
    {
        ParameterDialog d(&main, track);
        CHECK(d.plugins->itemText(0) == "Track: volume, pan and synth");
        d.search->setText("cutoff");
        savePicture(d, "automate-cutoff");
        std::vector<std::string> shown;
        for (int i = 0; i < d.list->count(); ++i) shown.push_back(d.list->item(i).data);
        CHECK(shown == (std::vector<std::string>{"Filter 1 Cutoff", "Filter 2 Cutoff"}) ||
              std::count(shown.begin(), shown.end(), "Filter 1 Cutoff") == 1);
        d.search->setText("");
        // (the track's Volume, Pan and Mute, then the synth's lanes)
        CHECK(d.list->count() == 3 + subsynth::LANES);
        bool muteListed = false;
        for (int i = 0; i < d.list->count(); ++i) muteListed |= d.list->item(i).data == automation::MUTE;
        CHECK(muteListed);
        savePicture(d, "automate-all");
    }
    auto lane = std::make_shared<Automation>();
    lane->slot = track->controls, lane->param = "Filter 1 Cutoff", lane->armed = true;
    track->automation = std::vector<AutomationPtr>{lane};
    automation::recorder().songTime = [](double& seconds) { return seconds = 1.0, true; };
    synth_dialog::SynthDialog* d = synth_dialog::openSynth(track);
    CHECK(d != nullptr);
    if (d) {
        Patch moved;
        moved.v[CUTOFF] = 500;
        d->page->changed(moved, false);
        CHECK(automation::recorder().touching(*lane));
        d->page->changed(moved, true);
        CHECK(!automation::recorder().touching(*lane));
        CHECK(!lane->points.empty() && std::fabs(lane->points.get()->back().v - toNorm(CUTOFF, 500)) < 1e-6);
        // a knob's right-click: Automate it (and, with MIDI learn on, the link); A does the same
        ui::Menu menu;
        d->page->knobMenu(menu, F2_CUTOFF);
        CHECK(!menu.actions().empty() && menu.actions()[0]->text == "Automate it");
        if (!menu.actions().empty()) menu.actions()[0]->triggered();
        CHECK(track->automation.size() == 2 && track->automation[1]->param == "Filter 2 Cutoff" && track->showAutomation);
        d->page->automate(F2_CUTOFF);  // (it has one: shown, not made again)
        CHECK(track->automation.size() == 2);
        d->close();
    }
    automation::recorder().songTime = nullptr;
}

// Voice ▾: a Scala scale, then a keyboard map over it (named "scale (map)"), a damaged one refused (the patch as it
// was), then equal temperament again
static void testTuning() {
    ui::App::get().paintWindows = true;
    Project project;
    audio::Engine engine{project};
    ui::Window main;
    main.resizeWindow(1000, 700);
    sampler_dialog::Host h;
    h.window = &main;
    h.project = &project;
    h.engine = &engine;
    sampler_dialog::setHost(h);
    TrackPtr track = project.addTrack(Kind::Midi);
    track->name = "Tuned";
    track->needsInstrument = false;
    std::atomic_store(&track->synth, PatchPtr(std::make_shared<const Patch>()));
    synth_dialog::SynthDialog* d = synth_dialog::openSynth(track);
    CHECK(d != nullptr);
    if (!d) return;
    const std::string scale = TMP + "/meantone.scl", map = TMP + "/a415.kbm", bad = TMP + "/broken.scl";
    std::ofstream(scale) << "! meantone.scl\n1/4-comma meantone\n 12\n!\n76.04900\n193.15686\n310.26471\n5/4\n503.42157\n"
                            "579.47057\n696.57843\n25/16\n889.73529\n1006.84314\n1082.89214\n2/1\n";
    std::ofstream(map) << "! a415.kbm\n0\n0\n127\n60\n69\n415.0\n0\n";
    std::ofstream(bad) << "broken\n3\n100.0\n";
    CHECK(synth_dialog::SynthPage::hasActions("Voice"));
    CHECK(d->loadTuning(scale));
    PatchPtr now = std::atomic_load(&track->synth);
    CHECK(now && now->tuning && now->tuning->name == "meantone" && now->tuning->cents.size() == 12);
    CHECK(d->loadTuning(map));
    now = std::atomic_load(&track->synth);
    CHECK(now && now->tuning && now->tuning->name == "meantone (a415)" && now->tuning->referenceHz == 415.0);
    CHECK(now && now->tuning && now->tuning->cents.size() == 12 && now->tuning->cents[0] > 76);  // (the scale kept)
    CHECK(d->presetName->text().find("tuned to meantone (a415)") != std::string::npos);
    d->showPage(1);  // (Filters: the Voice section, with MPE and its bend; Timbre among the sources)
    savePicture(*d, "tuned");
    CHECK(!d->page->cellOf(MPE).empty() && !d->page->cellOf(MPE_BEND).empty() && !d->page->handleOf(TIMBRE).empty());
    // a long name: the heading keeps the window's width, shortened with …
    const int wide = d->minimumSizeHint().x;
    const std::string longMap = TMP + "/a-keyboard-map-with-a-very-long-name-for-a-historical-temperament.kbm";
    std::ofstream(longMap) << "0\n0\n127\n60\n69\n415.0\n0\n";
    CHECK(d->loadTuning(longMap));
    ui::App::get().doLayouts();
    CHECK(d->minimumSizeHint().x <= wide && d->presetName->toolTipAt(Point()).find("very-long-name") != std::string::npos);
    d->resizeWindow(780, 560);
    savePicture(*d, "tuned-long");
    now = std::atomic_load(&track->synth);
    CHECK(!d->loadTuning(bad));
    CHECK(std::atomic_load(&track->synth) == now);
    Patch q = d->page->patch;
    q.tuning = nullptr;
    d->page->changed(q, true);
    CHECK(!std::atomic_load(&track->synth)->tuning && d->presetName->text().find("tuned") == std::string::npos);
    d->close();
}

// the wave displays: each oscillator's cycle on its section (a sparkline on its Wave row in the terminal), and the
// window's own scope of what the track plays (watching the track while shown; its picture in the terminal too)
static void testWaveDisplays() {
    ui::App::get().paintWindows = true;
    Project project;
    audio::Engine engine{project};
    ui::Window main;
    main.resizeWindow(1000, 700);
    sampler_dialog::Host h;
    h.window = &main;
    h.project = &project;
    h.engine = &engine;
    sampler_dialog::setHost(h);
    TrackPtr track = project.addTrack(Kind::Midi);
    track->name = "Scoped";
    track->needsInstrument = false;
    Patch patch;
    patch.v[O2_LEVEL] = 0.5;
    patch.v[O2_WAVE] = TABLE_WAVES + wavetable::VOWELS;
    std::atomic_store(&track->synth, PatchPtr(std::make_shared<const Patch>(patch)));
    synth_dialog::SynthDialog* d = synth_dialog::openSynth(track);
    CHECK(d && d->scope);
    if (!d || !d->scope) return;
    ui::App::get().doLayouts();
    CHECK(d->scope->key == track.get() && d->scope->isVisible() && d->scope->width() >= d->page->width() - 2);
    // the page's Osc sections: a wave strip each, inside the section
    for (const char* osc : {"Osc 1", "Osc 2", "Osc 3"}) {
        Rect strip = d->page->stripOf(osc);
        CHECK(!strip.empty() && strip.h >= 16);
    }
    CHECK(d->page->stripOf("Osc 1").y > 0 && d->page->stripOf("Osc 1").y < d->page->cellOf(O1_WAVE).y);
    CHECK(d->page->stripOf("Noise").empty() && d->page->stripOf("Env 1").empty());  // (no shape; not on this page)
    // the scope: a 220 Hz sine shows its note; drawn in the terminal as a trace with its label
    std::vector<float> sine(9600);
    for (size_t i = 0; i < sine.size(); i++) sine[i] = 0.5f * (float)std::sin(2 * 3.14159265358979 * 220 * i / SR);
    // (as the engine plays it: the track's audio tapped, drained by the meters, taken by the scope's frame)
    auto metering = engine.metering;
    metering->levelsOn = false, metering->loudnessOn = false;
    d->scope->frame();  // (shown: the track watched)
    CHECK(metering->active());
    const float* planar[2] = {sine.data(), sine.data()};
    metering->tap(track.get(), planar, 2, 0, (int)sine.size());
    std::vector<float> masterPeaks;
    std::map<const Track*, std::vector<float>> trackPeaks;
    metering->takePeaks(masterPeaks, trackPeaks);
    d->scope->frame();
    CHECK(d->scope->label() == "A3 220 Hz");
    std::vector<ui::TextCell> cells;
    CHECK(d->scope->textCells(40, 4, cells) && cells.size() == 160);
    std::string first;
    bool traced = false;
    for (int c = 0; c < 40; c++) first += cells[(size_t)c].ch < 128 ? (char)cells[(size_t)c].ch : '?';
    for (auto& cell : cells) traced |= cell.ch == U'●';
    CHECK(first.find("A3 220 Hz") != std::string::npos && traced);
    savePicture(*d, "wave-displays");
    // the terminal's rows: the Wave rows end in their cycle as a sparkline
    std::vector<std::string> rows;
    int cur = 0;
    d->page->listRows(rows, cur);
    CHECK(!rows.empty() && rows[0].find("Wave") != std::string::npos && rows[0].find("\xe2\x96\x81") != std::string::npos);
    // the envelopes' and LFOs' pages: a strip on each Env and LFO section (none on a Macro's), a sparkline on its
    // first row; an LFO routed somewhere is drawn in full, the rest faint
    Patch routed = d->page->patch;
    routed.v[ENV[1].sustain] = 0.4;
    routed.setMod(LFO2, CUTOFF, 0.3);
    routed.v[LFO_PARAMS[1].shape] = LFO_SQUARE;
    d->apply(routed, true);
    d->showPage(2);
    ui::App::get().doLayouts();
    for (const char* env : {"Env 1", "Env 2", "Env 3", "Env 4", "Env 5", "Env 6"}) CHECK(!d->page->stripOf(env).empty());
    CHECK(d->page->stripOf("Macro 1").empty() && d->page->stripOf("Env 1").y < d->page->cellOf(E1_A).y);
    savePicture(*d, "shapes-envelopes");
    rows.clear();
    d->page->listRows(rows, cur);
    CHECK(!rows.empty() && rows[0].find("Env 1") != std::string::npos && rows[0].find("\xe2\x96\x81") != std::string::npos);
    d->showPage(3);
    ui::App::get().doLayouts();
    for (int l = 0; l < LFOS; l++) CHECK(!d->page->stripOf("LFO " + std::to_string(l + 1)).empty());
    savePicture(*d, "shapes-lfos");
    rows.clear();
    d->page->listRows(rows, cur);
    size_t lfo2 = 0;
    while (lfo2 < rows.size() && rows[lfo2].find("LFO 2") == std::string::npos) lfo2++;
    // (a square: only its lowest and highest blocks)
    CHECK(lfo2 < rows.size() && rows[lfo2].find("\xe2\x96\x88") != std::string::npos &&
          rows[lfo2].find("\xe2\x96\x84") == std::string::npos);
    d->showPage(0);
    // closed: the track no longer watched (its audio no longer kept)
    d->close();
    ui::App::get().collectGarbage();  // (the window deleted: its scope lets the track go)
    CHECK(!engine.metering->active());
}

// the main window going (its engine with it) while a synth window is open: closeAll() closes it, and its scope, though
// still there until deleted, no longer asks the engine (run under DEBUG=1: a use after free is caught)
static void testScopeOutlivesEngine() {
    ui::App::get().paintWindows = true;
    Project project;
    auto engine = std::make_unique<audio::Engine>(project);
    ui::Window main;
    sampler_dialog::Host h;
    h.window = &main;
    h.project = &project;
    h.engine = engine.get();
    sampler_dialog::setHost(h);
    TrackPtr track = project.addTrack(Kind::Midi);
    track->needsInstrument = false;
    std::atomic_store(&track->synth, PatchPtr(std::make_shared<const Patch>()));
    synth_dialog::SynthDialog* d = synth_dialog::openSynth(track);
    CHECK(d && d->scope);
    if (!d || !d->scope) return;
    ui::App::get().doLayouts();
    d->scope->frame();  // (shown: the track watched)
    CHECK(engine->metering->active());
    synth_dialog::closeAll();
    CHECK(!d->isWindowShown() && synth_dialog::openFor(track.get()) == nullptr);
    sampler_dialog::setHost({});
    engine.reset();       // (the main window gone)
    d->scope->frame();    // (not deleted yet: must not touch the engine)
    ui::App::get().collectGarbage();
}

int main() {
    plat::initWithoutDisplay();
    ui::App::get().initHeadless();
    theme::setSkin();
    util::makeDirs(OUT);
    util::makeDirs(TMP);
    settings::setPath(util::joinPath(TMP, "settings.json"));
    paths::setDataDir(util::absolutePath(TMP + "/data"));
    setShippedFolder(util::absolutePath("data/presets/synth"));
    testWindow();
    testTerminal();
    testAutomation();
    testTuning();
    testWaveDisplays();
    testScopeOutlivesEngine();
    TEST_MAIN_END();
}
