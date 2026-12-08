// The transport's buttons without their SVG icons (a missing icons folder): each Unicode stand-in (▶ ● ⏮ ⟲ ⇥ ⌨ ⤓)
// fills --transport-icon-size by its ink (its larger side within 2 px of it) and sits in the button's middle, so the
// set reads as one size however unlike the fonts' symbols are; and the SVG icons fill the same size. And a button's inset top highlight (default.css's
// box-shadow) is drawn, while a rule setting only inset shadows leaves widgets' paint areas alone.
// Pictures: build/ui-samples/transport-glyphs/fallbacks.png, icons.png
#include <string>
#include <vector>

#include "check.h"
#include "core/util.h"
#include "gfx/image.h"
#include "ui/skin.h"
#include "ui/theme.h"
#include "ui/toolkit/widget.h"
#include "ui/transport_bar.h"

using namespace ui;

int main() {
    App::get().initHeadless();
    skin::apply(skin::find("Dark"));
    const std::vector<std::string> glyphs{"▶", "●", "⏮", "⟲", "⇥", "⌨", "⤓", "⏸"};
    const std::vector<std::string> icons{"play", "record", "return_to_start", "loop", "follow", "keyboard", "capture", "pause"};
    const int size = theme::metric("transport-button-size", 28), icon = theme::metric("transport-icon-size", 14);
    Window w(plat::WindowOptions{});
    w.resizeWindow(size * (int)glyphs.size() + 8, 2 * size + 8);
    std::vector<IconButton*> buttons;
    transport_bar::iconFolder = "data/icons";  // (the program's own; row 0 asks for an icon there is no file of)
    for (int row = 0; row < 2; row++)  // (row 0: the Unicode stand-ins; row 1: the SVG icons)
        for (size_t i = 0; i < glyphs.size(); i++) {
            auto* b = w.add<IconButton>(row ? icons[i] : "missing", glyphs[i]);
            b->setGeometry(4 + (int)i * size, 4 + row * size, size, size);
            buttons.push_back(b);
        }
    w.showWindow();
    const Image& fb = w.framebuffer();
    Color text = ui::style::foreground(buttons[0]->computedStyle("icon"));
    for (int row = 0; row < 2; row++) {
        w.invalidate(w.outerRect());
        w.flush();
        int y0 = 4 + row * size;
        for (size_t i = 0; i < glyphs.size(); i++) {
            // the ink: pixels a quarter of the way or more from the button's colour to the icon's (below its top
            // highlight row: the anti-aliased edges count, as the eye sees them)
            int x0 = 4 + (int)i * size, minX = 1 << 20, minY = 1 << 20, maxX = -1, maxY = -1;
            Color face = fb.colorAt(x0 + 2, y0 + size - 3);
            for (int y = y0 + 2; y < y0 + size - 1; y++)
                for (int x = x0 + 1; x < x0 + size - 1; x++) {
                    Color c = fb.colorAt(x, y);
                    int toText = std::abs(c.r - text.r) + std::abs(c.g - text.g) + std::abs(c.b - text.b);
                    int toFace = std::abs(c.r - face.r) + std::abs(c.g - face.g) + std::abs(c.b - face.b);
                    if (toFace * 3 < toText) continue;
                    minX = std::min(minX, x), maxX = std::max(maxX, x), minY = std::min(minY, y), maxY = std::max(maxY, y);
                }
            int inkW = maxX - minX + 1, inkH = maxY - minY + 1, larger = std::max(inkW, inkH);
            printf("  %s: ink %dx%d (icon size %d)\n", row ? icons[i].c_str() : glyphs[i].c_str(), inkW, inkH, icon);
            int want = row ? std::max(1, ui::style::px(buttons[(size_t)row * glyphs.size() + i]->computedStyle("icon"), "width", icon))
                           : icon;  // (an icon of the title bar's: its own size, IconButton#play::icon's width)
            CHECK(maxX >= 0 && std::abs(larger - want) <= 2);
            // centred: the ink's middle within 1.5 px of the button's
            CHECK(std::abs((minX + maxX) / 2.0 - (x0 + size / 2.0 - 0.5)) <= 1.5);
            CHECK(std::abs((minY + maxY) / 2.0 - (y0 + size / 2.0 - 0.5)) <= 1.5);
        }
        util::makeDirs("build/ui-samples/transport-glyphs");
        CHECK(savePng(std::string("build/ui-samples/transport-glyphs/") + (row ? "icons" : "fallbacks") + ".png", fb));
    }
    // the top highlight: the button's first row inside its border is lighter than its face below (Dark)
    Color top = fb.colorAt(4 + size / 2, 4 + 1), face = fb.colorAt(4 + 3, 4 + size - 3);
    CHECK(top.r + top.g + top.b > face.r + face.g + face.b);
    // (inset shadows only: a widget paints inside its rect, as before)
    CHECK(buttons[0]->paintRect() == buttons[0]->rect());
    TEST_MAIN_END();
}
