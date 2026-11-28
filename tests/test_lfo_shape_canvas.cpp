// The LFO's Drawn shape editor (ui/line_shape_canvas.h) headless: dragging points (kept between their neighbours,
// the ends' x fixed), adding and removing them with double-clicks, bending a segment by its middle handle, the
// right-click menu, every key, `changed` fired with the edited shape, the text picture for exbit --tui, and nonsense
// shapes made safe. Pictures go to build/ui-samples/lfo-shape/.
#include <cmath>
#include <string>
#include <vector>

#include "check.h"
#include "core/util.h"
#include "gfx/image.h"
#include "platform/platform.h"
#include "ui/line_shape_canvas.h"
#include "ui/theme.h"
#include "ui/toolkit/menu.h"
#include "ui/toolkit/widget.h"

using namespace subsynth;

namespace {
const std::string OUT = "build/ui-samples/lfo-shape";

// a mouse event at a point with a button
ui::MouseEvent mouseAt(PointF at, int button = plat::LeftButton, int mods = 0) {
    ui::MouseEvent e;
    e.pos = Point((int)std::lround(at.x), (int)std::lround(at.y));
    e.button = button;
    e.buttons = button;
    e.mods = mods;
    return e;
}

// press at one point, move to another in a few steps, let go
void dragFromTo(LineShapeCanvas* canvas, PointF from, PointF to) {
    ui::MouseEvent press = mouseAt(from);
    canvas->mousePress(press);
    for (int step = 1; step <= 4; step++) {
        ui::MouseEvent move = mouseAt(PointF(from.x + (to.x - from.x) * step / 4, from.y + (to.y - from.y) * step / 4));
        canvas->mouseMove(move);
    }
    ui::MouseEvent release = mouseAt(to);
    canvas->mouseRelease(release);
}

// a key pressed on the canvas
bool pressKey(LineShapeCanvas* canvas, int key, int mods = 0) {
    ui::KeyEvent e;
    e.key = key;
    e.mods = mods;
    return canvas->keyPress(e);
}

// the window painted and saved as a picture
void savePicture(ui::Window& window, const std::string& name) {
    window.showWindow();
    ui::App::get().doLayouts();
    window.update();
    ui::App::get().tick();
    CHECK(savePng(OUT + "/" + name + ".png", window.framebuffer()));
}

// the menu's action whose text starts so
ui::Action* actionNamed(const ui::Menu& menu, const std::string& text) {
    for (auto& action : menu.actions())
        if (action->text.compare(0, text.size(), text) == 0) return action.get();
    return nullptr;
}
}  // namespace

