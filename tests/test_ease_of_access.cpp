// Ease of access (docs/research/ease-of-access.md): Undo / Redo name their step (menu and status bar); the Help
// menu (keys, What does this do?, the offline manual, About); View → Messages… keeps the status bar's messages
// with their times; View → Focus and F6 move the keyboard between the main window's parts; the Menu key and
// Shift+F10 open the focused control's right-click menu; the terminal (exbit --tui) leaves its cursor on the item
// with the keyboard and, in screen-reader mode, draws again only when asked. Pictures: build/ui-samples/ease/.
#include <functional>
#include <string>
#include <vector>

#include "check.h"
#include "core/util.h"
#include "gfx/image.h"
#include "model/history.h"
#include "platform/platform.h"
#include "tui/app.h"
#include "tui/screen.h"
#include "ui/commands.h"
#include "ui/explorer.h"
#include "ui/lane_panel.h"
#include "ui/main_window.h"
#include "ui/master_strip.h"
#include "ui/timeline.h"
#include "ui/toolkit/controls.h"
#include "ui/toolkit/dialogs.h"
#include "ui/toolkit/menu.h"
#include "ui/transport_bar.h"

namespace {

const std::string OUT = "build/ui-samples/ease";

void settle(double seconds = 0.3) {
    for (double t = 0; t < seconds; t += 0.05) {
        ui::App::get().advanceTimers(0.05);
        ui::App::get().tick();
    }
}

void picture(ui::Window& w, const std::string& name) {
    ui::App::get().doLayouts();
    w.update();
    ui::App::get().tick();
    savePng(OUT + "/" + name + ".png", w.framebuffer());
}

ui::Action* entry(ui::Menu* m, const std::string& text) {
    for (auto& a : m->actions())
        if (commands::plainText(a->text) == text) return a.get();
    return nullptr;
}

ui::Menu* barMenu(MainWindow& w, const std::string& title) {
    for (auto& m : w.menuBar->menus())
        if (commands::plainText(m->title) == title) return m.get();
    return nullptr;
}

ui::Dialog* topDialog(MainWindow& w) {
    const auto& ws = ui::App::get().windows();
    for (auto it = ws.rbegin(); it != ws.rend(); ++it)
        if (*it != &w && (*it)->isWindowShown())
            if (auto* d = dynamic_cast<ui::Dialog*>(*it)) return d;
    return nullptr;
}

plat::Event pressAt(ui::Widget* widget, int button = plat::LeftButton) {
    plat::Event e;
    e.type = plat::Event::MouseDown;
    Point p = widget->mapToWindow(Point(widget->width() / 2, widget->height() / 2));
    e.x = p.x, e.y = p.y, e.button = button, e.buttons = button, e.time = 10;
    return e;
}

plat::Event keyDown(int key, int mods = 0) {
    plat::Event e;
    e.type = plat::Event::KeyDown;
    e.key = key, e.mods = mods;
    return e;
}

void testUndoNamesTheStep(MainWindow& w) {
    w.timeline->addTrack(Kind::Audio);
    settle();
    ui::Menu* edit = barMenu(w, "Edit");
    CHECK(edit && edit->aboutToShow);
    edit->aboutToShow(edit);
    std::vector<std::string> steps = w.history->labels();
    CHECK(!steps.empty());
    std::string step = steps.empty() ? "" : steps.back();
    CHECK(w.undoAction->text == "&Undo " + step && w.redoAction->text == "&Redo");
    CHECK(commands::keysText(w.commands->keys("Edit/Undo")) == "Ctrl+Z");  // (the command keeps its id and keys)
    CHECK(w.commands->known("Edit/Undo") && !w.commands->known("Edit/Undo " + step));
    w.undo();
    CHECK(w.status->message() == "Undone: " + step);
    edit->aboutToShow(edit);
    CHECK(w.undoAction->text == "&Undo" && w.redoAction->text == "&Redo " + step);
    w.redo();
    CHECK(w.status->message() == "Redone: " + step);
}

void testHelpMenu(MainWindow& w) {
    ui::Menu* help = barMenu(w, "Help");
    CHECK(help && w.menuBar->menus().back().get() == help);  // (the last, as everywhere)
    if (!help) return;
    ui::Action* keys = entry(help, "Keys and commands…");
    ui::Action* what = entry(help, "What does this do?");
    CHECK(keys && keys->shortcut.text() == "F1" && what && what->shortcut.text() == "Shift+F1");
    CHECK(entry(help, "Manual…") && entry(help, "Describe a key…") && entry(help, "Report a problem…") &&
          entry(help, "About Exbit…"));
    CHECK(w.commands->known("Help/About Exbit…") && w.commands->known("View/Messages…"));

    // What does this do?: the next click shows the control's whole tooltip (not its action), Esc leaves the mode
    ui::Widget* grid = w.transport->gridButton;
    CHECK(grid && !grid->toolTip().empty());
    w.explainControl();
    CHECK(w.explaining);
    w.onEvent(nullptr, pressAt(grid));
    CHECK(!w.explaining && w.status->message() == grid->toolTip().substr(0, grid->toolTip().find('\n')));
    CHECK(ui::App::get().toolTipWindow() && ui::App::get().toolTipWindow()->isWindowShown());
    picture(w, "what-does-this-do");
    ui::App::get().hideToolTip();
    w.explainControl();
    w.onEvent(nullptr, keyDown(plat::Key_Escape));
    CHECK(!w.explaining);

    // the manual: built in (the README's sections), offline, its headings to choose
    w.showManual();
    ui::Dialog* manual = topDialog(w);
    CHECK(manual && manual->title() == "Manual");
    if (manual) {
        ui::ListWidget* sections = nullptr;
        for (auto& c : manual->children())
            if (auto* l = dynamic_cast<ui::ListWidget*>(c.get()); l && !sections) sections = l;  // (the first)
        CHECK(sections && sections->count() > 5 && sections->findData("Run") >= 0 && sections->findData("Credits") < 0);
        manual->resizeWindow(760, 520);
        picture(*manual, "manual");
        manual->resizeWindow(manual->leastSize().x, manual->leastSize().y);
        picture(*manual, "manual-least");
        manual->reject();
    }

    // Describe a key: Ctrl+Z named (Undo), not done
    int steps = w.history->position();
    w.describeKey();
    ui::Dialog* describer = topDialog(w);
    CHECK(describer && describer->title() == "Describe a key");
    if (describer) {
        describer->onEvent(nullptr, keyDown('Z', plat::ModCtrl));
        ui::Label* said = nullptr;
        for (auto& c : describer->children())
            if (auto* l = dynamic_cast<ui::Label*>(c.get())) said = l;
        CHECK(said && said->text().find("Ctrl+Z runs:") == 0 && said->text().find("Undo") != std::string::npos);
        CHECK(w.history->position() == steps);
        picture(*describer, "describe-a-key");
        describer->resizeWindow(describer->leastSize().x, describer->leastSize().y);
        picture(*describer, "describe-a-key-least");
        describer->onEvent(nullptr, keyDown(plat::Key_Escape));
        CHECK(!describer->isWindowShown());
    }
}

void testMessages(MainWindow& w) {
    w.showStatus("The first message", 1000);
    w.showStatus("Autosave failed: no room");
    const auto& log = w.status->log();
    CHECK(log.size() >= 2 && log.back().text == "Autosave failed: no room" && log.back().time.size() == 8);
    settle(1.5);  // (the status bar is empty again; the log keeps them)
    w.showMessages();
    ui::Dialog* d = topDialog(w);
    CHECK(d && d->title() == "Messages");
    ui::ListWidget* list = nullptr;
    if (d)
        for (auto& c : d->children())
            if (auto* l = dynamic_cast<ui::ListWidget*>(c.get())) list = l;
    CHECK(list && list->count() == (int)log.size());
    if (list && list->count() >= 2) {
        std::string last = list->item(list->count() - 1).text, before = list->item(list->count() - 2).text;
        CHECK(last.find("! ") != std::string::npos && last.find("Autosave failed") != std::string::npos);  // (marked)
        CHECK(before.find("The first message") != std::string::npos && before.find("! ") == std::string::npos);
    }
    w.showStatus("A new one while it is open");
    settle();
    CHECK(list && list->item(list->count() - 1).text.find("A new one") != std::string::npos);
    if (d) {
        d->resizeWindow(560, 300);
        picture(*d, "messages");
        d->resizeWindow(d->leastSize().x, d->leastSize().y);
        picture(*d, "messages-least");
        d->reject();
    }
    // a full log: the oldest go
    for (int i = 0; i < (int)ui::StatusBar::LOG_SIZE + 20; i++) w.showStatus("Message " + std::to_string(i));
    CHECK(log.size() == ui::StatusBar::LOG_SIZE && log.front().text == "Message 20");
}

void testFocusAndMenuKey(MainWindow& w) {
    w.focusPane(1);
    CHECK(w.focusWidget() && w.explorerDock->isAncestorOf(w.focusWidget()));
    w.cyclePane(1);
    CHECK(w.focusWidget() == w.timeline);
    w.cyclePane(1);
    CHECK(w.focusWidget() && w.panel->isAncestorOf(w.focusWidget()));
    w.cyclePane(-2);
    CHECK(w.focusWidget() && w.explorerDock->isAncestorOf(w.focusWidget()));
    w.focusPane(0);
    CHECK(w.focusWidget() && w.transport->isAncestorOf(w.focusWidget()));
    w.focusPane(4);
    CHECK(w.focusWidget() && w.master->frame->isAncestorOf(w.focusWidget()));
    ui::Menu* view = barMenu(w, "View");
    ui::Menu* focus = nullptr;
    if (view)
        for (auto& a : view->actions())
            if (a->submenu && commands::plainText(a->text) == "Focus") focus = a->submenu;
    CHECK(focus && entry(focus, "Next part") && entry(focus, "Next part")->shortcut.text() == "F6" &&
          entry(focus, "Track panel"));

    // the Menu key and Shift+F10: the focused control's right-click menu (as a right-click on it)
    ui::Window win;
    win.resizeWindow(200, 100);
    auto* control = win.add<ui::Widget>();
    control->setGeometry(20, 20, 80, 30);
    control->setFocusPolicy(ui::FocusPolicy::Strong);
    int menus = 0;
    control->onEventFilter = [&](ui::Widget*, const char* what) {
        if (std::string(what) == "contextMenu") menus++;
        return std::string(what) == "contextMenu";
    };
    win.showWindow();
    control->setFocus();
    win.onEvent(nullptr, keyDown(plat::Key_Menu));
    win.onEvent(nullptr, keyDown(plat::Key_F10, plat::ModShift));
    CHECK(menus == 2);
    win.hideWindow();
}

// --- the terminal ---

struct Driver {
    MainWindow* w;
    tui::Front* f;
    tui::Screen screen{100, 30};
    void keys(std::vector<tui::Key> ks) {
        for (auto& k : ks) {
            settle(0.05);
            f->key(k);
        }
        settle();
        f->draw(screen);
    }
};

tui::Key key(int k, int mods = 0, std::string text = "") { return tui::Key{k, mods, std::move(text)}; }

void testTerminal() {
    ui::App& app = ui::App::get();
    app.paintWindows = false;
    auto* w = new MainWindow();
    w->resizeWindow(1280, 800);
    w->showWindow();
    w->askBeforeClosing = false;
    tui::Front f(*w);
    Driver d{w, &f};
    std::string inDialog;  // (what a dialog showed, drawn while it waited; then closed)
    app.nestedLoop = [&](const std::function<bool()>& done) {
        settle(0.1);
        f.draw(d.screen);
        inDialog = d.screen.lines();
        f.key(key(plat::Key_Escape));
        for (int i = 0; i < 40 && !done(); i++) settle(0.05);
    };
    w->timeline->addTrack(Kind::Audio);
    d.keys({});
    // the cursor parked on the item with the keyboard (a highlighted cell), for screen readers
    auto parkedOnHighlight = [&] {
        auto [x, y] = d.screen.parked();
        const tui::Cell* c = d.screen.at(x, y);
        return c && (c->st.attr & tui::Reverse);
    };
    for (int i = 0; i < 4; i++) {
        if (!parkedOnHighlight()) printf("not parked on a highlight in part %d: %d, %d\n", (int)f.pane, d.screen.parked().first, d.screen.parked().second);
        CHECK(parkedOnHighlight());
        d.keys({key(plat::Key_Tab)});
    }
    CHECK(d.screen.parkCursor().find("\x1b[") == 0);
    // in a menu: its highlighted entry
    d.keys({key(plat::Key_F10)});
    CHECK(f.menuOpen() && parkedOnHighlight());
    d.keys({key(plat::Key_Escape), key(plat::Key_Escape)});
    // nothing focused: the bottom line's start
    tui::Screen blank(40, 10);
    CHECK(blank.parked() == std::make_pair(0, 9));

    // View → Focus here moves the terminal's keyboard
    w->focusPane(1);
    CHECK(f.pane == tui::Front::Pane::Explorer);
    w->cyclePane(1);
    CHECK(f.pane == tui::Front::Pane::Timeline);
    w->focusPane(4);
    CHECK(f.pane == tui::Front::Pane::Panel && f.currentLane() == std::nullopt);

    // screen-reader mode: drawn again only after a key, a new message or a window
    w->prefs.screenReader = true;
    f.readerShouldDraw();
    CHECK(!f.readerShouldDraw());
    settle(0.5);
    CHECK(!f.readerShouldDraw());  // (meters, the playhead: frozen)
    f.key(key(plat::Key_Down));
    CHECK(f.readerShouldDraw() && !f.readerShouldDraw());
    w->showStatus("Something happened");
    CHECK(f.readerShouldDraw());
    ui::Menu* options = barMenu(*w, "Options");
    CHECK(options && entry(options, "Screen-reader mode (terminal)"));
    w->prefs.screenReader = false;
    CHECK(f.readerShouldDraw());  // (off: always)

    // Shift+F1: what the part with the keyboard does, whole
    d.keys({key(plat::Key_F1, plat::ModShift)});
    CHECK(inDialog.find("What does this do?") != std::string::npos && inDialog.find("mute solo") != std::string::npos);
    f.draw(d.screen);
    CHECK(f.pane == tui::Front::Pane::Panel && d.screen.parked().second > 2);  // (the dialog gone: back on the row)
    util::writeFile(OUT + "/tui-what-does-this-do.txt", inDialog);
    // the Messages window and the manual as text
    w->showMessages();
    f.draw(d.screen);
    CHECK(d.screen.lines().find("Something happened") != std::string::npos);
    util::writeFile(OUT + "/tui-messages.txt", d.screen.lines());
    w->messagesWindow->reject();
    w->showManual();
    f.draw(d.screen);
    CHECK(d.screen.lines().find("What it does") != std::string::npos);
    util::writeFile(OUT + "/tui-manual.txt", d.screen.lines());
    if (ui::Dialog* manual = topDialog(*w)) manual->reject();
    app.nestedLoop = nullptr;
    delete w;
    app.paintWindows = true;
}

}  // namespace

int main() {
    plat::initWithoutDisplay();
    ui::App::get().initHeadless();
    util::makeDirs(OUT);
    util::removeFile(OUT + "/settings.json");
    settings::setPath(OUT + "/settings.json");
    {
        auto* w = new MainWindow();
        w->resizeWindow(1280, 800);
        w->showWindow();
        w->askBeforeClosing = false;
        settle();
        testUndoNamesTheStep(*w);
        testHelpMenu(*w);
        testMessages(*w);
        testFocusAndMenuKey(*w);
        delete w;
    }
    testTerminal();
    TEST_MAIN_END();
}
