// The title bar's metronome toggle (ui/transport_bar.h): a box with a bar that turns CLOCKWISE on every beat by
// 360° ÷ the time signature's numerator (4/4: 90°, 3/4: 120°, 7/8: 360/7°), so a whole bar is a whole turn. Each turn
// is eased out (fast start, slow stop) and done before the next beat. It follows the beat actually playing (tempo and
// signature changes too, through the song's tempo map); stopped, the bar stays where it is. A click turns the
// metronome on or off (the bar dimmer when off); a right-click opens its sounds. The terminal (exbit --tui) shows it
// as a glyph that turns with it (glyph(): │ ╱ ─ ╲).
//
// Styled as MetronomeToggle (exbit-titlebar.css): its box (background-color, border-radius), ::bar (color, width: the
// bar's thickness, height: its length); :checked while the metronome is on.
#pragma once
#include <cmath>
#include <functional>
#include <string>

#include "model/timing.h"
#include "ui/toolkit/widget.h"

namespace metronome_turn {
constexpr double MAX_TURN_SECONDS = 0.25;  // a turn never takes longer, however slow the beat
constexpr double TURN_SHARE_OF_BEAT = 0.8;  // nor more than this share of a beat: done before the next one
// how far the bar turns on one beat, in degrees (a numerator below 1 counts as 1)
double degreesPerBeat(int beatsPerBar);
// the ease-out curve: 0 at 0, 1 from 1 on; fast at the start, slow at the end (cubic)
double easeOut(double t);
// how long one turn takes when beats are beatSeconds apart
double turnSeconds(double beatSeconds);
// the terminal's glyph for the bar at `degrees` (the nearest of │ ╱ ─ ╲)
std::string glyph(double degrees);
}  // namespace metronome_turn

// the bar's angle over time: each beat starts a turn from where it is to one step further
class MetronomeTurn {
public:
    void beat(double now, int beatsPerBar, double beatSeconds);
    double angle(double now) const;              // degrees clockwise from upright
    double target() const { return to_; }        // where the current turn ends
    bool turning(double now) const { return now < start_ + length_; }

private:
    double from_ = 0, to_ = 0, start_ = 0, length_ = 0;
};

class MetronomeToggle : public ui::Widget {
public:
    MetronomeToggle();
    MetronomeTurn turn;
    bool on = false;                                    // the metronome (the bar dimmer when off)
    std::function<void()> toggled;                      // clicked
    std::function<void(ui::MouseEvent&)> rightClicked;  // its sounds
    void setOn(bool state);
    // while playing (every frame): a new beat at `seconds` of the song starts a turn; now: the clock (App::now)
    void follow(double seconds, const Timing& timing, double now);
    void stopped();                                     // playback stopped: the next start waits for a beat's start
    void paint(Painter& p) override;
    bool mousePress(ui::MouseEvent& e) override;
    bool contextMenu(ui::MouseEvent& e) override;
    void styleStates(std::vector<std::string>& out) const override;

private:
    double lastBeatStart_ = NAN;  // the beat playing, in quarter notes since 0 s (NaN: none yet since the start)
};
