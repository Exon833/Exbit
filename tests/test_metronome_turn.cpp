// The title bar's metronome toggle (ui/metronome_turn.h): its bar turns clockwise by 360° ÷ the numerator on every
// beat (4/4: 90°, 3/4: 120°, 7/8: 360/7°), eased out (fast start, slow stop) and done before the next beat; it follows
// the playing beat through tempo and signature changes, and stays put while stopped. A click turns the metronome on
// or off (a dimmer bar when off). The terminal's glyph turns with it (│ ╱ ─ ╲).
#include <cmath>

#include "check.h"
#include "model/timing.h"
#include "ui/metronome_turn.h"
#include "ui/toolkit/widget.h"

// a song's timing: bpm, num / den
static Timing songTiming(double bpm, int num, int den = 4) {
    Timing t;
    t.bpm = bpm;
    t.beatsPerBar = num;
    t.beatUnit = den;
    return t;
}

// the turn the toggle made for every beat of `seconds` of playback, sampled 1000 times a second
static void play(MetronomeToggle& m, const Timing& t, double from, double to) {
    for (double s = from; s < to; s += 0.001) m.follow(s, t, s);
}

int main() {
    ui::App::get().initHeadless();
    // the step per beat for several signatures
    CHECK_NEAR(metronome_turn::degreesPerBeat(4), 90, 1e-9);
    CHECK_NEAR(metronome_turn::degreesPerBeat(3), 120, 1e-9);
    CHECK_NEAR(metronome_turn::degreesPerBeat(7), 360.0 / 7, 1e-9);
    CHECK_NEAR(metronome_turn::degreesPerBeat(0), 360, 1e-9);  // (never a division by zero)
    // the easing: 0 → 0, 1 → 1, rising, fast at the start and slow at the end (an ease-out)
    CHECK_NEAR(metronome_turn::easeOut(0), 0, 1e-12);
    CHECK_NEAR(metronome_turn::easeOut(1), 1, 1e-12);
    CHECK_NEAR(metronome_turn::easeOut(2), 1, 1e-12);
    double last = 0;
    bool rising = true;
    for (int i = 1; i <= 100; i++) {
        double e = metronome_turn::easeOut(i / 100.0);
        rising = rising && e > last;
        last = e;
    }
    CHECK(rising);
    CHECK(metronome_turn::easeOut(0.25) > 0.5);                                   // most of it in the first quarter
    CHECK(metronome_turn::easeOut(1) - metronome_turn::easeOut(0.9) < 0.01);       // and barely moving at the end
    // one turn finishes before the next beat, at any tempo
    for (double beat : {0.1, 0.25, 0.5, 1.0, 3.0}) CHECK(metronome_turn::turnSeconds(beat) < beat);

    // a turn: from where it was to one step further, eased, finished before the next beat
    MetronomeTurn turn;
    turn.beat(10.0, 4, 0.5);
    CHECK_NEAR(turn.angle(10.0), 0, 1e-9);
    CHECK(turn.angle(10.05) > 2 * 0.2 * 90);  // (fast start: at a fifth of the turn, twice as far as an even pace)
    CHECK_NEAR(turn.angle(10.0 + metronome_turn::turnSeconds(0.5)), 90, 1e-9);
    CHECK_NEAR(turn.angle(10.49), 90, 1e-9);
    turn.beat(10.5, 3, 0.5);  // (another signature: 120° on from where it is)
    CHECK_NEAR(turn.angle(11.0), 210, 1e-9);

    // following playback: 4/4 at 120 BPM, a beat every 0.5 s; starting on beat 1 turns at once
    Timing t = songTiming(120, 4);
    MetronomeToggle m;
    play(m, t, 0, 1.999);  // (beats 1 to 4)
    printf("  4/4 after 4 beats: %.1f°\n", m.turn.target());
    CHECK_NEAR(m.turn.target(), 4 * 90, 1e-6);
    CHECK_NEAR(m.turn.angle(1.999), 360, 1e-6);  // (each turn done before the next beat)
    // stopped: it stays where it is, however long; a new start mid-beat waits for the next beat
    m.stopped();
    double held = m.turn.angle(5.0);
    CHECK_NEAR(held, 360, 1e-6);
    play(m, t, 2.2, 2.45);  // (in beat 5, not at its start: no turn)
    CHECK_NEAR(m.turn.target(), 360, 1e-6);
    play(m, t, 2.45, 2.51);  // (beat 6 begins)
    CHECK_NEAR(m.turn.target(), 450, 1e-6);

    // 3/4 and 7/8: a whole bar is one whole turn
    for (auto [num, den] : {std::pair{3, 4}, std::pair{7, 8}}) {
        Timing s = songTiming(120, num, den);
        MetronomeToggle k;
        double unitSeconds = 0.5 * 4.0 / den;
        play(k, s, 0, num * unitSeconds - 0.001);
        printf("  %d/%d after a bar: %.2f°\n", num, den, k.turn.target());
        CHECK_NEAR(k.turn.target(), 360, 1e-6);
    }
    // a signature and tempo change at bar 2 (3/4 at 60 BPM): its beats turn 120° and come a second apart
    Timing c = songTiming(120, 4);
    c.setChange(2, 60, 3);
    MetronomeToggle k;
    play(k, c, 0, 1.999);
    CHECK_NEAR(k.turn.target(), 360, 1e-6);
    play(k, c, 1.999, 2.5);  // (bar 2, beat 1 at 2 s)
    CHECK_NEAR(k.turn.target(), 480, 1e-6);
    play(k, c, 2.5, 2.999);  // (no beat yet: a second apart now)
    CHECK_NEAR(k.turn.target(), 480, 1e-6);
    play(k, c, 2.999, 3.01);
    CHECK_NEAR(k.turn.target(), 600, 1e-6);

    // the terminal's glyph: a quarter of a half turn each (the bar looks the same turned 180°)
    CHECK(metronome_turn::glyph(0) == "│" && metronome_turn::glyph(45) == "╱" && metronome_turn::glyph(90) == "─" &&
          metronome_turn::glyph(135) == "╲" && metronome_turn::glyph(180) == "│" && metronome_turn::glyph(400) == "╱");

    // a click toggles it; right-click asks for its sounds
    int toggles = 0, rights = 0;
    m.toggled = [&] { toggles++; };
    m.rightClicked = [&](ui::MouseEvent&) { rights++; };
    ui::MouseEvent press;
    press.button = plat::LeftButton;
    m.mousePress(press);
    press.button = plat::RightButton;
    m.contextMenu(press);
    CHECK(toggles == 1 && rights == 1);
    TEST_MAIN_END();
}
