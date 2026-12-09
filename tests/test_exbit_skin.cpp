// The Exbit skin (data/skins/exbit.css, the user's design Exbit-Style.svg): the default for a new user, read without
// problems, its greys, its texts 4.5:1 and its focus edges 3:1; the Explorer as drawn at 1920 x 1080 (the waveform's
// box, the ▶, the list's box, within 2 px of the design), its header rows' controls in the list's box.
// Pictures: build/ui-samples/redesign/ (the main window, the Explorer and its top enlarged 3 x).
#include <filesystem>
#include <string>

#include "check.h"
#include "core/css.h"
#include "core/util.h"
#include "gfx/image.h"
#include "paths.h"
#include "platform/platform.h"
#include "ui/colors.h"
#include "ui/explorer.h"
#include "ui/main_window.h"
#include "ui/master_strip.h"
#include "ui/scope_view.h"
#include "ui/timing_rows.h"
#include "ui/toolkit/style.h"
#include "ui/overview.h"
#include "ui/transport_bar.h"
#include "ui/preferences.h"
#include "ui/skin.h"
#include "ui/theme.h"
#include "ui/toolkit/controls.h"

using namespace ui;

namespace {

const std::string OUT = "build/ui-samples/redesign";

// a colour variable of the skin applied (--focus…)
Color rootColor(const std::string& name) {
    std::optional<std::string> value = theme::styles().root().variable(name);
    css::Rgba rgba;
    if (!value || !css::parseColor(*value, rgba)) return Color(255, 0, 255);
    return Color(rgba.r, rgba.g, rgba.b, rgba.a);
}

// checks a pair's contrast and says which pair failed
void checkContrast(const char* what, Color front, Color back, double needed) {
    double ratio = colors::contrast(front, back);
    CHECK(ratio >= needed);
    if (ratio < needed) printf("  %s: %.2f:1 (needs %.1f)\n", what, ratio, needed);
}

// the skin: the default, read without problems, the design's greys, contrast
void testSkin() {
    CHECK(std::string(skin::DEFAULT) == "Exbit" && Preferences().skin == "Exbit");
    skin::Skin exbit = skin::find(skin::DEFAULT);
    CHECK(exbit.name == "Exbit" && exbit.builtin && util::baseName(exbit.path) == "exbit.css");
    std::vector<std::string> problems = skin::apply(exbit);
    CHECK(problems.empty());
    for (auto& problem : problems) printf("  problem: %s\n", problem.c_str());
    CHECK(theme::c("window").hex() == "#1a1a1a" && theme::c("base").hex() == "#333333");
    CHECK(theme::c("button").hex() == "#4d4d4d" && theme::c("window_text").hex() == "#e6e6e6");
    CHECK(theme::c("button_text").hex() == "#ffffff" && theme::shades().line.hex() == "#949494");
    CHECK(theme::metric("explorer-width", 0) == 288 && theme::metric("dock-title-height", 22) == 0);
    // texts 4.5:1 (WCAG 1.4.3)
    checkContrast("window text", theme::c("window_text"), theme::c("window"), 4.5);
    checkContrast("field text", theme::c("text"), theme::c("base"), 4.5);
    checkContrast("button text", theme::c("button_text"), theme::c("button"), 4.5);
    checkContrast("selected text", theme::c("highlighted_text"), theme::c("highlight"), 4.5);
    checkContrast("lit button text", theme::c("accent_text"), theme::c("accent"), 4.5);
    checkContrast("tooltip text", theme::c("tooltip_text"), theme::c("tooltip_base"), 4.5);
    checkContrast("hint on window", theme::c("hint_text"), theme::c("window"), 4.5);
    checkContrast("hint on field", theme::c("hint_text"), theme::c("base"), 4.5);
    checkContrast("ruler text", theme::c("ruler_text"), theme::c("ruler_bg"), 4.5);
    // focus edges 3:1 (1.4.11): around a button, a field, on the window
    Color focus = rootColor("--focus");
    checkContrast("focus on button", focus, theme::c("button"), 3);
    checkContrast("focus on field", focus, theme::c("base"), 3);
    checkContrast("focus on window", focus, theme::c("window"), 3);
    checkContrast("lit focus", theme::c("accent_text"), theme::c("accent"), 3);
    // a dialog's default button: the design's #4d4d4d, told apart by a 1 px #ccc edge (3:1 on the window)
    Button ok("OK");  // (a push button)
    ok.setDefault(true);
    const css::Style& look = ok.computedStyle();
    Color edge = ui::style::color(look, "border-top-color", Color(255, 0, 255));
    CHECK(ui::style::background(look).hex() == "#4d4d4d" && edge.hex() == "#cccccc");
    CHECK(ui::style::px(look, "border-top-width", 0) == 1);
    checkContrast("default button's edge", edge, theme::c("window"), 3);
    checkContrast("default button's text", ui::style::foreground(look), ui::style::background(look), 4.5);
    // a spin box at its least value (Insert time's 1 bar): both chevrons shown, the one that can't step dimmed
    SpinBox spin;
    spin.setRange(1, 999);
    spin.setValue(1);
    CHECK(ui::style::foreground(spin.computedStyle("down-button")).a > 0);
    CHECK(ui::style::foreground(spin.computedStyle("up-button")).a > 0);
}

// a widget's rectangle in the Explorer dock's coordinates
Rect inDock(const Widget* widget, const Widget* dock) {
    Point at = widget->mapTo(dock, Point(0, 0));
    return Rect(at.x, at.y, widget->width(), widget->height());
}

// a rectangle is the design's, its top measured from the Explorer's (y 24.598 in the design), within 2 px
void checkPlace(const char* what, Rect got, double x, double y, double w, double h) {
    double top = y - 24.598;
    bool near = std::abs(got.x - x) <= 2 && std::abs(got.y - top) <= 2 && std::abs(got.w - w) <= 2 && std::abs(got.h - h) <= 2;
    CHECK(near);
    if (!near) printf("  %s: %d,%d %dx%d (the design: %.1f,%.1f %.1fx%.1f)\n", what, got.x, got.y, got.w, got.h, x, top, w, h);
}

// the Explorer at 1920 x 1080, as drawn
void testExplorer() {
    MainWindow* window = new MainWindow();
    window->askBeforeClosing = false;
    window->resizeWindow(1920, 1080);
    window->showWindow();
    for (int frame = 0; frame < 3; frame++) {
        App::get().advanceTimers(0.02);
        App::get().tick();
    }
    App::get().doLayouts();
    CHECK(window->skin.name == "Exbit");  // (a new user: no skin chosen)
    Widget* dock = window->explorerDock;
    Explorer* explorer = window->explorer;
    CHECK(std::abs(dock->width() - 288) <= 2 && dock->mapToWindow(Point(0, 0)).x == 0);
    CHECK(!static_cast<ExplorerDock*>(dock)->titleBar()->isVisible());
    checkPlace("waveform", inDock(explorer->waveform, dock), 6.35, 31.392, 275.256, 150.843);
    checkPlace("play", inDock(explorer->playButton, dock).adjusted(1, 1, -1, -1), 6.35, 192.461, 11, 11);  // (its icon)
    Widget* list = explorer->folderBox->parent();
    Rect listRect = inDock(list, dock);
    double listHeight = dock->height() - (213.478 - 24.598) - (1080 - 1073.315);  // (to 6.7 px above the Explorer's foot)
    checkPlace("list", listRect, 6.35, 213.478, 275.256, listHeight);
    // the header rows' controls inside the list's box
    for (Widget* control : {(Widget*)explorer->folderBox, (Widget*)explorer->addButton, (Widget*)explorer->removeButton,
                            (Widget*)explorer->rescanButton, (Widget*)explorer->searchBox, (Widget*)explorer->filterButton,
                            (Widget*)explorer->previewButton, (Widget*)explorer->loopButton, (Widget*)explorer->syncButton,
                            (Widget*)explorer->stopButton}) {
        Rect r = inDock(control, dock);
        bool inside = control->parent() == list && control->isVisible() && listRect.intersected(r) == r && r.w > 0;
        CHECK(inside);
        if (!inside) printf("  %s: not in the list's box\n", control->toolTip().c_str());
    }
    // the pixels: #1a1a1a around, #333 boxes, a white ▶
    const Image& frame = window->framebuffer();
    Point origin = dock->mapToWindow(Point(0, 0));
    float scale = (float)frame.width() / window->width();
    auto pixel = [&](int x, int y) { return frame.colorAt((int)((origin.x + x) * scale), (int)((origin.y + y) * scale)).hex(); };
    CHECK(pixel(2, 100) == "#1a1a1a" && pixel(140, 20) == "#333333");
    if (pixel(2, 100) != "#1a1a1a" || pixel(140, 20) != "#333333") printf("  pixels: %s %s\n", pixel(2, 100).c_str(), pixel(140, 20).c_str());
    CHECK(pixel(140, listRect.bottom() - 4) == "#333333" && pixel(140, listRect.bottom() + 3) == "#1a1a1a");
    Rect play = inDock(explorer->playButton, dock);
    CHECK(pixel(play.x + 3, play.y + play.h / 2) == "#ffffff");
    // the master section as the design's: no scope under the Master row (the waveform is in the title bar), Master -
    // BPM, Volume and Pan at y 72.7, 101.6 and 130.6, the #949494 line at 158.3
    CHECK(!window->master->scope->isVisible());
    auto topOf = [](Widget* w) { return w->mapToWindow(Point(0, 0)).y; };
    CHECK_NEAR(topOf(window->tempoRow), 72.7, 2);
    CHECK_NEAR(topOf(window->volumeRow), 101.6, 2);
    CHECK_NEAR(topOf(window->panRow), 130.6, 2);
    CHECK_NEAR(window->panRow->mapToWindow(Point(0, window->panRow->height())).y, 158.3, 2);
    printf("  rows at y %d, %d, %d; the line at %d\n", topOf(window->tempoRow), topOf(window->volumeRow), topOf(window->panRow),
           window->panRow->mapToWindow(Point(0, window->panRow->height())).y);
    auto at = [&](int x, int y) { return frame.colorAt((int)(x * scale), (int)(y * scale)).hex(); };
    CHECK(at(1800, 159) == "#949494");  // (the design's 158.3 to 159.9)
    // under the track headers: #333 as the timeline, the scroll bar's strip #1a1a1a at the foot (the design's)
    CHECK(at(1800, 600) == "#333333" && at(1800, 1072) == "#1a1a1a");
    if (at(1800, 600) != "#333333" || at(1800, 1072) != "#1a1a1a")
        printf("  under the headers: %s, at the foot %s\n", at(1800, 600).c_str(), at(1800, 1072).c_str());
    // the real icons (data/icons): the master's automation button shows its icon, not a word
    CHECK(window->master->lanesButton->text().empty());
    // pictures
    util::makeDirs(OUT);
    savePng(OUT + "/main-window-1920x1080.png", frame);
    Rect dockRect((int)(origin.x * scale), (int)(origin.y * scale), (int)(dock->width() * scale), (int)(dock->height() * scale));
    savePng(OUT + "/explorer.png", frame.copy(dockRect));
    Image top = frame.copy(Rect(dockRect.x, dockRect.y, dockRect.w, (int)(260 * scale)));
    savePng(OUT + "/explorer-top-3x.png", top.scaled(top.width() * 3, top.height() * 3));
    window->requestClose();
}

// the main window as a new user sees it, in Exbit's own frame (its ─ □ ✕), at 1920 × 1080 and 2560 × 1440
void testFinalPictures() {
    App::get().setFramesWhenHeadless(true);
    MainWindow* window = new MainWindow();
    window->askBeforeClosing = false;
    window->showWindow();
    App::get().advanceTimers(7);  // (the sound device's message gone: the title back)
    for (Point size : {Point(1920, 1080), Point(2560, 1440)}) {
        window->resizeWindow(size.x, size.y);
        for (int tick = 0; tick < 3; tick++) {
            App::get().advanceTimers(0.02);
            App::get().tick();
        }
        CHECK(window->transport->closeAction->button->isVisible());
        savePng(OUT + "/final-" + std::to_string(size.x) + "x" + std::to_string(size.y) + ".png", window->framebuffer());
    }
    window->requestClose();
    App::get().setFramesWhenHeadless(false);
}

// a window as a new one opens: shown, its first frames run
MainWindow* openWindow() {
    MainWindow* window = new MainWindow();
    window->askBeforeClosing = false;
    window->resizeWindow(1280, 800);
    window->showWindow();
    App::get().advanceTimers(0.02);
    App::get().tick();
    App::get().doLayouts();
    return window;
}

// View → Project overview: hidden in the Exbit skin until shown (the design has no overview), the choice remembered;
// another skin without a choice shows it
void testOverview() {
    MainWindow* window = openWindow();
    ui::Action* entry = nullptr;
    for (auto& a : window->transport->menus[2]->actions())
        if (a->text == "Project &overview") entry = a.get();
    CHECK(entry && entry->checkable && !entry->checked && !entry->tooltip.empty());
    CHECK(!window->overview->isVisible() && !window->overviewCaption->isVisible());
    if (entry) ui::Menu::activate(entry);
    App::get().doLayouts();
    CHECK(window->overview->isVisible() && window->overviewCaption->isVisible() && entry && entry->checked);
    CHECK(window->overview->height() > 0 && Preferences::load().overview == 1);
    window->requestClose();
    App::get().collectGarbage();
    window = openWindow();  // (remembered)
    CHECK(window->overview->isVisible());
    window->showOverview(false);
    CHECK(!window->overview->isVisible() && Preferences::load().overview == 0);
    window->requestClose();
    App::get().collectGarbage();
    settings::remove("options/overview");  // (no choice: the skin's)
    Preferences dark = Preferences::load();
    dark.skin = "Dark";
    dark.save();
    window = openWindow();
    CHECK(window->skin.name == "Dark" && window->overview->isVisible());
    window->requestClose();
    App::get().collectGarbage();
    Preferences back = Preferences::load();
    back.skin = "Exbit";
    back.save();
}

// 👁 View → Master scope: hidden in the Exbit skin until shown (the design's waveform is in the title bar), the choice
// remembered; another skin without a choice shows it
void testScope() {
    MainWindow* window = openWindow();
    ui::Action* entry = nullptr;
    for (auto& a : window->transport->menus[2]->actions())
        if (a->text == "Master &scope") entry = a.get();
    CHECK(entry && entry->checkable && !entry->checked && !window->master->scope->isVisible());
    if (entry) ui::Menu::activate(entry);
    CHECK(window->master->scope->isVisible() && ScopeSettings::fromJson(Json::parse(Preferences::load().scope)).shown);
    window->requestClose();
    App::get().collectGarbage();
    window = openWindow();  // (remembered)
    CHECK(window->master->scope->isVisible());
    window->requestClose();
    App::get().collectGarbage();
    settings::remove("options/scope");  // (no choice: the skin's)
    Preferences dark = Preferences::load();
    dark.skin = "Dark";
    dark.save();
    window = openWindow();
    CHECK(window->skin.name == "Dark" && window->master->scope->isVisible());
    window->requestClose();
    App::get().collectGarbage();
    Preferences back = Preferences::load();
    back.skin = "Exbit";
    back.save();
}

// the ▾ of drop-down lists and menu buttons, in every built-in skin that draws it with lines (default.css; not 90s, XP
// or 7, which have their own pictures): 8-10 px wide (the chevron spans 0.6 of icon-size), lines 2 px as the design's
void testDropDownArrows() {
    for (const skin::Skin& s : skin::library()) {
        if (!s.builtin) continue;
        skin::apply(s);
        ComboBox combo;
        Button button("Presets");
        for (Widget* w : std::vector<Widget*>{&combo, &button}) {
            const css::Style& arrow = w->computedStyle("arrow");
            if (arrow.has("-tiny-glyph")) continue;
            double wide = arrow.length("icon-size", 10) * 0.6, stroke = arrow.length("stroke-width", 0);
            CHECK(wide >= 8 && wide <= 10 && stroke >= 2);
            if (wide < 8 || wide > 10 || stroke < 2) printf("  %s ▾: %.1f px wide, %.1f px lines\n", s.name.c_str(), wide, stroke);
        }
    }
    skin::apply(skin::find(skin::DEFAULT));
}

}  // namespace

int main() {
    plat::initWithoutDisplay();
    std::filesystem::remove_all(OUT + "/tmp");  // (a new user: no skin or settings from the last run)
    skin::setBuiltinDir("data/skins");
    paths::setDataDir(util::absolutePath(OUT + "/tmp/data"));
    App::get().initHeadless();
    util::makeDirs(OUT + "/tmp");
    settings::setPath(OUT + "/tmp/settings.json");
    transport_bar::iconFolder = "data/icons";  // (the program finds them next to itself)
    testSkin();
    testExplorer();
    App::get().collectGarbage();
    testOverview();
    testScope();
    testDropDownArrows();
    App::get().collectGarbage();
    testFinalPictures();
    TEST_MAIN_END();
}
