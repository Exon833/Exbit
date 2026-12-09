// The Exbit skin on the windows its design (Exbit-Style.svg) doesn't show: menus and a tooltip, every window the
// menus open, the right-click menus' windows, the MIDI editor and Steps, the synth's pages, the sampler, the Pad Kit,
// effect windows, the patch space, a message box. Each one pictured in build/ui-samples/redesign/windows/ (and
// listed with its colourful pixels in report.md there); the design has greys only, so a window whose colours are
// not data's own (clips, notes, cables, the synth's sources, choke groups, a colour wheel) has none.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#define main layout_audit_main
#include "test_layout_audit.cpp"
#undef main
#pragma GCC diagnostic pop

#include "plugins/plugin.h"
#include "ui/effect_window.h"
#include "ui/patch_panel.h"
#include "ui/preferences.h"
#include "ui/shortcuts_dialog.h"
#include "ui/transport_bar.h"

namespace exbit_windows {

const std::string PICTURES = "build/ui-samples/redesign/windows";
std::ofstream report;
std::set<std::string> pictured;
// windows whose colours are data's: the notes' and clips', the patch's cables, the sources', the choke groups'
const std::vector<std::string> DATA_COLOURED = {"Main window", "MIDI editor", "Edit notes", "Synth - page",
                                                "Effects (patch space)", "colour"};

// a pixel that isn't a grey (the design has no colour but the data's)
bool colourful(Color c) { return std::max({c.r, c.g, c.b}) - std::min({c.r, c.g, c.b}) > 40; }

// the window's picture; its colourful pixels counted (none allowed unless it shows data's colours)
void picture(Window& win, const std::string& name) {
    if (pictured.count(name)) return;
    pictured.insert(name);
    App::get().doLayouts();
    win.invalidate(win.outerRect());
    win.flush();
    const Image& frame = win.framebuffer();
    savePng(PICTURES + "/" + fileSafe(name) + ".png", frame);
    int count = 0;
    for (int y = 0; y < frame.height(); y++)
        for (int x = 0; x < frame.width(); x++) count += colourful(frame.colorAt(x, y));
    bool data = false;
    for (auto& d : DATA_COLOURED) data = data || name.find(d) != std::string::npos;
    report << "- " << name << " (" << win.type() << ", " << frame.width() << "x" << frame.height() << "): " << count
           << " colourful pixels" << (data ? " (data's colours)" : "") << "\n";
    if (!data) {
        CHECK(count == 0);
        if (count) printf("  %s: %d colourful pixels\n", name.c_str(), count);
    }
}

// every new window but the main one and menus: pictured, then hidden
void pictureNew(MainWindow& main, const std::vector<Window*>& before, const std::string& name) {
    settle(2);
    for (Window* win : shownOthers(&main))
        if (std::find(before.begin(), before.end(), win) == before.end() && !Menu::ofWindow(win)) {
            picture(*win, name);
            win->hideWindow();
        }
}

// a menu's entries that open a window (…), each window pictured; submenus walked
void walk(MainWindow& main, Menu& menu, const std::string& path, int depth) {
    if (depth > 3) return;
    if (menu.aboutToShow) menu.aboutToShow(&menu);
    std::vector<Action*> actions;
    for (auto& a : menu.actions()) actions.push_back(a.get());
    for (Action* a : actions) {
        if (a->separator || a->section || !a->visible) continue;
        std::string text = tui::menuText(a->text);
        if (a->submenu) {
            walk(main, *a->submenu, path + " - " + text, depth + 1);
            continue;
        }
        if (!a->enabled || unsafe(text) || text.find("…") == std::string::npos) continue;
        std::vector<Window*> before = shownOthers(&main);
        Menu::activate(a);
        pictureNew(main, before, text);
        App::get().closeAllPopups();
    }
}

// a popup menu, open, pictured
void pictureMenu(MainWindow& main, Menu& menu, const std::string& name) {
    if (menu.aboutToShow) menu.aboutToShow(&menu);
    menu.popup(main.mapToGlobal(Point(40, 40)), &main);
    settle(1);
    for (Window* win : shownOthers(&main))
        if (Menu::ofWindow(win) == &menu) picture(*win, name);
    App::get().closeAllPopups();
}

// a built-in effect's window
void pictureEffect(MainWindow& main, const std::string& path, const std::string& name) {
    std::string error;
    std::unique_ptr<plug::Plugin> plugin = plug::Plugin::load(path, "", error);
    CHECK(plugin != nullptr);
    if (!plugin) return;
    plugin->prepare(SR);
    auto slot = std::make_shared<PluginSlot>();
    slot->path = path;
    slot->kind = "effect";
    slot->name = plugin->name();
    slot->instance = std::shared_ptr<plug::Plugin>(std::move(plugin));
    auto* window = new EffectWindow(&main, slot, name);
    window->showWindow();
    settle(2);
    picture(*window, name);
    window->hideWindow();
}

void run() {
    Rig r = makeMain(1280, 800);
    MainWindow& main = *r.w;
    CHECK(main.skin.name == "Exbit");
    r.tracks[5]->sampler = std::make_shared<SamplerSettings>();
    r.tracks[6]->padKit = std::make_shared<PadKit>();
    main.timeline->tracksChanged.emit();
    settle(2);
    picture(main, "Main window");
    // modal dialogs: pictured inside their loop, then closed
    std::string current;
    App::get().nestedLoop = [&](const std::function<bool()>& done) {
        settle(2);
        for (Window* win : shownOthers(&main))
            if (!Menu::ofWindow(win) && win->isModal()) {
                if (auto* palette = dynamic_cast<shortcuts_dialog::CommandPalette*>(win)) {  // (a row Enter runs, lit)
                    int row = palette->list->currentRow();
                    CHECK(row >= 0 && palette->list->item(row).enabled && palette->list->isRowSelected(row));
                    CHECK(palette->list->scrollBar()->value() <= row * palette->list->rowHeight);  // (in view)
                }
                picture(*win, current + " - " + (win->title().empty() ? win->type() : win->title()));
                win->close();
            }
        App::get().closeAllPopups();
    };
    // the title bar's menus, a tooltip, a message box
    for (int i = 0; i < 3; i++)
        if (main.transport->menus[i]) pictureMenu(main, *main.transport->menus[i], "Menu " + std::to_string(i + 1));
    App::get().showToolTip(main.mapToGlobal(Point(200, 200)), "Mute: the track is not heard (M)", &main);
    settle(1);
    if (App::get().toolTipWindow()) picture(*App::get().toolTipWindow(), "Tooltip");
    App::get().hideToolTip();
    {  // the Explorer's popups: its filter ▾ and a file's right-click menu
        Menu filters, file;
        main.explorer->fillFilterMenu(filters);
        pictureMenu(main, filters, "Explorer - filter menu");
        main.explorer->fillFileMenu(file, {"/nowhere/Kick.wav"});
        pictureMenu(main, file, "Explorer - file menu");
    }
    current = "Message box";
    ui::msg::warning(&main, "Unsaved changes", "The project has changes that are not saved. They are lost if you go on.");
    // every window the menus open
    for (auto& m : main.menuBar->menus()) {
        current = tui::menuText(m->title);
        walk(main, *m, current, 0);
    }
    // the editors and instruments
    auto openEach = [&](const std::string& name, const std::function<void()>& open) {
        current = name;
        std::vector<Window*> before = shownOthers(&main);
        open();
        pictureNew(main, before, name);
    };
    if (r.firstMidi) {
        main.openMidiEditor(r.firstMidi);
        settle(2);
        for (Window* win : shownOthers(&main))
            if (auto* editor = dynamic_cast<MidiEditor*>(win)) {
                picture(*editor, "MIDI editor");
                editor->setStepsView(true);
                settle(2);
                picture(*editor, "MIDI editor - Steps");
                editor->hideWindow();
            }
    }
    synth_dialog::SynthDialog* synth = synth_dialog::openSynth(r.tracks[4]);
    if (synth) {
        settle(2);
        for (size_t page = 0; page < synth->pageButtons.size(); page++) {
            synth->showPage((int)page);
            settle(1);
            picture(*synth, "Synth - page " + std::to_string(page + 1));
        }
        synth->showModulation(true);
        settle(1);
        picture(*synth, "Synth - Modulation");
        synth->hideWindow();
    }
    openEach("Sampler", [&] { sampler_dialog::openSampler(r.tracks[5]); });
    openEach("Pad Kit", [&] { pad_kit_dialog::openPadKit(r.tracks[6]); });
    openEach("MIDI effects", [&] { midi_effects_dialog::openMidiEffects(r.tracks[7]); });
    {  // the patch space at its window's default size: OUT in sight (the other tracks' jacks closer together)
        std::vector<Window*> before = shownOthers(&main);
        main.openTrackPlugins(r.tracks[0]);
        settle(2);
        std::function<PatchPanel*(Widget*)> find = [&](Widget* w) -> PatchPanel* {
            if (auto* panel = dynamic_cast<PatchPanel*>(w)) return panel;
            for (auto& c : w->children())
                if (PatchPanel* panel = find(c.get())) return panel;
            return nullptr;
        };
        for (Window* win : shownOthers(&main))
            if (std::find(before.begin(), before.end(), win) == before.end())
                if (PatchPanel* panel = find(win)) {
                    float out = panel->jackPoint({Jack::Target, PanelNode::out()}).x;
                    printf("  the patch space (window %d px wide): OUT at x %.0f, %d px in sight\n", win->width(), out,
                           panel->visibleWidth());
                    CHECK(out + patch_panel::END_W / 2.f <= panel->visibleWidth());
                    win->hideWindow();
                }
    }
    openEach("Effects (patch space)", [&] { main.openTrackPlugins(r.tracks[0]); });
    openEach("Command palette", [&] { main.showPalette(); });
    pictureEffect(main, "builtin:parametric_eq", "Effect - Parametric EQ");
    pictureEffect(main, "builtin:compressor", "Effect - Compressor");
    pictureEffect(main, "builtin:tuner", "Effect - Tuner");
    // the right-click menus: tracks' and clips'
    for (TrackPtr t : {r.tracks[0], r.tracks[4], r.ret}) {
        Menu menu;
        main.panel->fillTrackMenu(menu, t);
        if (t == r.tracks[0]) pictureMenu(main, menu, "Track menu");
        current = "Track menu (" + t->name + ")";
        walk(main, menu, current, 0);
    }
    for (ClipPtr c : {r.firstAudio, r.firstMidi}) {
        if (!c) continue;
        main.timeline->selection.selectOnly(c);
        Menu menu;
        main.timeline->fillMenu(menu, std::nullopt);
        if (c == r.firstAudio) pictureMenu(main, menu, "Clip menu");
        current = "Clip menu (" + c->name + ")";
        walk(main, menu, current, 0);
    }
    App::get().nestedLoop = nullptr;
    closeMain(r);
}

}  // namespace exbit_windows

int main() {
    using namespace exbit_windows;
    plat::initWithoutDisplay();
    std::filesystem::remove_all(PICTURES);
    skin::setBuiltinDir("data/skins");
    paths::setDataDir(util::absolutePath(PICTURES + "/tmp/data"));
    App::get().initHeadless();
    App::get().setFramesWhenHeadless(true);  // (the windows in Exbit's own frames, as they open by default)
    util::makeDirs(PICTURES + "/tmp");
    settings::setPath(PICTURES + "/tmp/settings.json");  // (a new user: the Exbit skin)
    theme::setSkin();
    transport_bar::iconFolder = "data/icons";
    report.open(PICTURES + "/report.md");
    report << "# The Exbit skin's other windows (tests/test_exbit_windows.cpp)\n\n";
    run();
    report << "\n" << pictured.size() << " windows pictured\n";
    printf("exbit windows: %zu windows pictured in %s\n", pictured.size(), PICTURES.c_str());
    CHECK(pictured.size() > 30);
    App::get().collectGarbage();
    TEST_MAIN_END();
}
