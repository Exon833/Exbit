// Small two-line LUFS readout used on every track row and the master row (loudness_display.py):
// short-term (S, last 3 s) on top, integrated (I, since Play was pressed) below; momentary
// (last 0.4 s) is in the tooltip.
#pragma once
#include <cmath>
#include <string>

#include "ui/toolkit/controls.h"

namespace loudness_display {
std::string fmtLufs(double value);  // "-23.4", "–" for -inf
std::string text(double shortTerm, double integrated);  // "S -23.4\nI     –"
std::string tip(double momentary);
// an integrated loudness against a target (LUFS): 0 within ±1 LU, 1 louder, -1 quieter (or nothing measured)
int againstTarget(double integrated, double target);
}  // namespace loudness_display

class LoudnessDisplay : public ui::Label {
public:
    LoudnessDisplay();
    void showValues(double momentary, double shortTerm, double integrated);
    // a row too low for both lines squeezes it, as Qt's layouts do (the font's blank margins go first)
    Point minimumSizeHint() const override { return Point(minimumSize().x, 0); }  // (as wide as it is set: lufs-width, true-peak-width)
    // (painted so that when squeezed, only the lines' blank margins go: each line keeps its digits)
    void paint(Painter& p) override;
    // the master's target (LUFS): a 3 px chip left of the I value, --meter-ok within ±1 LU, --meter-warn louder (NaN: none)
    double target = NAN;

private:
    double integrated_ = -INFINITY;
};

// The master's short-term loudness as a thin bar (−36…0 LUFS) under its meter: --meter-ok up to the target,
// --meter-warn past it, a 2 px --window-text marker at the target; on --meter-bg (height: the lufs-bar-height metric).
class LoudnessBar : public ui::Widget {
public:
    LoudnessBar();
    void showValue(double shortTerm, double target);  // repainted only when it moved a pixel
    void paint(Painter& p) override;
    int xOf(double lufs) const;  // where a loudness is along the bar
    double shortTerm = -INFINITY, target = -14;
};
