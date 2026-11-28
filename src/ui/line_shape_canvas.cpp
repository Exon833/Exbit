// The editor of an LFO's Drawn shape (see line_shape_canvas.h).
#include "ui/line_shape_canvas.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "audio/synth/safe_number.h"
#include "ui/theme.h"
#include "ui/toolkit/menu.h"
#include "ui/toolkit/style.h"

using subsynth::LinePoint;
using subsynth::LineShape;

namespace {
constexpr int MARGIN = 8;                  // between the widget's edge and the shape's area
constexpr int REACH = 8;                   // how near (px) a point or handle must be to be grabbed
constexpr double ALMOST_ONE = 1 - 1e-12;   // (the phase of the cycle's very end: 1 itself wraps to its start)
constexpr double CURVE_STEPS[] = {0, 0.5, -0.5};  // C's curves, in turn

// where (x 0…1, y -1…1) is drawn in an area (non-finite: its middle)
PointF positionInArea(const Rect& a, double x, double y) {
    return PointF((float)(a.x + subsynth::finiteInRange(x, 0, 1, 0.5) * (a.w - 1)),
                  (float)(a.y + (1 - subsynth::finiteInRange(y, -1, 1, 0)) / 2 * (a.h - 1)));
}

// the squared distance between a pixel and a drawn position
float squaredDistance(Point a, PointF b) { return (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y); }
}  // namespace

// a focusable, growing canvas with the default triangle
LineShapeCanvas::LineShapeCanvas() {
    setStyleType("LineShapeCanvas");
    setFocusPolicy(ui::FocusPolicy::Strong);
    setSizePolicy(ui::SizePolicy::Expanding, ui::SizePolicy::Expanding);
}

// the widget less its margin
Rect LineShapeCanvas::area() const {
    return Rect(MARGIN, MARGIN, std::max(2, width() - 2 * MARGIN), std::max(2, height() - 2 * MARGIN));
}

// a point's position (the index clamped; no points: the middle)
PointF LineShapeCanvas::pointPosition(int point) const {
    if (shape.points.empty()) return positionInArea(area(), 0.5, 0);
    const LinePoint& p = shape.points[(size_t)std::clamp(point, 0, (int)shape.points.size() - 1)];
    return positionInArea(area(), p.x, p.y);
}

// the middle of a segment, on its (bent) line
PointF LineShapeCanvas::curveHandlePosition(int segment) const {
    if (shape.points.size() < 2) return pointPosition(0);
    const size_t from = (size_t)std::clamp(segment, 0, (int)shape.points.size() - 2);
    const double middle = (shape.points[from].x + shape.points[from + 1].x) / 2;
    LineShape straightOrBent = shape;
    straightOrBent.smooth = false;
    return positionInArea(area(), middle, subsynth::lineShapeValue(straightOrBent, std::min(middle, ALMOST_ONE)));
}

// the nearest point within reach
int LineShapeCanvas::pointNear(Point at) const {
    int nearest = -1;
    float nearestDistance = REACH * REACH;
    for (int i = 0; i < (int)shape.points.size(); i++) {
        float distance = squaredDistance(at, pointPosition(i));
        if (distance <= nearestDistance) nearest = i, nearestDistance = distance;
    }
    return nearest;
}

// the nearest segment middle within reach (none when smooth: its curves are not used then)
int LineShapeCanvas::curveHandleNear(Point at) const {
    if (shape.smooth) return -1;
    int nearest = -1;
    float nearestDistance = REACH * REACH;
    for (int i = 0; i + 1 < (int)shape.points.size(); i++) {
        if (!(shape.points[(size_t)i + 1].x > shape.points[(size_t)i].x)) continue;  // (a jump: no segment to bend)
        float distance = squaredDistance(at, curveHandlePosition(i));
        if (distance <= nearestDistance) nearest = i, nearestDistance = distance;
    }
    return nearest;
}

// the phase at a pixel column
double LineShapeCanvas::phaseAt(int x) const {
    const Rect a = area();
    return std::clamp((double)(x - a.x) / (a.w - 1), 0.0, 1.0);
}

// the value at a pixel row
double LineShapeCanvas::valueAt(int y) const {
    const Rect a = area();
    return std::clamp(1.0 - 2.0 * (y - a.y) / (a.h - 1), -1.0, 1.0);
}

