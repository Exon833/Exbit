// The main window's title bar (ui/transport_bar.h): one row in place of the menu bar, the toolbar and the window
// manager's title bar, laid out as the design (Exbit-Style.svg) at 1920 x 1080:
//   - even padding: every element 5 px from the top, the bottom, its neighbours and the edges (transport_bar::PLACES), the title in the middle;
//   - ≡ opens File, Edit, Playback and Help, ⚙ Options, 👁 View;
//   - every control of the old toolbar the design leaves out is still in a menu, has its keys, and is in the command
//     palette; ✎ turns the timeline's draw tool on;
//   - with Exbit's own frame the bar is the window's title bar: a drag on its empty room moves the window (the window
//     manager's move), a double click maximises it, its own buttons minimise, maximise and close; with the system's
//     frame those buttons are hidden;
//   - narrower windows: nothing overlaps (the spectrum, waveform, CPU and title give way).
// Pictures: build/ui-samples/redesign/titlebar.png (1920 wide), titlebar-left.png and titlebar-right.png (3x, nearest).
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "check.h"
#include "core/util.h"
#include "gfx/image.h"
#include "gfx/painter.h"
#include "ui/commands.h"
#include "ui/main_window.h"
#include "ui/metronome_turn.h"
#include "ui/scope_view.h"
#include "ui/skin.h"
#include "ui/theme.h"
#include "ui/timeline.h"
#include "ui/toolkit/frame.h"
#include "ui/toolkit/menu.h"
#include "ui/transport_bar.h"

namespace {

const std::string OUT = "build/ui-samples/redesign";

// the bar painted as it is
Image paintBar(TransportBar* bar) {
    ui::App::get().doLayouts();
    Image img(bar->width(), bar->height(), Color(0, 0, 0));
    Painter p(img);
    bar->paintTree(p, bar->rect());
    return img;
}

// a part of an image, `zoom` times bigger, pixel for pixel (nothing smoothed: what is there is seen)
Image zoomed(const Image& img, Rect part, int zoom) {
    Image out(part.w * zoom, part.h * zoom);
    for (int y = 0; y < out.height(); y++)
        for (int x = 0; x < out.width(); x++) out.setPixel(x, y, img.pixel(part.x + x / zoom, part.y + y / zoom));
    return out;
}

// the entries' texts of a menu (filled first, as when it opens)
std::vector<std::string> entries(ui::Menu* m) {
    if (m->aboutToShow) m->aboutToShow(m);
    std::vector<std::string> out;
    for (auto& a : m->actions()) {
        std::string t = a->text;
        t.erase(std::remove(t.begin(), t.end(), '&'), t.end());
        out.push_back(t);
    }
    return out;
}

bool has(const std::vector<std::string>& list, const std::string& text) {
    return std::find(list.begin(), list.end(), text) != list.end();
}

// a mouse event at a point of the window's inside (native pixels: the frame's border before it)
void mouse(ui::Window& w, plat::Event::Type type, Point at, int buttons) {
    plat::Event e;
    e.type = type;
    e.x = at.x + w.frameInsets().left;
    e.y = at.y + w.frameInsets().top;
    e.button = plat::LeftButton;
    e.buttons = buttons;
    w.onEvent(nullptr, e);
}

}  // namespace

