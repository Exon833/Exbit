// The Parametric EQ (effects/parametric_eq.cpp: eight bands, each a bell, shelf, cut with its slope,
// notch or band-pass, on both sides, the middle, the sides, left or right) and its window (the bands'
// nodes dragged on the curve, the wheel for the width, a double-click adding a band, one band's
// controls shown at a time), and Space playing an impulse-response file (effects/space.cpp: loaded,
// saved with the project, a missing file falling back to the room), with its window's buttons.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <new>
#include <string>
#include <vector>

#include "check.h"
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#include "audio/sound_file.h"
#include "core/util.h"
#include "effects/builtin.h"
#include "effects/effects.h"
#include "gfx/image.h"
#include "ui/effect_window.h"

// --- counting allocations (process() must make none) ---
static std::atomic<long> allocations{0};
static thread_local bool counting = false;
void* operator new(size_t n) {
    if (counting) allocations++;
    void* p = std::malloc(n ? n : 1);
    if (!p) throw std::bad_alloc();
    return p;
}
void* operator new(size_t n, const std::nothrow_t&) noexcept {
    if (counting) allocations++;
    return std::malloc(n ? n : 1);
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { std::free(p); }

using namespace effects;

namespace {

const double SR = 48000;
const std::string SAMPLES = "build/ui-samples/effects";

struct Stereo {
    std::vector<float> l, r;
    explicit Stereo(size_t n = 0) : l(n, 0.0f), r(n, 0.0f) {}
    size_t size() const { return l.size(); }
};

// a sine, the right side `rightSign` times the left (-1: all side, no middle)
Stereo sine(double frequency, double amplitude, double seconds, double rightSign = 1) {
    Stereo s((size_t)(seconds * SR));
    for (size_t i = 0; i < s.size(); i++) {
        s.l[i] = (float)(amplitude * std::sin(2 * PI * frequency * i / SR));
        s.r[i] = (float)(rightSign * s.l[i]);
    }
    return s;
}

// the sound through the effect in blocks of 512; with countAllocations, process()'s allocations counted
Stereo run(plug::Plugin& effect, const Stereo& input, bool countAllocations = false) {
    Stereo output(input.size());
    counting = countAllocations;
    for (size_t at = 0; at < input.size(); at += 512) {
        int frames = (int)std::min<size_t>(512, input.size() - at);
        const float* in[2] = {input.l.data() + at, input.r.data() + at};
        float* out[2] = {output.l.data() + at, output.r.data() + at};
        effect.process(in, nullptr, out, frames);
    }
    counting = false;
    return output;
}

double rms(const std::vector<float>& x) {  // (of its second half: the filters settled)
    double sum = 0;
    for (size_t i = x.size() / 2; i < x.size(); i++) sum += (double)x[i] * x[i];
    return std::sqrt(sum / std::max<size_t>(1, x.size() - x.size() / 2));
}
double db(double gain) { return 20 * std::log10(std::max(gain, 1e-12)); }

// a parameter set in its own units
void set(Effect& effect, const std::string& key, double value) {
    int index = effect.key(key.c_str());
    effect.setParam((uint32_t)index, effect.params()[index].toNormal(value));
}

// the gain (dB) a sine of this frequency goes through the effect with, on the left side
double gainAt(Effect& effect, double frequency, double rightSign = 1) {
    effect.reset();
    Stereo in = sine(frequency, 0.25, 0.5, rightSign);
    Stereo out = run(effect, in);
    return db(rms(out.l) / rms(in.l));
}

std::shared_ptr<Effect> parametricEq() {
    std::string error;
    std::shared_ptr<Effect> eq(create("parametric_eq", error).release());
    CHECK(eq != nullptr && error.empty());
    return eq;
}

// --- the Parametric EQ's sound ---

void testParametricSound() {
    const Info* info = find("builtin:parametric_eq");
    CHECK(info && info->name == "Parametric EQ" && info->category == "EQ");
    auto eq = parametricEq();
    CHECK(eq->params().size() == 8 * 7 + 1);
    CHECK(eq->params()[0].group == "Band 1" && eq->params().back().group.empty());
    // every band off: the sound untouched, bit for bit
    Stereo noise = sine(333, 0.5, 0.2);
    for (size_t i = 0; i < noise.size(); i++) noise.r[i] = (float)std::sin(i * 0.37) * 0.3f;
    Stereo out = run(*eq, noise);
    CHECK(out.l == noise.l && out.r == noise.r);
    // a bell: +6 dB at 1 kHz, nothing at 100 Hz
    set(*eq, "b1_on", 1);
    set(*eq, "b1_type", 0);
    set(*eq, "b1_freq", 1000);
    set(*eq, "b1_gain", 6);
    set(*eq, "b1_q", 1);
    CHECK_NEAR(gainAt(*eq, 1000), 6, 0.2);
    CHECK_NEAR(gainAt(*eq, 100), 0, 0.3);
    // its curve agrees (y: dB / 24)
    for (const auto& point : eq->curve())
        if (std::fabs(point.x - eqX(1000)) < 0.003) CHECK_NEAR(point.y * 24, 6, 0.3);
    // low cut at 200 Hz: 12 dB an octave (about −24 dB two octaves down), then 48
    set(*eq, "b1_on", 0);
    set(*eq, "b2_on", 1);
    set(*eq, "b2_type", 3);
    set(*eq, "b2_freq", 200);
    set(*eq, "b2_slope", 0);
    double twelve = gainAt(*eq, 50);
    CHECK(twelve < -18 && twelve > -30);
    set(*eq, "b2_slope", 3);
    CHECK(gainAt(*eq, 50) < -80);
    CHECK_NEAR(gainAt(*eq, 3000), 0, 0.3);
    // high cut at 2 kHz, 24 dB an octave: two octaves up about −48 dB
    set(*eq, "b2_type", 4);
    set(*eq, "b2_freq", 2000);
    set(*eq, "b2_slope", 1);
    double highCut = gainAt(*eq, 8000);
    CHECK(highCut < -40 && highCut > -56);
    CHECK_NEAR(gainAt(*eq, 200), 0, 0.3);
    // a notch at 1 kHz, a band-pass at 1 kHz
    set(*eq, "b2_on", 0);
    set(*eq, "b3_on", 1);
    set(*eq, "b3_type", 5);
    set(*eq, "b3_freq", 1000);
    set(*eq, "b3_q", 2);
    CHECK(gainAt(*eq, 1000) < -30);
    CHECK_NEAR(gainAt(*eq, 100), 0, 0.5);
    set(*eq, "b3_type", 6);
    CHECK_NEAR(gainAt(*eq, 1000), 0, 0.3);
    CHECK(gainAt(*eq, 100) < -20);
    // shelves: +9 dB below and above
    set(*eq, "b3_type", 1);
    set(*eq, "b3_gain", 9);
    set(*eq, "b3_q", 0.707);
    CHECK_NEAR(gainAt(*eq, 50), 9, 0.4);
    CHECK_NEAR(gainAt(*eq, 15000), 0, 0.4);
    set(*eq, "b3_type", 2);
    CHECK_NEAR(gainAt(*eq, 15000), 9, 0.4);
    CHECK_NEAR(gainAt(*eq, 50), 0, 0.4);
    // on the sides only: a sound in the middle (left = right) untouched, a side one (left = −right) cut
    set(*eq, "b3_on", 0);
    set(*eq, "b4_on", 1);
    set(*eq, "b4_type", 0);
    set(*eq, "b4_freq", 1000);
    set(*eq, "b4_gain", -18);
    set(*eq, "b4_channel", 2);
    CHECK_NEAR(gainAt(*eq, 1000, 1), 0, 0.01);
    CHECK_NEAR(gainAt(*eq, 1000, -1), -18, 0.3);
    set(*eq, "b4_channel", 1);  // (the middle)
    CHECK_NEAR(gainAt(*eq, 1000, 1), -18, 0.3);
    CHECK_NEAR(gainAt(*eq, 1000, -1), 0, 0.01);
    set(*eq, "b4_channel", 4);  // (the right only: the left untouched)
    CHECK_NEAR(gainAt(*eq, 1000), 0, 0.01);
    // output
    set(*eq, "b4_on", 0);
    set(*eq, "output", -6);
    CHECK_NEAR(gainAt(*eq, 1000), -6, 0.01);
    // every band on, as steep as it goes: no allocation, and its state as any effect's
    for (int b = 1; b <= 8; b++) {
        std::string k = "b" + std::to_string(b) + "_";
        set(*eq, k + "on", 1);
        set(*eq, k + "type", b % 7);
        set(*eq, k + "slope", 3);
        set(*eq, k + "channel", b % 5);
    }
    allocations = 0;
    run(*eq, sine(440, 0.5, 0.2), true);
    CHECK(allocations == 0);
    auto copy = parametricEq();
    copy->setState(eq->componentState(), "");
    for (size_t i = 0; i < eq->params().size(); i++)  // (as Python's repr writes them: to about 1e-12)
        CHECK_NEAR(copy->value((int)i), eq->value((int)i), 1e-9 * std::max(1.0, std::fabs(eq->value((int)i))));
    // the old EQ is as it was
    CHECK(create("eq")->params().size() == 10);
}

// --- its nodes on the curve ---

void testParametricHandles() {
    auto eq = parametricEq();
    auto handles = eq->curveHandles();
    CHECK(handles.size() == 8);
    CHECK(std::none_of(handles.begin(), handles.end(), [](const CurveHandle& h) { return h.on; }));
    set(*eq, "b2_on", 1);
    set(*eq, "b2_freq", 1000);
    set(*eq, "b2_gain", 12);
    handles = eq->curveHandles();
    CHECK(handles[1].on && handles[1].label == "2");
    CHECK_NEAR(handles[1].x, eqX(1000), 1e-9);
    CHECK_NEAR(handles[1].y, 0.5, 1e-9);
    CHECK(handles[1].xParam == eq->key("b2_freq") && handles[1].yParam == eq->key("b2_gain") &&
          handles[1].widthParam == eq->key("b2_q") && handles[1].onParam == eq->key("b2_on"));
    // a cut has no gain: its node sits on 0 dB and moves only across
    set(*eq, "b2_type", 3);
    handles = eq->curveHandles();
    CHECK(handles[1].yParam == -1 && handles[1].y == 0);
}

void testParametricWindow() {
    ui::App::get().initHeadless();
    auto eq = parametricEq();
    set(*eq, "b1_on", 1);
    set(*eq, "b1_type", 3);
    set(*eq, "b1_freq", 60);
    set(*eq, "b2_on", 1);
    set(*eq, "b2_freq", 300);
    set(*eq, "b2_gain", -5);
    set(*eq, "b3_on", 1);
    set(*eq, "b3_freq", 2500);
    set(*eq, "b3_gain", 7);
    set(*eq, "b3_q", 2.5);
    set(*eq, "b4_on", 1);
    set(*eq, "b4_type", 2);
    set(*eq, "b4_freq", 9000);
    set(*eq, "b4_gain", 3);
    auto slot = std::make_shared<PluginSlot>();
    slot->path = "builtin:parametric_eq";
    slot->name = "Parametric EQ";
    slot->kind = "effect";
    slot->instance = eq;
    EffectWindow w(nullptr, slot, "Parametric EQ — Bass");
    CHECK(w.attach() && w.curveView && w.groupBox);
    CHECK(w.controls.size() == eq->params().size());
    CHECK(w.groupBox->count() == 8 && w.groupBox->currentIndex() == 0);
    ui::App::get().doLayouts();
    // one band's controls shown at a time (and those of no band always)
    auto shown = [&](const std::string& key) { return w.controls[(size_t)eq->key(key.c_str())].widget->isVisible(); };
    CHECK(shown("b1_freq") && !shown("b2_freq") && shown("output"));
    w.groupBox->setCurrentIndex(2);
    CHECK(!shown("b1_freq") && shown("b3_freq"));
    util::makeDirs(SAMPLES);
    CHECK(savePng(SAMPLES + "/parametric_eq-bands.png", w.snapshot()));
    // pressing band 2's node selects it (its controls shown); dragging moves its frequency and gain
    CurveView& cv = *w.curveView;
    PointF node = cv.handlePoint(eq->curveHandles()[1]);
    CHECK(cv.handleAt(Point((int)node.x, (int)node.y)) == 1);
    ui::MouseEvent press;
    press.pos = Point((int)std::lround(node.x), (int)std::lround(node.y));
    press.button = 1;
    CHECK(cv.mousePress(press));
    CHECK(w.groupBox->currentIndex() == 1 && cv.selected == 1);
    ui::MouseEvent move = press;
    move.pos = Point(press.pos.x + cv.width() / 10, press.pos.y - cv.height() / 8);
    cv.mouseMove(move);
    cv.mouseRelease(move);
    CHECK(eq->value("b2_freq") > 300 * 1.5 && eq->value("b2_gain") > -5 + 1);
    auto edited = eq->edited();
    CHECK(std::count(edited.begin(), edited.end(), (uint32_t)eq->key("b2_freq")) == 1 &&
          std::count(edited.begin(), edited.end(), (uint32_t)eq->key("b2_gain")) == 1);
    // the wheel over it: narrower
    double q = eq->value("b2_q");
    ui::WheelEvent wheel;
    wheel.pos = move.pos;
    wheel.dy = 1;
    CHECK(cv.wheel(wheel));
    CHECK(eq->value("b2_q") > q);
    // a double-click where there is no node: the first band that is off, there, on
    ui::MouseEvent twice;
    twice.pos = Point(cv.width() / 2, cv.height() / 4);
    twice.button = 1;
    CHECK(cv.mouseDoubleClick(twice));
    CHECK(eq->value("b5_on") == 1 && w.groupBox->currentIndex() == 4);
    CHECK_NEAR(eq->value("b5_gain"), 12, 0.5);
    CHECK(savePng(SAMPLES + "/parametric_eq-dragged.png", w.snapshot()));
    w.deleteOnClose = false;
    w.close();
}

// --- Space with an impulse-response file ---

// a stereo impulse response written as a WAV file at 44.1 kHz: a click left, a later one right
std::string writeImpulse(const std::string& name) {
    std::string dir = "build/test-tmp";
    util::makeDirs(dir);
    std::string path = dir + "/" + name;
    std::vector<float> frames(2 * 4410, 0.0f);
    frames[0] = 0.8f;             // (left, frame 0)
    frames[2 * 441 + 1] = 0.6f;   // (right, 10 ms)
    for (int i = 1000; i < 4410; i++) frames[2 * i] = frames[2 * i + 1] = 0.05f * std::exp(-i / 800.0f) * ((i % 7) - 3);
    std::string error;
    CHECK(writeWav(path, frames.data(), 4410, 2, 44100, SampleFormat::Float32, error));
    return path;
}

void testSpaceImpulse() {
    std::string path = writeImpulse("space-ir.wav");
    std::shared_ptr<Effect> space(create("space").release());
    set(*space, "predelay", 0);
    set(*space, "low_cut", 20);
    set(*space, "high_cut", 20000);
    CHECK(spaceSettle(*space));
    std::vector<float> room = spaceImpulse(*space, 0);
    std::string error;
    CHECK(loadSpaceImpulse(*space, path, error) && error.empty());
    CHECK(spaceImpulseFile(*space) == path);
    CHECK(spaceSettle(*space));
    std::vector<float> left = spaceImpulse(*space, 0), right = spaceImpulse(*space, 1);
    // resampled to 48 kHz (0.1 s: 4800 frames), the right's click 10 ms in
    CHECK(left.size() >= 4790 && left.size() <= 4810);
    CHECK(std::fabs(left[0]) > 0.1 && std::fabs(right[0]) < 1e-6);
    size_t loudest = 0;
    for (size_t i = 0; i < 2000; i++)
        if (std::fabs(right[i]) > std::fabs(right[loudest])) loudest = i;
    CHECK(loudest >= 478 && loudest <= 482);
    // saved with the project, and loaded back
    std::string state = space->componentState();
    CHECK(state.find("\"impulse\": ") != std::string::npos && state.find("space-ir.wav") != std::string::npos);
    std::shared_ptr<Effect> again(create("space").release());
    again->setState(state, "");
    CHECK(spaceImpulseFile(*again) == path);
    CHECK(spaceSettle(*again));
    CHECK(spaceImpulse(*again, 1) == right);
    // its sound: the click on the left comes through at once
    Stereo click(4800);
    click.l[0] = click.r[0] = 1.0f;
    set(*again, "mix", 100);
    Stereo heard = run(*again, click);
    CHECK(std::fabs(heard.l[0]) > 0.01);
    // a file that is gone: the room plays (as if none had been loaded), and the state keeps the path
    std::string gone = state;
    gone.replace(gone.find("space-ir.wav"), 12, "missing.wav");
    std::shared_ptr<Effect> lost(create("space").release());
    lost->setState(gone, "");
    CHECK(spaceImpulseFile(*lost).empty());
    CHECK(spaceSettle(*lost));
    CHECK(spaceImpulse(*lost, 0) == room);
    CHECK(lost->componentState().find("missing.wav") != std::string::npos);
    // a file that isn't sound: refused, the room kept
    std::string notSound = "build/test-tmp/not-sound.wav";
    if (FILE* f = fopen(notSound.c_str(), "w")) {
        fputs("hello", f);
        fclose(f);
    }
    CHECK(!loadSpaceImpulse(*lost, notSound, error) && !error.empty());
    // back to the room
    clearSpaceImpulse(*space);
    CHECK(spaceImpulseFile(*space).empty() && space->componentState().find("impulse") == std::string::npos);
    CHECK(spaceSettle(*space));
    CHECK(spaceImpulse(*space, 0) == room);
    // choosing another room drops the file too
    CHECK(loadSpaceImpulse(*space, path, error));
    set(*space, "room", 0);
    CHECK(spaceSettle(*space));
    CHECK(spaceImpulseFile(*space).empty());
    // an old project's state (no "impulse"): the room
    std::shared_ptr<Effect> old(create("space").release());
    old->setState("{\"room\": 2.0, \"predelay\": 0.0, \"low_cut\": 20.0}", "");
    CHECK(spaceImpulseFile(*old).empty());
}

void testSpaceWindow() {
    ui::App::get().initHeadless();
    std::string path = writeImpulse("space-ir-window.wav");
    std::shared_ptr<Effect> space(create("space").release());
    auto slot = std::make_shared<PluginSlot>();
    slot->path = "builtin:space";
    slot->name = "Space";
    slot->kind = "effect";
    slot->instance = space;
    EffectWindow w(nullptr, slot, "Space — Bass");
    CHECK(w.attach() && w.impulseButton && w.impulseLabel && w.impulseClearButton);
    CHECK(w.impulseLabel->text() == "Room (no file)" && !w.impulseClearButton->isEnabled());
    CHECK(w.loadImpulse(path));
    CHECK(w.impulseLabel->text() == "space-ir-window.wav" && w.impulseClearButton->isEnabled());
    util::makeDirs(SAMPLES);
    CHECK(savePng(SAMPLES + "/space-impulse.png", w.snapshot()));
    CHECK(!w.loadImpulse("build/test-tmp/nothing-here.wav"));  // (a message says why; the file kept)
    CHECK(spaceImpulseFile(*space) == path);
    w.impulseClearButton->click();
    CHECK(spaceImpulseFile(*space).empty() && w.impulseLabel->text() == "Room (no file)");
    w.deleteOnClose = false;
    w.close();
}

}  // namespace

int main() {
    testParametricSound();
    testParametricHandles();
    testParametricWindow();
    testSpaceImpulse();
    testSpaceWindow();
    TEST_MAIN_END();
}