// the shape made playable and the selection kept on it
void LineShapeCanvas::makeSafe() {
    shape = subsynth::sanitizedLineShape(shape);
    selected = std::clamp(selected, 0, (int)shape.points.size() - 1);
}

// the chosen point moved: the ends keep their x, the others stay between their neighbours
void LineShapeCanvas::moveSelected(double x, double y) {
    const int last = (int)shape.points.size() - 1;
    LinePoint& point = shape.points[(size_t)selected];
    const double lowest = selected == last ? 1 : selected == 0 ? 0 : shape.points[(size_t)selected - 1].x;
    const double highest = selected == 0 ? 0 : selected == last ? 1 : shape.points[(size_t)selected + 1].x;
    point.x = std::clamp(x, lowest, highest);
    point.y = std::clamp(y, -1.0, 1.0);
}

// a straight point inserted by its x, between the ends, and chosen (none past MAX_LINE_POINTS)
void LineShapeCanvas::insertPoint(double x, double y) {
    const int count = (int)shape.points.size();
    if (count >= subsynth::MAX_LINE_POINTS) return;
    const auto after = std::upper_bound(shape.points.begin(), shape.points.end(), x,
                                        [](double at, const LinePoint& p) { return at < p.x; });
    const int index = std::clamp((int)(after - shape.points.begin()), 1, count - 1);
    shape.points.insert(shape.points.begin() + index, LinePoint{std::clamp(x, 0.0, 1.0), std::clamp(y, -1.0, 1.0), 0});
    selected = index;
}

// a point between the ends removed, the one before it chosen
void LineShapeCanvas::removePoint(int point) {
    if (point <= 0 || point >= (int)shape.points.size() - 1) return;
    shape.points.erase(shape.points.begin() + point);
    selected = point - 1;
}

// repainted, and whoever listens told
void LineShapeCanvas::edited(bool final) {
    update();
    if (changed) changed(shape, final);
}

// the grid, the line, the segments' middle handles and the points (hollow; the chosen one filled and larger)
void LineShapeCanvas::paint(Painter& p) {
    const css::Style& st = computedStyle();
    const Rect a = area();
    p.fillRect(rect(), ui::style::color(st, "background-color", theme::c("base")));
    const Color grid = ui::style::color(computedStyle("grid"), "color", theme::c("grid"));
    const float middleY = positionInArea(a, 0, 0).y;
    p.drawLine(PointF(a.x, middleY), PointF(a.right(), middleY), grid);
    for (int quarter = 1; quarter < 4; quarter++) {
        float x = positionInArea(a, quarter / 4.0, 0).x;
        p.drawLine(PointF(x, a.y), PointF(x, a.bottom()), grid);
    }
    p.strokeRect(RectF(a), grid);
    const LineShape safe = subsynth::sanitizedLineShape(shape);  // (whatever was put in: drawn safely)
    std::vector<PointF> line;
    line.reserve((size_t)a.w);
    for (int column = 0; column < a.w; column++) {
        double phase = std::min((double)column / (a.w - 1), ALMOST_ONE);
        line.push_back(positionInArea(a, phase, subsynth::lineShapeValue(safe, phase)));
    }
    p.drawPolyline(line, ui::style::color(st, "color", theme::c("accent")), 2);
    const Color background = ui::style::color(st, "background-color", theme::c("base"));
    if (!safe.smooth) {
        const Color handle = ui::style::color(computedStyle("curve-handle"), "color", theme::c("window_text"));
        for (size_t i = 0; i + 1 < safe.points.size(); i++) {
            if (!(safe.points[i + 1].x > safe.points[i].x)) continue;
            double middle = (safe.points[i].x + safe.points[i + 1].x) / 2;
            PointF at = positionInArea(a, middle, subsynth::lineShapeValue(safe, std::min(middle, ALMOST_ONE)));
            p.fillRect(RectF(at.x - 2.5f, at.y - 2.5f, 5, 5), background);
            p.strokeRect(RectF(at.x - 2.5f, at.y - 2.5f, 5, 5), handle, 1.5f);
        }
    }
    const Color pointColor = ui::style::color(computedStyle("point"), "color", theme::c("window_text"));
    const Color selectedColor = ui::style::color(computedStyle("selected"), "color", theme::c("selected_note"));
    const int chosen = std::clamp(selected, 0, (int)safe.points.size() - 1);
    for (int i = 0; i < (int)safe.points.size(); i++) {
        PointF at = positionInArea(a, safe.points[(size_t)i].x, safe.points[(size_t)i].y);
        if (i == chosen) continue;
        p.fillEllipse(RectF(at.x - 4.5f, at.y - 4.5f, 9, 9), background);
        p.strokeEllipse(RectF(at.x - 4.5f, at.y - 4.5f, 9, 9), pointColor, 2);
    }
    PointF at = positionInArea(a, safe.points[(size_t)chosen].x, safe.points[(size_t)chosen].y);
    p.fillEllipse(RectF(at.x - 6, at.y - 6, 12, 12), selectedColor);
    if (hasFocus()) p.strokeEllipse(RectF(at.x - 8.5f, at.y - 8.5f, 17, 17), selectedColor, 1.5f);  // (keys go here)
}

