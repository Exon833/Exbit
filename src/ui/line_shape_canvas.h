// The editor of an LFO's Drawn shape (audio/synth/lfo_line_shape.h): one cycle, its points as handles joined by
// straight or bent segments (or one smooth curve). The mouse: drag a point (its x kept between its neighbours,
// the ends' x fixed at 0 and 1); double-click empty space: a point there; double-click a point: it goes (the ends
// stay); drag a segment's middle handle up or down: it bows that way; right-click a point: its menu (Remove,
// Curve straight).
//
// The keyboard (and exbit --tui, where the shape is drawn as text with the chosen point's numbers below):
// Left / Right the point, Up / Down its value by a 32nd (Shift: a 256th), Shift+Left / Right its x by a 64th,
// Insert a point after it, Delete it, C its curve (0, 0.5, -0.5 in turn), S smooth on / off.
//
// Styles (default.css): LineShapeCanvas (background-color, color: the line), ::grid (color: the centre line and
// quarters), ::point (color: the points), ::selected (color: the chosen point), ::curve-handle (color: the
// segments' middle handles).
#pragma once
#include <functional>

#include "audio/synth/lfo_line_shape.h"
#include "ui/toolkit/widget.h"

namespace ui {
class Menu;
}

class LineShapeCanvas : public ui::Widget {
public:
    LineShapeCanvas();
    subsynth::LineShape shape = subsynth::defaultLineShape();  // as shown (made safe at the next edit)
    int selected = 0;                                          // the keyboard's (and the last clicked) point
    // every edit made here (final: the mouse let go, or a whole edit: add, remove, curve, smooth; Up / Down and
    // Shift+Left / Right: not final, as keys repeat)
    std::function<void(const subsynth::LineShape&, bool final)> changed;

    Rect area() const;                           // where the shape is drawn
    PointF pointPosition(int point) const;       // where a point is drawn (clamped to the points)
    PointF curveHandlePosition(int segment) const;  // the middle of the segment from point segment to the next
    int pointNear(Point at) const;               // the point within reach of at (-1: none)
    int curveHandleNear(Point at) const;         // the segment whose middle handle is within reach (-1: none)
    void fillPointMenu(ui::Menu& menu, int point);  // the right-click menu of a point

    Point sizeHint() const override { return Point(640, 320); }
    Point minimumSizeHint() const override { return Point(160, 80); }
    void paint(Painter& p) override;
    bool mousePress(ui::MouseEvent& e) override;
    bool mouseMove(ui::MouseEvent& e) override;
    bool mouseRelease(ui::MouseEvent& e) override;
    bool mouseDoubleClick(ui::MouseEvent& e) override;
    bool contextMenu(ui::MouseEvent& e) override;
    bool keyPress(ui::KeyEvent& e) override;
    // (as text) the shape across the columns, -1…1 down the rows but the last; the points marked, the chosen one
    // reversed; the last row its number, x, y and curve
    bool textCells(int cols, int rows, std::vector<ui::TextCell>& cells) const override;

private:
    int draggedPoint_ = -1, bentSegment_ = -1;  // while the mouse is held: the point dragged, or the segment bent
    int bendStartY_ = 0;
    bool moved_ = false;  // the drag changed something (a click alone tells no one)
    double bendStartCurve_ = 0;
    void makeSafe();                           // the shape sanitized, the selection on one of its points
    double phaseAt(int x) const;               // the x (0…1) at a pixel column
    double valueAt(int y) const;               // the value (-1…1) at a pixel row
    void moveSelected(double x, double y);     // the chosen point to (x, y), x kept between its neighbours
    void insertPoint(double x, double y);      // a new point (chosen) where it belongs among the others
    void removePoint(int point);               // a point gone (not an end)
    void edited(bool final);                   // repainted and `changed` told
};
