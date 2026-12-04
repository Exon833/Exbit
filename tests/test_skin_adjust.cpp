// Options → Skin: Automatic (Light/Dark), which follows the system's light or dark mode, and Adjust colours… (hue,
// saturation, brightness and contrast of every :root colour of the skin, with a warning when a pair falls under its
// contrast floor). Headless.
#include <string>

#include "check.h"
#include "core/util.h"
#include "paths.h"
#include "platform/platform.h"
#include "ui/main_window.h"
#include "ui/skin.h"
#include "ui/theme.h"
#include "ui/toolkit/widget.h"
#include "ui/toolkit/controls.h"
#include "ui/toolkit/menu.h"

namespace {
const std::string TMP = "build/test-skin-adjust";

// the action of that text in a menu (or null)
ui::Action* actionNamed(const ui::Menu& m, const std::string& text) {
    for (auto& a : m.actions())
        if (a->text == text) return a.get();
    return nullptr;
}

// the colour transform on its own: none at the defaults; each slider does what it says
void testAdjustColor() {
    skin::Adjustments none;
    CHECK(none.isDefault());
    Color window(43, 45, 49), red(200, 40, 40);
    CHECK(skin::adjustColor(red, none, window) == red);
    skin::Adjustments a;
    a.hue = 180;
    Color cyan = skin::adjustColor(red, a, window);
    CHECK(cyan.r < 60 && cyan.g > 180 && cyan.b > 180);
    a = {};
    a.saturation = 0;
    Color grey = skin::adjustColor(red, a, window);
    CHECK(grey.r == grey.g && grey.g == grey.b);
    a = {};
    a.brightness = 50;  // (halfway to white)
    Color lighter = skin::adjustColor(Color(0, 0, 0), a, window);
    CHECK(std::abs(lighter.r - 128) <= 1);
    a = {};
    a.contrast = 50;  // (halfway to the window)
    Color closer = skin::adjustColor(Color(243, 245, 249), a, window);
    CHECK(std::abs(closer.r - 143) <= 1 && std::abs(closer.b - 149) <= 1);
    CHECK(skin::adjustColor(Color(10, 20, 30, 77), a, window).a == 77);  // (alpha kept)
    // as remembered: "hue saturation brightness contrast"; out-of-range or unreadable: clamped or the defaults
    skin::Adjustments read = skin::Adjustments::fromText("-30 80 10 120");
    CHECK(read.hue == -30 && read.saturation == 80 && read.brightness == 10 && read.contrast == 120);
    CHECK(skin::Adjustments::fromText(read.toText()).toText() == read.toText());
    CHECK(skin::Adjustments::fromText("").isDefault() && skin::Adjustments::fromText("nonsense").isDefault());
    CHECK(skin::Adjustments::fromText("999 999 999 999").hue == 180);
}

// put on a skin: the adjustments change its colours, the defaults put them back; the contrast check warns
void testApply() {
    skin::setBuiltinDir("data/skins");
    skin::Skin dark = skin::find("Dark");
    skin::setAdjustments({});
    CHECK(skin::apply(dark).empty());
    Color window = theme::c("window"), accent = theme::c("accent");
    CHECK(skin::contrastWarnings().empty());
    skin::Adjustments a;
    a.hue = 120;
    skin::setAdjustments(a);
    CHECK(skin::apply(dark).empty());
    CHECK(!(theme::c("accent") == accent));
    a = {};
    a.contrast = 20;  // (everything close to the window: texts can't be read)
    skin::setAdjustments(a);
    skin::apply(dark);
    CHECK(!skin::contrastWarnings().empty());
    skin::setAdjustments({});
    skin::apply(dark);
    CHECK(theme::c("window") == window && theme::c("accent") == accent && skin::contrastWarnings().empty());
}

// Automatic: the Dark or the Light skin, as the system says (dark when it can't tell)
void testAutomatic() {
    skin::Skin s = skin::find(skin::AUTOMATIC);
    CHECK(s.name == (skin::systemPrefersDark() ? "Dark" : "Light"));
    // the menu: Automatic, and Adjust colours… (the terminal shows the same menus)
    auto* w = new MainWindow();
    w->askBeforeClosing = false;
    w->fillSkinMenu();
    ui::Action* automatic = actionNamed(*w->skinMenu, "&Automatic (Light/Dark)");
    CHECK(automatic && actionNamed(*w->skinMenu, "Adjust &colours…"));
    if (automatic) automatic->triggered();
    CHECK(w->prefs.skin == skin::AUTOMATIC && w->skin.name == s.name);
    w->fillSkinMenu();
    automatic = actionNamed(*w->skinMenu, "&Automatic (Light/Dark)");
    CHECK(automatic && automatic->checked);
    // Adjust colours…: its first slider is the hue; moving it tells the new values
    bool told = false;
    ui::Window* dialog = skin::adjustColoursDialog(w, [&](const skin::Adjustments& a) { told = a.hue == 30; });
    ui::Slider* hue = nullptr;
    for (auto& child : dialog->children())
        if (!hue) hue = dynamic_cast<ui::Slider*>(child.get());
    CHECK(hue && hue->minimum() == -180 && hue->maximum() == 180);
    if (hue) hue->setValue(30);
    CHECK(told);
    dialog->close();
    w->close();
}
}  // namespace

int main() {
    plat::initWithoutDisplay();
    ui::App::get().initHeadless();
    util::makeDirs(TMP);
    settings::setPath(util::joinPath(TMP, "settings.json"));
    paths::setDataDir(util::absolutePath(TMP + "/data"));
    testAdjustColor();
    testApply();
    testAutomatic();
    TEST_MAIN_END();
}