// left: a point grabbed (to drag) or a segment's middle (to bend); right: the point under it chosen for its menu
bool LineShapeCanvas::mousePress(ui::MouseEvent& e) {
    if (e.button != plat::LeftButton && e.button != plat::RightButton) return false;
    setFocus();
    makeSafe();
    const int point = pointNear(e.pos);
    if (point >= 0) selected = point;
    if (e.button == plat::LeftButton) {
        draggedPoint_ = point;
        bentSegment_ = point < 0 ? curveHandleNear(e.pos) : -1;
        if (bentSegment_ >= 0) bendStartY_ = e.pos.y, bendStartCurve_ = shape.points[(size_t)bentSegment_].curve;
        moved_ = false;
    }
    update();
    return true;
}

// the grabbed point follows the mouse, or the grabbed segment bows the way it is dragged (up: up)
bool LineShapeCanvas::mouseMove(ui::MouseEvent& e) {
    if (draggedPoint_ >= 0 && draggedPoint_ < (int)shape.points.size()) {
        selected = draggedPoint_;
        moveSelected(phaseAt(e.pos.x), valueAt(e.pos.y));
    } else if (bentSegment_ >= 0 && bentSegment_ + 1 < (int)shape.points.size()) {
        const LinePoint& end = shape.points[(size_t)bentSegment_ + 1];
        const double falling = end.y < shape.points[(size_t)bentSegment_].y ? -1 : 1;  // (eased in bows a fall up)
        const double dragged = (double)(bendStartY_ - e.pos.y) / std::max(1, area().h / 2);
        shape.points[(size_t)bentSegment_].curve = std::clamp(bendStartCurve_ + falling * dragged, -1.0, 1.0);
    } else {
        return true;
    }
    moved_ = true;
    edited(false);
    return true;
}

// a drag ended: told as final when it changed something
bool LineShapeCanvas::mouseRelease(ui::MouseEvent& e) {
    const bool wasDragging = draggedPoint_ >= 0 || bentSegment_ >= 0;
    draggedPoint_ = bentSegment_ = -1;
    if (wasDragging && moved_) edited(true);
    moved_ = false;
    return true;
}

// on a point between the ends: it goes; on empty space: a point there
bool LineShapeCanvas::mouseDoubleClick(ui::MouseEvent& e) {
    if (e.button != plat::LeftButton) return false;
    setFocus();
    makeSafe();
    draggedPoint_ = bentSegment_ = -1;
    const int point = pointNear(e.pos);
    const int countBefore = (int)shape.points.size();
    if (point >= 0) removePoint(point);
    else insertPoint(phaseAt(e.pos.x), valueAt(e.pos.y));
    if ((int)shape.points.size() != countBefore) edited(true);
    return true;
}

// a point's menu (Remove, Curve straight)
bool LineShapeCanvas::contextMenu(ui::MouseEvent& e) {
    const int point = pointNear(e.pos);
    if (point < 0) return false;
    ui::Menu menu;
    fillPointMenu(menu, point);
    menu.exec(e.globalPos, this);
    return true;
}

// Remove (not for the ends) and Curve straight (not for the last point: no segment after it)
void LineShapeCanvas::fillPointMenu(ui::Menu& menu, int point) {
    makeSafe();
    point = std::clamp(point, 0, (int)shape.points.size() - 1);
    selected = point;
    const int last = (int)shape.points.size() - 1;
    menu.addAction("Remove", [this, point] {
        removePoint(point);
        edited(true);
    })->setEnabled(point > 0 && point < last);
    menu.addAction("Curve straight", [this, point] {
        makeSafe();
        if (point < (int)shape.points.size()) shape.points[(size_t)point].curve = 0;
        edited(true);
    })->setEnabled(point < last);
}

