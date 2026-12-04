// The lanes' marks: a note's velocity in its fill (quiet notes sink toward the lane, loud ones are the note's colour,
// the outline stays visible), the automation curve's gradient fill (28 % under the curve, 4 % at the bottom) and the
// playhead (2 px wide, a faint shadow line on its right), as default.css gives them.
#include "check.h"
#include "gfx/image.h"
#include "gfx/painter.h"
#include "ui/colors.h"
#include "ui/midi_editor.h"
#include "ui/paint_helpers.h"
#include "ui/skin.h"
#include "ui/theme.h"

// a colour's alpha over the image's pixel at (x, y), the image cleared to transparent first
int alphaAt(const Image& img, int x, int y) { return img.colorAt(x, y).a; }

int main() {
    // velocity: 127 is the note's colour (3:1 on the lane at least), 1 nearly the lane's; the outline of a quiet note at 3:1 on the lane, in
    // every skin (some skins' MIDI clip colour is under 3:1 on their lane: the outline is made to reach it)
    skin::setBuiltinDir("data/skins");
    for (const char* name : {"Dark", "Light", "High contrast", "Midnight", "OLED"}) {
        skin::apply(skin::find(name));
        Color lane = theme::c("lane"), note = theme::c("clip_midi");
        Color loud = midi_editor::velocityFill(lane, note, 127), quiet = midi_editor::velocityFill(lane, note, 1);
        CHECK(contrastRatio(loud, lane) >= 3.0);  // (the note's colour, or lifted to 3:1 where it isn't)
        if (contrastRatio(note, lane) >= 3.0) CHECK(loud.r == note.r && loud.g == note.g && loud.b == note.b);
        CHECK(contrastRatio(quiet, lane) < contrastRatio(loud, lane));
        Color quietEdge = midi_editor::velocityEdge(lane, note, 1), loudEdge = midi_editor::velocityEdge(lane, note, 127);
        CHECK(contrastRatio(quietEdge, lane) >= 3.0);
        CHECK(contrastRatio(loudEdge, loud) > 1.3);  // (loud notes side by side stay apart)
        printf("%s: quiet note's edge %.2f:1 on the lane, note colour %.2f:1\n", name, contrastRatio(quietEdge, lane),
               contrastRatio(note, lane));
    }
    theme::setSkin();

    // the gradient under a flat curve at y = 10, down to y = 90: 28 % just under it, 4 % at the bottom
    {
        Image img(100, 100, Color(0, 0, 0, 0));
        Painter p(img);
        Color line(224, 168, 74);
        paint::fillUnder(p, {PointF(0, 10), PointF(100, 10)}, 10, 90, line.withAlpha(71), line.withAlpha(10));
        CHECK(std::abs(alphaAt(img, 50, 11) - 71) <= 4);
        CHECK(std::abs(alphaAt(img, 50, 89) - 10) <= 3);
        CHECK(alphaAt(img, 50, 5) == 0 && alphaAt(img, 50, 95) == 0);  // (above the curve, below the bottom: nothing)
        Image none(20, 20, Color(0, 0, 0, 0));
        Painter q(none);
        paint::fillUnder(q, {PointF(0, 5)}, 0, 20, line, line);  // (a single point: no area)
        CHECK(alphaAt(none, 10, 10) == 0);
    }

    // the playhead: 2 px, then its shadow's pixel column on its right
    {
        Image img(40, 40, Color(255, 255, 255));
        Painter p(img);
        paint::cursor(p, 10, Color(255, 0, 0), 39, 2, Color(0, 0, 0, 102));
        CHECK(img.colorAt(10, 20).r == 255 && img.colorAt(10, 20).g == 0);
        CHECK(img.colorAt(11, 20).r == 255 && img.colorAt(11, 20).g == 0);
        Color shadow = img.colorAt(12, 20);
        CHECK(shadow.r < 200 && shadow.r > 120);  // (white under #00000066)
        CHECK(img.colorAt(13, 20).r == 255);
    }

    printf("%d passed, %d failed\n", check::passes(), check::failures());
    if (!check::failures()) check::markPassed();
    return check::failures() ? 1 : 0;
}