int main() {
    ui::App& app = ui::App::get();
    app.initHeadless();
    app.setFramesWhenHeadless(true);  // (Exbit's own frame, as on a desktop)
    app.systemMoves = true;
    util::makeDirs(OUT);
    transport_bar::iconFolder = "data/icons";  // (the program finds them next to itself)
    // the Exbit skin's title bar rules over default.css (data/skins/exbit-titlebar.css)
    std::string skinPath = OUT + "/titlebar-skin.css";
    util::writeFile(skinPath, "@import url(\"" + util::absolutePath("data/skins/exbit-titlebar.css") +
                                  "\");\n:root { --window: #1a1a1a; --window-text: #e6e6e6; }\n");
    auto* w = new MainWindow();
    w->chooseSkin(skin::Skin{"Title bar test", skinPath});
    w->resizeWindow(1920, 1080);
    w->showWindow();
    for (int i = 0; i < 3; i++) {  // (its frames: the time and position shown)
        app.advanceTimers(0.05);
        app.tick();
    }
    w->status->clearMessage();  // (a test runs without the program's data folder beside it: the skin says so)
    w->transport->showMessage("");
    TransportBar* bar = w->transport;

    // --- the places: even padding (the user's request): every element PAD from the bar's top and bottom, PAD from its
    // neighbours in its group (bpm + tap: one control), the outer ones PAD from the window's edges, the transport PAD
    // after the Explorer's edge; the bar 25 px high, at the top ---
    CHECK(bar->geometry() == Rect(0, 0, 1920, 25));
    std::map<std::string, ui::Widget*> shown = {
        {"menu", bar->menuAction->button}, {"options", bar->optionsAction->button}, {"view", bar->viewAction->button},
        {"draw", bar->drawAction->button}, {"play", bar->playButton}, {"record", bar->recordButton},
        {"stop", bar->stopAction->button}, {"metronome", (ui::Widget*)bar->metronome}, {"signature", bar->signatureField},
        {"bpm", bar->bpmField}, {"tap", bar->tapButton}, {"position", bar->positionField}, {"time", bar->timeField},
        {"spectrum", (ui::Widget*)bar->spectrum}, {"waveform", (ui::Widget*)bar->waveform}, {"cpu", bar->cpu},
        {"minimise", bar->minimiseAction->button}, {"maximise", bar->maximiseAction->button},
        {"close", bar->closeAction->button},
    };
    const int PAD = transport_bar::PADDING;
    for (const auto& place : transport_bar::PLACES) {
        Rect r = shown[place.name]->geometry();
        printf("  %-10s x %4d w %3d y %2d h %2d%s\n", place.name, r.x, r.w, r.y, r.h,
               shown[place.name]->isVisible() ? "" : " HIDDEN");
        CHECK(shown[place.name]->isVisible());
        CHECK(r.y == PAD && bar->height() - r.bottom() == PAD);
    }
    auto gap = [&](const char* a, const char* b) { return shown[b]->geometry().x - shown[a]->geometry().right(); };
    for (auto group : {std::vector<const char*>{"menu", "options", "view", "draw"},
                       std::vector<const char*>{"play", "record", "stop", "metronome", "signature", "bpm", "tap",
                                                "position", "time"},
                       std::vector<const char*>{"spectrum", "waveform", "cpu", "minimise", "maximise", "close"}})
        for (size_t i = 1; i < group.size(); i++) {
            int expected = std::string(group[i]) == "tap" ? 0 : PAD;
            if (gap(group[i - 1], group[i]) != expected) printf("  gap %s → %s: %d\n", group[i - 1], group[i], gap(group[i - 1], group[i]));
            CHECK(gap(group[i - 1], group[i]) == expected);
        }
    CHECK(shown["menu"]->geometry().x == PAD && bar->width() - shown["close"]->geometry().right() == PAD);
    CHECK(shown["play"]->geometry().x == transport_bar::TRANSPORT_START + PAD);
    ui::Label* title = bar->titleLabel;
    printf("  title: %s\n", title->text().c_str());
    CHECK(title->text() == "Exbit - Untitled" && title->isVisible());
    CHECK(std::abs(title->geometry().center().x - 960) <= 2);
    // the waveform is a flat line while silent: its middle row has the trace, the rows above it don't
    theme::rounded = true;  // (the corners as the design has them, whatever this computer's settings say)
    bar->metronome->setOn(true);  // (its bar bright, as the design shows it; the setting itself left alone)
    bar->spectrum->showAudio(std::vector<float>(8192, 0.f), std::vector<float>(8192, 0.f), 48000, 0.05);  // (silence)
    Image pic = paintBar(bar);
    CHECK(savePng(OUT + "/titlebar.png", pic));
    CHECK(savePng(OUT + "/titlebar-left.png", zoomed(pic, Rect(0, 0, 660, 25), 3)));
    CHECK(savePng(OUT + "/titlebar-right.png", zoomed(pic, Rect(1530, 0, 390, 25), 3)));
    CHECK(savePng(OUT + "/titlebar-metronome.png", zoomed(pic, Rect(360, 0, 150, 25), 8)));
    // the metronome's bar turned a quarter (4/4: one beat): drawn across, still inside its box
    bar->metronome->turn.beat(app.now() - 1, 4, 0.5);
    CHECK(savePng(OUT + "/titlebar-metronome-turned.png", zoomed(paintBar(bar), Rect(360, 0, 30, 25), 8)));
    Rect wave = bar->waveform->geometry();
    auto ink = [&](int y) {
        int n = 0;
        for (int x = wave.x + 4; x < wave.right() - 4; x++) n += pic.colorAt(x, y).r > 0x80;
        return n;
    };
    int middle = wave.y + wave.h / 2;
    CHECK(std::max({ink(middle - 1), ink(middle), ink(middle + 1)}) > wave.w / 2 && ink(wave.y + 2) == 0);
    // the spectrum's box is empty while silent (no line along its bottom): inside its corners, one grey
    Rect spec = bar->spectrum->geometry();
    int marks = 0;
    for (int y = spec.y + 2; y < spec.bottom(); y++)
        for (int x = spec.x + 3; x < spec.right() - 3; x++) marks += pic.colorAt(x, y) != pic.colorAt(spec.x + 3, spec.y + 2);
    CHECK(marks == 0);
    if (marks) printf("  the silent spectrum: %d pixels drawn\n", marks);
    // the greys: the bar #1a1a1a, the fields #333, TAP #4d4d4d, the CPU bar's room #333
    auto near = [](Color a, Color b) { return std::abs(a.r - b.r) + std::abs(a.g - b.g) + std::abs(a.b - b.b) <= 6; };
    CHECK(near(pic.colorAt(200, 12), Color(0x1a, 0x1a, 0x1a)));
    CHECK(near(pic.colorAt(bar->bpmField->geometry().right() - 3, 6), Color(0x33, 0x33, 0x33)));
    CHECK(near(pic.colorAt(bar->tapButton->geometry().right() - 3, 6), Color(0x4d, 0x4d, 0x4d)));
    CHECK(near(pic.colorAt(bar->cpu->geometry().right() - 4, 12), Color(0x33, 0x33, 0x33)));
    // the CPU bar after "CPU %", the even padding between them (the label's ink ends a pixel or so inside its box)
    int barStart = bar->cpu->geometry().x + 20, labelEnd = 0;
    while (barStart < 1800 && !near(pic.colorAt(barStart, 12), Color(0x33, 0x33, 0x33))) barStart++;
    for (int x = bar->cpu->geometry().x; x < barStart; x++)
        for (int y = 4; y < 21; y++)
            if (pic.colorAt(x, y).r > 0x80) labelEnd = x;
    printf("  CPU: label to x %d, bar from x %d\n", labelEnd, barStart);
    CHECK(barStart - labelEnd >= transport_bar::PADDING && barStart - labelEnd <= transport_bar::PADDING + 2);
    // the time "00:00:000" at full size with even padding inside its box: PADDING (±2: glyph side bearings) each side
    Rect timeBox = bar->timeField->geometry();
    int inkLeft = timeBox.right(), inkRight = 0;
    for (int x = timeBox.x; x < timeBox.right(); x++)
        for (int y = timeBox.y; y < timeBox.bottom(); y++)
            if (pic.colorAt(x, y).r > 0x80) inkLeft = std::min(inkLeft, x), inkRight = std::max(inkRight, x);
    printf("  time: box x %d to %d, ink x %d to %d\n", timeBox.x, timeBox.right() - 1, inkLeft, inkRight);
    const int padLeft = inkLeft - timeBox.x, padRight = timeBox.right() - 1 - inkRight;
    CHECK(std::abs(padLeft - transport_bar::PADDING) <= 2 && std::abs(padRight - transport_bar::PADDING) <= 2);

    // --- no menu bar, toolbar or status bar: the Explorer from under the title bar to the bottom ---
    Rect dock = w->explorerDock->geometry();
    Point dockAt = w->explorerDock->mapTo(w, Point(0, 0));
    printf("  Explorer at y %d to %d\n", dockAt.y, dockAt.y + dock.h);
    CHECK(dockAt.y == 25 && dockAt.y + dock.h == 1080);
    CHECK(w->menuBar->height() == 0 && w->status->height() == 0);
    // the splitter over the Explorer's right edge, drawn as nothing, still dragged
    Rect handle = w->explorerHandle->geometry();
    CHECK(handle.right() == dock.right() && handle.w >= 3 && w->explorerHandle->isVisible());
    CHECK(ui::style::foreground(w->explorerHandle->computedStyle()).a == 0);
    int widthWas = w->explorerWidth;
    w->explorerHandle->pressed.emit();
    w->explorerHandle->dragged.emit(30);
    w->explorerHandle->released.emit();
    app.doLayouts();
    CHECK(w->explorerWidth == widthWas + 30 && w->explorerHandle->geometry().right() == w->explorerWidth);
    w->setExplorerWidth(widthWas);
    // the status bar's messages: in the title's place while they last, then the title again
    w->showStatus("Tap tempo: keep tapping in time…", 3000);
    app.advanceTimers(0.05);
    app.tick();
    CHECK(title->text() == "Tap tempo: keep tapping in time…" && title->isVisible());
    app.advanceTimers(3.5);
    app.tick();
    CHECK(title->text() != "Tap tempo: keep tapping in time…");  // (gone when its time is up)
    w->status->clearMessage();  // (no message: the title again)
    app.tick();
    CHECK(title->text() == "Exbit - Untitled");
    // a message without a time of its own (the sound device's) gives the title back after a few seconds too; the
    // device stays in the title's tooltip
    w->deviceStatus = "PulseAudio: Test device  ·  21.3 ms output latency";
    w->showStatus(w->deviceStatus);
    app.advanceTimers(0.05);
    app.tick();
    CHECK(title->text() == w->deviceStatus);
    app.advanceTimers(10);
    app.tick();
    printf("  title after 10 s: %s (tooltip: %s)\n", title->text().c_str(), title->toolTip().c_str());
    CHECK(title->text() == "Exbit - Untitled" && title->toolTip().find(w->deviceStatus) != std::string::npos);

    // --- the menus: ≡ File, Edit, Playback, Help; ⚙ Options; 👁 View ---
    std::vector<std::string> main = entries(bar->menus[0]);
    CHECK(main == (std::vector<std::string>{"File", "Edit", "Playback", "Help"}));
    CHECK(util::replaceAll(bar->menus[1]->title, "&", "") == "Options" && util::replaceAll(bar->menus[2]->title, "&", "") == "View");
    // the controls the design leaves out: in a menu, with their keys, and in the command palette
    ui::Menu* playback = nullptr;
    for (auto& a : bar->menus[0]->actions())
        if (a->submenu && util::replaceAll(a->text, "&", "") == "Playback") playback = a->submenu;
    CHECK(playback);
    std::vector<std::string> inPlayback = entries(playback);
    for (const char* text : {"Back to the start", "Loop", "Follow the playhead", "Recording settings…", "Metronome",
                             "Metronome sounds…", "Tempo…", "Time signature…", "Bars and beats", "Triplets (thirds)",
                             "Grid", "Key", "Swing", "Sync"}) {
        if (!has(inPlayback, text)) printf("  not in ≡ → Playback: %s\n", text);
        CHECK(has(inPlayback, text));
    }
    auto inMenu = [&](const char* menuTitle, const char* text) {
        for (auto& m : w->menuBar->menus())
            if (util::replaceAll(m->title, "&", "") == menuTitle && has(entries(m.get()), text)) return true;
        return false;
    };
    CHECK(inMenu("File", "Add audio or MIDI file…"));
    CHECK(inMenu("Options", "Computer keyboard"));
    bool captureShown = false;  // (Edit → Capture…: its text names what it takes)
    for (auto& m : w->menuBar->menus())
        if (util::replaceAll(m->title, "&", "") == "Edit")
            for (const std::string& t : entries(m.get())) captureShown = captureShown || t.rfind("Capture", 0) == 0;
    CHECK(captureShown);
    std::vector<std::pair<TransportAction*, const char*>> keys = {
        {bar->startAction.get(), "Home"},  {bar->loopAction.get(), "L"},          {bar->followAction.get(), "F"},
        {bar->keysAction.get(), "Ctrl+K"}, {bar->captureAction.get(), "Ctrl+Alt+R"}, {bar->addFileAction.get(), "Ctrl+I"},
        {bar->beatsAction.get(), "B"},     {bar->thirdsAction.get(), "3"},        {bar->metronomeAction.get(), "Ctrl+M"},
    };
    for (auto& [action, key] : keys) CHECK(action->shortcut().text() == key);
    for (const char* key : {"finer", "coarser", "snap", "fixed"}) CHECK(bar->gridActions.count(key));
    std::vector<std::string> palette;
    for (const commands::Command& c : w->commands->list(true)) palette.push_back(c.id);
    for (const char* id : {"Transport/Back to the start", "Transport/Loop", "Transport/Follow the playhead",
                           "Transport/Computer keyboard", "Transport/Capture", "Transport/Add file…", "Transport/Bars and beats",
                           "Transport/Triplets (thirds)", "Transport/Metronome", "Transport/Tap tempo", "Transport/Stop",
                           "Transport/Draw tool", "Grid/Finer", "Grid/Coarser", "Grid/Snap on or off",
                           "Grid/Fixed or following the zoom", "Playback/Recording settings…", "Playback/Tempo…",
                           "Playback/Time signature…", "Playback/Metronome sounds…"}) {
        if (!has(palette, id)) printf("  not in the command palette: %s\n", id);
        CHECK(has(palette, id));
    }
    // a Playback entry runs the transport's command (Loop on, then off)
    bool looping = bar->loopAction->isChecked();
    for (auto& a : playback->actions())
        if (a->text == "Loop") ui::Menu::activate(a.get());
    CHECK(bar->loopAction->isChecked() != looping);

    // --- ✎: the timeline's draw tool ---
    CHECK(!w->timeline->drawTool);
    bar->drawAction->trigger();
    CHECK(w->timeline->drawTool && bar->drawAction->isChecked());
    bar->drawAction->trigger();
    CHECK(!w->timeline->drawTool);

    // --- the window's title bar: its empty room moves the window, a double click maximises, its buttons ---
    std::vector<std::string> actions;
    int conn = app.frameAction.connect([&](ui::Window*, std::string what) { actions.push_back(what); });
    CHECK(w->isFramed() && w->titleBarInside() && !w->titleBar()->isVisible());
    CHECK(w->frameInsets().top == w->frameInsets().left);  // (no title bar row above it: only the border)
    Point empty(200, 12);  // (between ✎ and ▶)
    mouse(*w, plat::Event::MouseDown, empty, plat::LeftButton);
    mouse(*w, plat::Event::MouseMove, empty + Point(30, 5), plat::LeftButton);
    mouse(*w, plat::Event::MouseUp, empty + Point(30, 5), 0);
    CHECK(has(actions, "move"));
    actions.clear();
    mouse(*w, plat::Event::MouseDown, empty, plat::LeftButton);
    mouse(*w, plat::Event::MouseUp, empty, 0);
    mouse(*w, plat::Event::MouseDown, empty, plat::LeftButton);  // (a double click)
    mouse(*w, plat::Event::MouseUp, empty, 0);
    CHECK(has(actions, "maximize") && w->isWindowMaximized());
    actions.clear();
    bar->maximiseAction->trigger();
    CHECK(has(actions, "restore") && !w->isWindowMaximized());
    actions.clear();
    bar->minimiseAction->trigger();
    CHECK(has(actions, "minimize"));
    // the system's frame: the window manager's buttons instead of these (as Options → Window frames does, unsaved)
    app.setOwnFrames(false);
    bar->arrange();
    CHECK(!w->isFramed() && !bar->minimiseAction->button->isVisible() && !bar->closeAction->button->isVisible());
    app.setOwnFrames(true);
    bar->arrange();
    CHECK(w->isFramed() && bar->closeAction->button->isVisible());
    app.frameAction.disconnect(conn);

    // --- narrower: nothing overlaps the left group; what gives way goes in order ---
    for (int width : {1280, 1024, 800}) {
        w->resizeWindow(width, 800);
        app.doLayouts();
        int leftEnd = bar->timeField->geometry().right();
        std::vector<ui::Widget*> right = {bar->spectrum, bar->waveform, bar->cpu, bar->titleLabel};
        for (ui::Widget* r : right)
            if (r->isVisible()) CHECK(r->geometry().x > leftEnd);
        CHECK(bar->closeAction->button->geometry().right() <= width);
        printf("  %d px: spectrum %s, waveform %s, CPU %s, title %s\n", width, bar->spectrum->isVisible() ? "shown" : "hidden",
               bar->waveform->isVisible() ? "shown" : "hidden", bar->cpu->isVisible() ? "shown" : "hidden",
               bar->titleLabel->isVisible() ? "shown" : "hidden");
        CHECK(savePng(OUT + "/titlebar-" + std::to_string(width) + ".png", paintBar(bar)));
    }
    CHECK(bar->minimumSizeHint().x <= 800);
    w->askBeforeClosing = false;
    w->close();
    TEST_MAIN_END();
}
