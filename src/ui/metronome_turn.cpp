// The title bar's metronome toggle and its turning bar (metronome_turn.h).
#include "ui/metronome_turn.h"

#include <algorithm>

#include "core/util.h"
#include "ui/toolkit/style.h"

namespace metronome_turn {

// 360° shared out over a bar's beats
double degreesPerBeat(int beatsPerBar) { return 360.0 / std::max(1, beatsPerBar); }

// a cubic ease-out: 1 - (1 - t)³
double easeOut(double t) {
    t = std::clamp(t, 0.0, 1.0);
    return 1 - (1 - t) * (1 - t) * (1 - t);
}

// most of a beat, at most MAX_TURN_SECONDS
double turnSeconds(double beatSeconds) {
    return std::min(MAX_TURN_SECONDS, std::max(0.0, beatSeconds) * TURN_SHARE_OF_BEAT);
}

// the bar looks the same turned 180°: four glyphs 45° apart
std::string glyph(double degrees) {
    static const char* const glyphs[] = {"│", "╱", "─", "╲"};
    int step = (int)std::lround(std::fmod(std::fmod(degrees, 180.0) + 180.0, 180.0) / 45.0) % 4;
    return glyphs[step];
}

}  // namespace metronome_turn

// a turn begins at `now`: from the angle shown then to one step further
void MetronomeTurn::beat(double now, int beatsPerBar, double beatSeconds) {
    from_ = angle(now);
    to_ += metronome_turn::degreesPerBeat(beatsPerBar);
    start_ = now;
    length_ = metronome_turn::turnSeconds(beatSeconds);
}

// eased from `from_` to `to_` over the turn's length
double MetronomeTurn::angle(double now) const {
    if (length_ <= 0 || now >= start_ + length_) return to_;
    return from_ + (to_ - from_) * metronome_turn::easeOut((now - start_) / length_);
}

MetronomeToggle::MetronomeToggle() {
    setStyleType("MetronomeToggle");
    objectName = "metronome";
    setFocusPolicy(ui::FocusPolicy::None);
    setToolTip("Metronome on/off while playing (Ctrl+M); its bar turns on every beat. Right-click for its sounds");
}

// on or off: the bar bright or dim
void MetronomeToggle::setOn(bool state) {
    if (on == state) return;
    on = state;
    statesChanged();
    update();
}

// a beat's start in the song (in quarter notes since 0 s) that differs from the last one seen: a new turn
void MetronomeToggle::follow(double seconds, const Timing& timing, double now) {
    TempoMapPtr map = timing.map();
    double at = map->beatAt(seconds) + 1e-9;
    const Meter& meter = map->meterAtBeat(at);
    double unit = 4.0 / std::max(1, meter.beatUnit);  // (the signature's unit in quarters: an 8th in 7/8)
    double beats = (at - meter.beat) / unit;
    double beatStart = meter.beat + std::floor(beats) * unit;
    bool first = std::isnan(lastBeatStart_);
    if (beatStart != lastBeatStart_ && (!first || beats - std::floor(beats) < 0.1)) {  // (a start mid-beat: wait)
        turn.beat(now, meter.beatsPerBar, unit * map->beatSAt(seconds));
        util::debugf("metronome: beat at %.3f s, turning to %.1f°\n", seconds, turn.target());
    }
    lastBeatStart_ = beatStart;
    if (turn.turning(now) || first) update();
}

void MetronomeToggle::stopped() { lastBeatStart_ = NAN; }

// its box, and the bar turned about the box's middle
void MetronomeToggle::paint(Painter& p) {
    ui::style::box(p, rect(), computedStyle());
    const css::Style& bar = computedStyle("bar");
    Color color = ui::style::foreground(bar);
    if (!on) color.a = (uint8_t)(color.a * 0.35);  // (off: dimmer, whatever the skin)
    float thickness = (float)ui::style::px(bar, "width", 3), length = (float)ui::style::px(bar, "height", 10);
    double radians = turn.angle(ui::App::get().now()) * M_PI / 180.0;
    float dx = (float)std::sin(radians) * (length - thickness) / 2, dy = -(float)std::cos(radians) * (length - thickness) / 2;
    PointF centre(width() / 2.0f, height() / 2.0f);
    p.drawLine(PointF(centre.x - dx, centre.y - dy), PointF(centre.x + dx, centre.y + dy), color, thickness, LineCap::Round);
}

bool MetronomeToggle::mousePress(ui::MouseEvent& e) {
    if (e.button == plat::LeftButton && toggled) toggled();
    return true;
}

bool MetronomeToggle::contextMenu(ui::MouseEvent& e) {
    if (rightClicked) rightClicked(e);
    return true;
}

void MetronomeToggle::styleStates(std::vector<std::string>& out) const {
    ui::Widget::styleStates(out);
    if (on) out.push_back("checked");
}
