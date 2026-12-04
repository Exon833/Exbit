// The grid's hierarchy (bars stand apart from beats, beats from finer lines) in every skin, Options → Grid contrast,
// and new tracks' colours from the skin's equal-lightness palette (--palette-1 … 12). Headless.
#include <set>
#include <string>

#include "check.h"
#include "core/util.h"
#include "paths.h"
#include "platform/platform.h"
#include "ui/colors.h"
#include "ui/main_window.h"
#include "ui/skin.h"
#include "ui/theme.h"
#include "ui/toolkit/menu.h"

namespace {
const std::string TMP = "build/test-grid-palette";

// the action of that text in a menu, or in one of its submenus (or null)
ui::Action* findAction(const ui::Menu& menu, const std::string& text) {
    for (auto& a : menu.actions()) {
        if (a->text == text) return a.get();
        if (a->submenu)
            if (ui::Action* found = findAction(*a->submenu, text)) return found;
    }
    return nullptr;
}

// every skin: finer lines < beats < bars, each step clearly bigger than the one below it
void testHierarchy() {
    for (const skin::Skin& s : skin::library()) {
        CHECK(skin::apply(s).empty());
        Color lane = theme::c("lane");
        double fine = contrastRatio(theme::c("grid_fine"), lane), beat = contrastRatio(theme::c("grid"), lane),
               bar = contrastRatio(theme::c("grid_bar"), lane);
        util::debugf("%s: grid %.2f / %.2f / %.2f", s.name.c_str(), fine, beat, bar);
        CHECK(bar >= 2.2 && bar >= beat * 1.4 && beat >= fine * 1.2);
        if (!(bar >= 2.2 && bar >= beat * 1.4 && beat >= fine * 1.2))
            printf("  %s: grid %.2f / %.2f / %.2f\n", s.name.c_str(), fine, beat, bar);
    }
}

// Grid contrast: 200 % doubles the grid's distance from the lane, 50 % halves it, 100 % is the skin's own
void testGridContrast() {
    skin::Skin dark = skin::find("Dark");
    skin::setGridContrast(100);
    skin::apply(dark);
    Color lane = theme::c("lane"), bar = theme::c("grid_bar");
    skin::setGridContrast(200);
    CHECK(skin::apply(dark).empty());
    Color wide = theme::c("grid_bar");
    CHECK(std::abs((wide.r - lane.r) - 2 * (bar.r - lane.r)) <= 1 && std::abs((wide.b - lane.b) - 2 * (bar.b - lane.b)) <= 1);
    CHECK(contrastRatio(wide, lane) > contrastRatio(bar, lane) * 1.5);
    skin::setGridContrast(50);
    skin::apply(dark);
    CHECK(contrastRatio(theme::c("grid_bar"), lane) < contrastRatio(bar, lane));
    CHECK(theme::c("lane") == lane);  // (the lane stays)
    skin::setGridContrast(1000);  // (clamped)
    CHECK(skin::gridContrast() == 300);
    skin::setGridContrast(100);
    skin::apply(dark);
    CHECK(theme::c("grid_bar") == bar);
}

// the palette: twelve colours, readable on the lane; new tracks take them farthest hue first, none twice
void testPalette() {
    skin::apply(skin::find("Dark"));
    Color lane = theme::c("lane");
    std::vector<std::string> taken;
    std::set<std::string> palette;
    for (int i = 1; i <= 12; i++) {
        Color c = theme::c("palette_" + std::to_string(i));
        CHECK(contrastRatio(c, lane) >= 4.5);
        palette.insert(c.hexRgb());
    }
    CHECK(palette.size() == 12);
    CHECK(colors::randomColor({}) == theme::c("palette_1").hexRgb());
    for (int i = 0; i < 12; i++) taken.push_back(colors::randomColor(taken));
    std::set<std::string> distinct(taken.begin(), taken.end());
    CHECK(distinct.size() == 12 && distinct == palette);
    CHECK(taken[1] == theme::c("palette_7").hexRgb());  // (the second: the opposite hue)
}

// the menu: Options → Grid contrast (the terminal shows the same menus); a choice is remembered and shown at once
void testMenu() {
    auto* w = new MainWindow();
    w->askBeforeClosing = false;
    ui::Action* twice = nullptr;
    for (auto& m : w->menuBar->menus())
        if (!twice) twice = findAction(*m, "200 %");
    CHECK(twice && twice->menu && twice->menu->title == "&Grid contrast");
    Color before = theme::c("grid_bar");
    if (twice) twice->triggered();
    CHECK(w->prefs.gridContrast == 200 && Preferences::load().gridContrast == 200);
    CHECK(!(theme::c("grid_bar") == before));
    w->setGridContrast(100);
    CHECK(theme::c("grid_bar") == before);
    w->close();
}
}  // namespace

int main() {
    plat::initWithoutDisplay();
    ui::App::get().initHeadless();
    util::makeDirs(TMP);
    settings::setPath(util::joinPath(TMP, "settings.json"));
    paths::setDataDir(util::absolutePath(TMP + "/data"));
    skin::setBuiltinDir("data/skins");
    testHierarchy();
    testGridContrast();
    testPalette();
    testMenu();
    TEST_MAIN_END();
}
