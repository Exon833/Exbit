#include "ui/timing_rows.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "config.h"
#include "core/util.h"
#include "ui/lane_panel_header.h"
#include "ui/lanes.h"
#include "ui/theme.h"
#include "ui/timeline.h"
#include "ui/toolkit/layout.h"
#include "ui/toolkit/dialogs.h"
#include "ui/toolkit/menu.h"
#include "ui/toolkit/style.h"

TimingLaneRow::TimingLaneRow(Kind kind_, Timeline& timeline, std::function<void()> hide)
    : kind(kind_), timeline_(timeline) {
    // THE MASTER SECTION's rows (lanes.h; Exbit-Style.svg): the automation icon, "Master - BPM" (or "Master - Signature"
    // ) and ✕, as an automation lane's row (lane_panel_header.h); the tempo's range is on its menu
    setStyleType("TimingLaneRow");
    bool tempo = kind == Kind::Tempo, signature = kind == Kind::Signature;
    const char* names[] = {"tempo", "signature", "volume", "pan"};
    addStyleClass(names[(int)kind]);
    name = add<ui::Label>(tempo ? "Master - BPM" : signature ? "Master - Signature"
                          : kind == Kind::Volume ? "Master - Volume" : "Master - Pan");
    name->addStyleClass("name");
    name->setElide(true);
    name->setToolTip(tempo ? "The tempo lane beside it: click it to add a tempo change, drag one, double-click to type "
                             "it. Right-click: its BPM range"
                     : signature ? "The time-signature lane beside it: click a bar to add one, drag a block's start along "
                                   "the bars, double-click to type it, right-click for its menu"
                                 : "The master's automation lane beside it, after the master effects and on top of the "
                                   "master fader: double-click it to add a point, drag one, right-click for its menu");
    close = ui::toolButton(this, "✕", [hide] { if (hide) hide(); },
                           signature ? "Hide the time-signature lane (View → Time signature lane)"
                                     : "Hide the master's automation lanes: BPM, Volume and Pan (the Master row's "
                                       "automation button shows them again)");
    close->addStyleClass("close");
    header::setIcon(close, "cross", "✕");
    header::Parts parts;
    parts.icon = header::typeIcon(this, "automation", signature ? "The time signatures" : "The master's automation");
    parts.name = name;
    parts.remove = close;
    if (tempo) {  // (kept as hidden boxes: the menu sets them, and their signals do the rest)
        auto spin = [this](const std::string& tip) {
            auto* b = add<ui::SpinBox>();
            b->setRange(config::MIN_BPM, config::MAX_BPM);
            b->setKeyboardTracking(false);  // (the range once typed: Return or leaving the box)
            b->setToolTip(tip);
            b->valueChanged.connect([this](double) { rangeTyped(); });
            b->hide();
            return b;
        };
        minBox = spin("The tempo at the lane's bottom (BPM). Typing one switches Auto off");
        maxBox = spin("The tempo at the lane's top (BPM). Typing one switches Auto off; it must be above Min");
        autoBox = add<ui::CheckBox>("Auto");
        autoBox->setToolTip("On: the range fits the tempo changes (rounded to tens). Off: Min to Max");
        autoBox->toggled.connect([this](bool on) {
            double lo, hi;
            timeline_.tempoRange(lo, hi);  // (Auto off: the range it fits now, fixed)
            if (on) timeline_.setTempoLaneRange(0, 0);
            else timeline_.setTempoLaneRange(lo, hi);
            refresh();
        });
        autoBox->hide();
    }
    header::place(this, parts);
    fit();
    refresh();
}

bool TimingLaneRow::contextMenu(ui::MouseEvent& e) {
    if (kind != Kind::Tempo) return false;
    ui::Menu menu;  // the tempo lane's BPM range: Auto, Minimum…, Maximum…
    menu.addCheckable("Auto range", autoBox->isChecked(), [this](bool on) { autoBox->setChecked(on); })->tooltip =
        autoBox->toolTip();
    for (ui::SpinBox* box : {minBox, maxBox}) {
        bool low = box == minBox;
        char text[48];
        std::snprintf(text, sizeof text, "%s… (%g BPM)", low ? "Minimum" : "Maximum", box->value());
        menu.addAction(text, [this, box, low] {
            char now[32];
            std::snprintf(now, sizeof now, "%g", box->value());
            std::string typed = now;
            if (ui::getText(window(), "Tempo lane", std::string(low ? "Lowest" : "Highest") + " tempo shown (BPM):", typed))
                box->setValue(std::atof(typed.c_str()));
        })->tooltip = box->toolTip();
    }
    menu.exec(e.globalPos, this);
    return true;
}

void TimingLaneRow::fit() {
    bool master = kind != Kind::Signature;  // (BPM, Volume and Pan: shown together, as tall as the tempo lane)
    bool shown = master ? lanes::tempoLaneShown() : lanes::signatureLaneShown();
    Point size(theme::metric("panel-width", config::PANEL_W), master ? lanes::tempoLaneHeight() : lanes::signatureLaneHeight());
    if (shown && (minimumSize() != size || maximumSize() != size)) setFixedSize(size.x, size.y);
    if (isVisible() != shown) setVisible(shown);
}

void TimingLaneRow::refresh() {
    if (kind != Kind::Tempo) return;
    const Timing& t = timeline_.project.timing;
    double lo, hi;
    timeline_.tempoRange(lo, hi);
    // (a box being typed in keeps what is typed)
    if (!minBox->hasFocus() && minBox->value() != lo) minBox->setValueSilently(lo);
    if (!maxBox->hasFocus() && maxBox->value() != hi) maxBox->setValueSilently(hi);
    if (autoBox->isChecked() == t.tempoLaneFixed()) autoBox->setCheckedSilently(!t.tempoLaneFixed());
}

void TimingLaneRow::rangeTyped() {
    double lo = minBox->value(), hi = maxBox->value();
    util::debugf("tempo lane row: %g…%g BPM typed\n", lo, hi);
    timeline_.setTempoLaneRange(lo, hi);  // (Max not above Min: Auto, with a word in the status bar)
    autoBox->setCheckedSilently(!timeline_.project.timing.tempoLaneFixed());
}

void TimingLaneRow::paint(Painter& p) { ui::style::box(p, rect(), computedStyle()); }