static void testEditing() {
    ui::Window window;
    window.resizeWindow(640, 320);
    LineShapeCanvas* canvas = window.add<LineShapeCanvas>();
    canvas->setGeometry(0, 0, 640, 320);
    int changes = 0, finals = 0;
    LineShape lastShape;
    canvas->changed = [&](const LineShape& shape, bool final) {
        changes++, finals += final ? 1 : 0;
        lastShape = shape;
    };
    ui::App::get().doLayouts();
    CHECK(canvas->shape.points.size() == 3);  // (the default triangle)
    canvas->setFocus();
    savePicture(window, "triangle");

    // drag the middle point to the left and down: x kept between its neighbours, y followed
    Rect a = canvas->area();
    dragFromTo(canvas, canvas->pointPosition(1), PointF(a.x + a.w * 0.25, a.y + a.h * 0.25));
    CHECK_NEAR(canvas->shape.points[1].x, 0.25, 0.01);
    CHECK_NEAR(canvas->shape.points[1].y, 0.5, 0.02);
    CHECK(changes >= 4 && finals == 1 && lastShape.points.size() == 3);
    CHECK_NEAR(lastShape.points[1].x, canvas->shape.points[1].x, 1e-12);
    dragFromTo(canvas, canvas->pointPosition(1), PointF(a.x - 100, a.y - 100));  // past the left edge: at the first's x
    CHECK(canvas->shape.points[1].x == 0 && canvas->shape.points[1].y == 1);
    dragFromTo(canvas, canvas->pointPosition(1), PointF(a.x + a.w * 0.5, a.y + a.h * 0.5));
    // the ends: dragged sideways, their x stays
    dragFromTo(canvas, canvas->pointPosition(0), PointF(a.x + a.w * 0.3, a.y + 2));
    CHECK(canvas->shape.points[0].x == 0 && canvas->shape.points[0].y > 0.95);
    dragFromTo(canvas, canvas->pointPosition(2), PointF(a.x + a.w * 0.6, a.bottom() - 2));
    CHECK(canvas->shape.points[2].x == 1 && canvas->shape.points[2].y < -0.95);

    // double-click empty space: a point there (selected); double-click it: gone again; the ends stay
    int before = changes;
    ui::MouseEvent add = mouseAt(PointF(a.x + a.w * 0.75, a.y + a.h * 0.25));
    canvas->mouseDoubleClick(add);
    CHECK(canvas->shape.points.size() == 4 && canvas->selected == 2);
    CHECK_NEAR(canvas->shape.points[2].x, 0.75, 0.01);
    CHECK_NEAR(canvas->shape.points[2].y, 0.5, 0.02);
    CHECK(changes == before + 1);
    savePicture(window, "added");
    ui::MouseEvent remove = mouseAt(canvas->pointPosition(2));
    canvas->mouseDoubleClick(remove);
    CHECK(canvas->shape.points.size() == 3);
    ui::MouseEvent end = mouseAt(canvas->pointPosition(0));
    canvas->mouseDoubleClick(end);
    CHECK(canvas->shape.points.size() == 3);

    // a segment's middle handle dragged up: it bows up (a rising segment: curve > 0)
    CHECK(canvas->shape.points[0].y > canvas->shape.points[1].y);  // (falling from 1 to 0, then to -1)
    PointF handle = canvas->curveHandlePosition(1);  // (0.5, 0) → (1, -1): falling
    dragFromTo(canvas, handle, PointF(handle.x, handle.y - a.h * 0.2));
    CHECK(canvas->shape.points[1].curve < 0);  // falling and bowed up: eased in
    CHECK(lineShapeValue(canvas->shape, 0.75) > -0.5);
    savePicture(window, "curved");

    // the right-click menu: Curve straight, Remove
    ui::Menu menu;
    canvas->fillPointMenu(menu, 1);
    ui::Action* straight = actionNamed(menu, "Curve straight");
    ui::Action* removeAction = actionNamed(menu, "Remove");
    CHECK(straight && removeAction && removeAction->enabled);
    if (straight) ui::Menu::activate(straight);
    CHECK(canvas->shape.points[1].curve == 0);
    if (removeAction) ui::Menu::activate(removeAction);
    CHECK(canvas->shape.points.size() == 2);
    ui::Menu endMenu;
    canvas->fillPointMenu(endMenu, 0);
    ui::Action* removeEnd = actionNamed(endMenu, "Remove");
    CHECK(removeEnd && !removeEnd->enabled);
}

