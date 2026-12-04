// The marks on an effect's curve and the master's loudness against its target: the EQ's band nodes (each its own
// colour, 3:1 on the view), the area under the EQ's curve, the compressor's dot for the signal now and its gain
// reduction shaded between the curve and the 1:1 line; the LUFS chip by the integrated value and the short-term
// bar with its target marker. Pictures on the dark, light and high-contrast skins: build/ui-samples/effects/marks-*.
#include <cmath>
#include <memory>
#include <string>

#include "check.h"
#include "core/util.h"
#include "effects/builtin.h"
#include "effects/effects.h"
#include "gfx/image.h"
#include "plugins/library.h"
#include "ui/colors.h"
#include "ui/effect_window.h"
#include "ui/loudness_display.h"
#include "ui/skin.h"
#include "ui/theme.h"
#include "ui/toolkit/widget.h"

using namespace effects;

namespace {

const std::string SAMPLES = "build/ui-samples/effects";

// a parameter set in its own units
void set(Effect& fx, const std::string& key, double value) {
    int i = fx.key(key.c_str());
    fx.setParam((uint32_t)i, fx.params()[i].toNormal(value));
}

// a sine (amplitude `amp`) through the effect for `seconds`
void runSine(Effect& fx, double amp, double seconds) {
    const int n = 512;
    std::vector<float> l(n), r(n), ol(n), orr(n);
    long frame = 0;
    for (int b = 0; b < (int)(seconds * 48000 / n); b++) {
        for (int i = 0; i < n; i++, frame++) l[i] = r[i] = (float)(amp * std::sin(2 * M_PI * 200 * frame / 48000.0));
        const float* in[2] = {l.data(), r.data()};
        float* out[2] = {ol.data(), orr.data()};
        fx.process(in, nullptr, out, n);
    }
}

// the effect's window, on its own slot
std::unique_ptr<EffectWindow> windowOn(std::shared_ptr<Effect> fx) {
    auto slot = std::make_shared<PluginSlot>();
    slot->path = "builtin:" + fx->id();
    slot->name = fx->name();
    slot->kind = "effect";
    slot->instance = fx;
    auto w = std::make_unique<EffectWindow>(nullptr, slot, fx->name() + " — Bass");
    w->attach();
    return w;
}

// where a curve point is drawn in the window's picture (as CurveView::paint places it)
Point placeOf(const CurveView& v, double x, double y) {
    Point o = v.mapToWindow(Point(0, 0));
    return Point(o.x + (int)std::lround(x * (v.width() - 1)), o.y + (int)std::lround((1 - (y + 1) / 2) * (v.height() - 1)));
}

// the EQ's and the compressor's marks, as the effects give them
void testMarks() {
    auto eq = create("eq");
    CHECK(eq->curveMarks().size() == 3);  // (both cuts off: the shelves and the mid)
    set(*eq, "low_cut", 60);
    set(*eq, "mid_freq", 800);
    set(*eq, "mid_gain", 6);
    auto marks = eq->curveMarks();
    CHECK(marks.size() == 4);
    bool mid = false;
    for (auto& m : marks)
        if (m.band == 2) {
            mid = true;
            CHECK_NEAR(m.x, eqX(800), 1e-6);
            CHECK_NEAR(m.y, 6.0 / 24, 1e-6);
            CHECK(m.label.find("800") != std::string::npos);
        }
    CHECK(mid);
    CHECK(eq->curveReference().empty());

    auto comp = create("compressor");
    CHECK(comp->curveMarks().empty());  // (nothing heard yet: no dot)
    runSine(*comp, 0.5, 0.5);           // (-6 dB peaks)
    marks = comp->curveMarks();
    CHECK(marks.size() == 1 && marks[0].band == -1);
    if (!marks.empty()) {
        CHECK_NEAR(marks[0].x, (-6.0 + 60) / 60, 0.03);
        CHECK(marks[0].y < marks[0].x * 2 - 1);  // (compressed: under the 1:1 line)
        CHECK(marks[0].label.find("dB") != std::string::npos);
    }
    auto curve = comp->curve(), ref = comp->curveReference();
    CHECK(ref.size() == curve.size());
    bool under = true;
    for (size_t i = 0; i < std::min(ref.size(), curve.size()); i++) under = under && curve[i].y <= ref[i].y + 1e-9;
    CHECK(under);
    CHECK_NEAR(ref.front().y, curve.front().y, 1e-9);  // (-60 dB: nothing compressed)
}

// the windows on three skins: the nodes in their colours, the dot, the shading; pictures to look at
void testWindows() {
    skin::setBuiltinDir("data/skins");
    for (const char* name : {"Dark", "Light", "High contrast"}) {
        CHECK(skin::apply(skin::find(name)).empty());
        std::shared_ptr<Effect> eq(create("eq").release());
        set(*eq, "low_cut", 60);
        set(*eq, "mid_freq", 800);
        set(*eq, "mid_gain", 6);
        set(*eq, "high_gain", -4);
        auto w = windowOn(eq);
        Image img = w->snapshot();
        CurveView* v = w->curveView;
        CHECK(v != nullptr);
        if (!v) continue;
        Color back = ui::style::color(v->computedStyle(), "background-color", theme::c("base"));
        for (auto& m : eq->curveMarks()) {
            Point c = placeOf(*v, m.x, m.y);
            Color node = img.colorAt(c.x, c.y);
            util::debugf("curve marks: %s band %d at %d,%d: %02x%02x%02x on %02x%02x%02x (%.2f:1)", name, m.band, c.x, c.y,
                         node.r, node.g, node.b, back.r, back.g, back.b, colors::contrast(node, back));
            CHECK(colors::contrast(node, back) >= 3.0 - 1e-6);
        }
        // the area under the curve filled: a pixel just under the mid's peak differs from the empty view's
        Point under = placeOf(*v, eqX(800), 6.0 / 24 - 0.2);
        CHECK(colors::contrast(img.colorAt(under.x, under.y), back) > 1.02);
        util::makeDirs(SAMPLES);
        CHECK(savePng(SAMPLES + "/marks-eq-" + skin::safeName(name) + ".png", img));

        std::shared_ptr<Effect> comp(create("compressor").release());
        runSine(*comp, 0.5, 0.5);
        auto cw = windowOn(comp);
        Image ci = cw->snapshot();
        CurveView* cv = cw->curveView;
        CHECK(cv != nullptr);
        if (!cv) continue;
        auto marks = comp->curveMarks();
        if (!marks.empty()) {
            Point d = placeOf(*cv, marks[0].x, marks[0].y);
            CHECK(colors::contrast(ci.colorAt(d.x, d.y), back) >= 3.0 - 1e-6);
            // shaded between the curve and the 1:1 line, where it compresses (0 dB in: halfway between them)
            Point s = placeOf(*cv, 1.0, (comp->curve().back().y + comp->curveReference().back().y) / 2);
            Color shade = ci.colorAt(s.x - 3, s.y);
            CHECK(colors::contrast(shade, back) > 1.02);
        }
        std::vector<std::string> rows;
        int cur = -1;
        CHECK(cv->listRows(rows, cur) && rows.size() == 1);  // (exbit --tui: the signal now as text)
        CHECK(savePng(SAMPLES + "/marks-compressor-" + skin::safeName(name) + ".png", ci));
    }
}

// the loudness against its target: the chip's verdict and the bar's colours
void testLoudness() {
    using loudness_display::againstTarget;
    CHECK(againstTarget(-14.5, -14) == 0 && againstTarget(-13.0, -14) == 0);
    CHECK(againstTarget(-12.0, -14) == 1);
    CHECK(againstTarget(-20.0, -14) == -1 && againstTarget(-INFINITY, -14) == -1 && againstTarget(NAN, -14) == -1);
    for (const char* name : {"Dark", "Light", "High contrast"}) {
        skin::apply(skin::find(name));
        ui::Window win(plat::WindowOptions{});
        win.resizeWindow(200, 40);
        auto* bar = win.add<LoudnessBar>();
        bar->setGeometry(Rect(0, 0, 200, 6));
        auto* display = win.add<LoudnessDisplay>();
        display->setGeometry(Rect(0, 8, 62, 30));
        display->target = -14;
        win.showWindow();
        bar->showValue(-10, -14);
        display->showValues(-10, -10, -12);
        win.invalidate(win.outerRect());
        win.flush();
        const Image& fb = win.framebuffer();
        int mark = bar->xOf(-14);
        Color ok = fb.colorAt(mark - 6, 3), over = fb.colorAt(bar->xOf(-11), 3), marker = fb.colorAt(mark, 3);
        Color back = theme::c("meter_bg");
        CHECK(colors::contrast(ok, back) >= 3.0 - 1e-6 && colors::contrast(over, back) >= 3.0 - 1e-6);
        CHECK(ok.r != over.r || ok.g != over.g || ok.b != over.b);  // (over the target: another colour)
        CHECK(colors::contrast(marker, ok) >= 1.5 || colors::contrast(marker, over) >= 1.5);
        Image z(fb.width() * 3, fb.height() * 3);
        for (int y = 0; y < z.height(); y++)
            for (int x = 0; x < z.width(); x++) z.row(y)[x] = fb.pixel(x / 3, y / 3);
        CHECK(savePng(SAMPLES + "/marks-lufs-" + skin::safeName(name) + ".png", z));
        win.hideWindow();
    }
}

}  // namespace

int main() {
    ui::App::get().initHeadless();
    testMarks();
    testWindows();
    testLoudness();
    TEST_MAIN_END();
}