// the keys (see line_shape_canvas.h); others (and any with Ctrl or Alt) go on to the window
bool LineShapeCanvas::keyPress(ui::KeyEvent& e) {
    if (e.ctrl() || e.alt()) return false;
    makeSafe();
    const int last = (int)shape.points.size() - 1;
    LinePoint& point = shape.points[(size_t)selected];
    switch (e.key) {
    case plat::Key_Left:
    case plat::Key_Right: {
        const int direction = e.key == plat::Key_Right ? 1 : -1;
        if (!e.shift()) {
            selected = std::clamp(selected + direction, 0, last);
            update();
            return true;
        }
        moveSelected(point.x + direction / 64.0, point.y);
        edited(false);
        return true;
    }
    case plat::Key_Up:
    case plat::Key_Down:
        moveSelected(point.x, point.y + (e.shift() ? 1.0 / 256 : 1.0 / 32) * (e.key == plat::Key_Up ? 1 : -1));
        edited(false);
        return true;
    case plat::Key_Insert: {
        const int next = std::max(1, selected < last ? selected + 1 : last);
        const double x = (shape.points[(size_t)next - 1].x + shape.points[(size_t)next].x) / 2;
        insertPoint(x, subsynth::lineShapeValue(shape, std::min(x, ALMOST_ONE)));
        break;
    }
    case plat::Key_Delete: removePoint(selected); break;
    case 'C': point.curve = point.curve < -0.25 ? CURVE_STEPS[0] : point.curve < 0.25 ? CURVE_STEPS[1] : CURVE_STEPS[2]; break;
    case 'S': shape.smooth = !shape.smooth; break;
    default: return false;
    }
    edited(true);
    return true;
}

// the shape as text: the centre line, the curve, the points (the chosen one reversed), its numbers on the last row
bool LineShapeCanvas::textCells(int cols, int rows, std::vector<ui::TextCell>& cells) const {
    cells.assign((size_t)std::max(0, cols) * (size_t)std::max(0, rows), ui::TextCell());
    if (cols < 1 || rows < 1) return true;
    const LineShape safe = subsynth::sanitizedLineShape(shape);
    const int plotRows = rows > 2 ? rows - 1 : rows;  // (the last row for the numbers, when there is room)
    auto rowOf = [&](double v) { return std::clamp((int)std::lround((1 - v) / 2 * (plotRows - 1)), 0, plotRows - 1); };
    auto columnOf = [&](double x) { return std::clamp((int)std::lround(x * (cols - 1)), 0, cols - 1); };
    auto cell = [&](int row, int col) -> ui::TextCell& { return cells[(size_t)(row * cols + col)]; };
    for (int col = 0; col < cols; col++) cell(rowOf(0), col) = ui::TextCell{U'─', 4, 9, 0};  // ─ (blue: dim)
    for (int col = 0; col < cols; col++) {
        double phase = cols > 1 ? std::min((double)col / (cols - 1), ALMOST_ONE) : 0;
        cell(rowOf(subsynth::lineShapeValue(safe, phase)), col) = ui::TextCell{U'●', 2, 9, 0};  // ● (as WaveCanvas plots)
    }
    const int chosen = std::clamp(selected, 0, (int)safe.points.size() - 1);
    for (int i = 0; i < (int)safe.points.size(); i++)  // ● (the chosen one reversed: tui::Reverse)
        cell(rowOf(safe.points[(size_t)i].y), columnOf(safe.points[(size_t)i].x)) =
            ui::TextCell{U'●', 3, 9, (uint8_t)(i == chosen ? 2 : 0)};
    if (plotRows == rows) return true;
    const LinePoint& p = safe.points[(size_t)chosen];
    char numbers[160];
    snprintf(numbers, sizeof numbers, "Point %d/%d  x %.3f  y %+.3f  curve %+.2f%s", chosen + 1,
             (int)safe.points.size(), p.x, p.y, p.curve, safe.smooth ? "  smooth" : "");
    for (int col = 0; col < cols && numbers[col]; col++) cell(rows - 1, col) = ui::TextCell{(char32_t)numbers[col], 9, 9, 0};
    return true;
}