static void testKeys() {
    ui::Window window;
    window.resizeWindow(480, 240);
    LineShapeCanvas* canvas = window.add<LineShapeCanvas>();
    canvas->setGeometry(0, 0, 480, 240);
    int changes = 0;
    canvas->changed = [&](const LineShape&, bool) { changes++; };
    canvas->setFocus();
    // Right / Left: the point chosen (stopping at the ends)
    CHECK(canvas->selected == 0);
    CHECK(pressKey(canvas, plat::Key_Right) && canvas->selected == 1);
    pressKey(canvas, plat::Key_Right), pressKey(canvas, plat::Key_Right);
    CHECK(canvas->selected == 2);
    pressKey(canvas, plat::Key_Left);
    CHECK(canvas->selected == 1);
    // Up / Down: its value by a 32nd (Shift: a 256th)
    pressKey(canvas, plat::Key_Down);
    CHECK_NEAR(canvas->shape.points[1].y, 1 - 1.0 / 32, 1e-12);
    pressKey(canvas, plat::Key_Up, plat::ModShift);
    CHECK_NEAR(canvas->shape.points[1].y, 1 - 1.0 / 32 + 1.0 / 256, 1e-12);
    pressKey(canvas, plat::Key_Up), pressKey(canvas, plat::Key_Up);
    CHECK(canvas->shape.points[1].y == 1);  // (kept in -1…1)
    // Shift+Left / Right: its x by a 64th, kept between its neighbours
    pressKey(canvas, plat::Key_Right, plat::ModShift);
    CHECK_NEAR(canvas->shape.points[1].x, 0.5 + 1.0 / 64, 1e-12);
    for (int i = 0; i < 100; i++) pressKey(canvas, plat::Key_Left, plat::ModShift);
    CHECK(canvas->shape.points[1].x == 0);
    pressKey(canvas, plat::Key_Right, plat::ModShift);
    CHECK_NEAR(canvas->shape.points[1].x, 1.0 / 64, 1e-12);
    // Insert: a point after it, halfway to the next, on the line; selected
    double expectedX = (canvas->shape.points[1].x + 1) / 2, expectedY = lineShapeValue(canvas->shape, expectedX);
    CHECK(pressKey(canvas, plat::Key_Insert));
    CHECK(canvas->shape.points.size() == 4 && canvas->selected == 2);
    CHECK_NEAR(canvas->shape.points[2].x, expectedX, 1e-12);
    CHECK_NEAR(canvas->shape.points[2].y, expectedY, 1e-12);
    // C: its curve -0.5, 0, 0.5, -0.5…
    pressKey(canvas, 'C');
    CHECK(canvas->shape.points[2].curve == 0.5);
    pressKey(canvas, 'C');
    CHECK(canvas->shape.points[2].curve == -0.5);
    pressKey(canvas, 'C');
    CHECK(canvas->shape.points[2].curve == 0);
    // S: smooth on and off
    pressKey(canvas, 'S');
    CHECK(canvas->shape.smooth);
    savePicture(window, "smooth");
    pressKey(canvas, 'S');
    CHECK(!canvas->shape.smooth);
    // Delete: gone, the one before selected; an end never goes
    CHECK(pressKey(canvas, plat::Key_Delete));
    CHECK(canvas->shape.points.size() == 3 && canvas->selected == 1);
    pressKey(canvas, plat::Key_Left);
    pressKey(canvas, plat::Key_Delete);
    CHECK(canvas->shape.points.size() == 3);
    CHECK(changes >= 15);
    CHECK(!pressKey(canvas, 'Q'));  // (other keys go on to the window)

    // as text: a picture of the shape, the chosen point's numbers on the last row
    std::vector<ui::TextCell> cells;
    CHECK(canvas->textCells(40, 10, cells) && cells.size() == 400);
    std::string lastRow;
    for (int col = 0; col < 40; col++) {
        char32_t ch = cells[(size_t)(9 * 40 + col)].ch;
        lastRow += ch < 128 ? (char)ch : '?';
    }
    printf("   the text picture's last row: \"%s\"\n", lastRow.c_str());
    CHECK(lastRow.find("1/3") != std::string::npos && lastRow.find("y") != std::string::npos);
    int marks = 0;
    for (const ui::TextCell& cell : cells) marks += cell.ch != U' ' ? 1 : 0;
    CHECK(marks > 40);
    CHECK(canvas->textCells(1, 1, cells));  // (tiny: no crash)

    // a nonsense shape given: made safe at once, and drawn
    canvas->shape.points = {{0.5, std::nan(""), 0}, {2, 7, 9}};
    canvas->selected = 40;
    ui::App::get().doLayouts();
    savePicture(window, "nonsense");
    CHECK(pressKey(canvas, plat::Key_Up));
    CHECK(canvas->shape.points.size() >= 2 && canvas->selected < (int)canvas->shape.points.size());
}

// the smallest and the largest sizes, pictured
static void testSizes() {
    for (Point size : {Point(160, 80), Point(1600, 700)}) {
        ui::Window window;
        window.resizeWindow(size.x, size.y);
        LineShapeCanvas* canvas = window.add<LineShapeCanvas>();
        canvas->setGeometry(0, 0, size.x, size.y);
        canvas->shape = sanitizedLineShape(
            {{{0, 0, 0}, {0.1, 1, 0.7}, {0.3, -0.6, -0.4}, {0.55, 0.4, 0}, {0.8, -1, 0.3}, {1, 0, 0}}, false});
        canvas->setFocus();
        canvas->selected = 2;
        savePicture(window, "size-" + std::to_string(size.x) + "x" + std::to_string(size.y));
        CHECK(canvas->minimumSizeHint().x <= size.x);
    }
}

int main() {
    plat::initWithoutDisplay();
    ui::App::get().initHeadless();
    theme::setSkin();
    util::makeDirs(OUT);
    testEditing();
    testKeys();
    testSizes();
    TEST_MAIN_END();
}
