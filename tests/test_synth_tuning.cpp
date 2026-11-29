// The built-in synth's tuning (audio/synth/tuning.h): a Scala scale (.scl: cents or ratios, comments, the period
// its last pitch) and keyboard map (.kbm: which key plays which degree, the reference key and frequency, keys that
// play nothing) turn each key into a pitch; equal temperament without one. Heard the same offline and live, saved
// with the patch, a damaged file refused with a reason.
#include <cmath>
#include <cstdio>

#include "audio/fft.h"
#include "audio/synth/live_synth.h"
#include "audio/synth/tuning.h"
#include "audio/synth_patch.h"
#include "check.h"
#include "model/model.h"

using namespace subsynth;

namespace {
constexpr int SR = 48000;

const char* EQUAL_12 =
    "! equal.scl\n!\n12 equal divisions of the octave\n 12\n!\n100.0\n200.\n300.0\n400.0\n500.0\n600.0\n700.0\n"
    "800.0\n900.0\n1000.0\n1100.0\n2/1\n";
const char* EDO_19 = "19 equal\n19\n63.158\n126.316\n189.474\n252.632\n315.789\n378.947\n442.105\n505.263\n568.421\n"
                     "631.579\n694.737\n757.895\n821.053\n884.211\n947.368\n1010.526\n1073.684\n1136.842\n1200.0\n";
const char* JUST_5 = "five, just\n 5\n9/8 major second\n 5/4   E\\\n3/2\n7/4\n 5 \n";  // (5 is 5/1: a period of 5/1)

// the strongest frequency (Hz) in a mono stretch of an interleaved rendering (a Hann-windowed FFT)
double peakHz(const std::vector<float>& stereo, size_t from, int n = 16384) {
    std::vector<fft::cd> x((size_t)n);
    for (int i = 0; i < n; i++) x[(size_t)i] = stereo[(from + (size_t)i) * 2] * (0.5 - 0.5 * std::cos(2 * M_PI * i / n));
    fft::Plan(n).forward(x.data());
    int best = 1;
    for (int k = 1; k < n / 2; k++)
        if (std::norm(x[(size_t)k]) > std::norm(x[(size_t)best])) best = k;
    // (the peak between bins: a parabola through the three around it)
    double a = std::abs(x[(size_t)best - 1]), b = std::abs(x[(size_t)best]), c = std::abs(x[(size_t)best + 1]);
    return (best + 0.5 * (a - c) / (a - 2 * b + c)) * SR / n;
}

double hzOf(double pitch) { return 440.0 * std::pow(2.0, (pitch - 69) / 12); }

Tuning scale(const char* text) {
    Tuning t;
    std::string error;
    CHECK(readScale(text, t, error));
    if (!error.empty()) printf("unexpected: %s\n", error.c_str());
    return t;
}

void testScale() {
    Tuning equal = scale(EQUAL_12);
    CHECK(equal.description == "12 equal divisions of the octave");
    CHECK(equal.cents.size() == 12 && std::fabs(equal.cents.back() - 1200) < 1e-9);
    double worst = 0;
    for (int key = 0; key < 128; key++) worst = std::max(worst, std::fabs(tunedPitch(equal, key) - key));
    printf("12 equal from a file: every key within %.3g semitones of its own\n", worst);
    CHECK(worst < 1e-9);
    Tuning none;  // (no scale: equal temperament)
    CHECK(std::fabs(tunedPitch(none, 61) - 61) < 1e-9);

    Tuning just = scale(JUST_5);
    CHECK(just.cents.size() == 5);
    CHECK(std::fabs(just.cents[0] - 1200 * std::log2(9.0 / 8)) < 1e-9);  // (a ratio, text after it ignored)
    CHECK(std::fabs(just.cents[4] - 1200 * std::log2(5.0)) < 1e-9);      // (a whole number: a ratio over 1)
    CHECK(std::fabs(tunedPitch(just, 60) - 60) < 1e-9);                  // (key 60: 1/1 at middle C)
    CHECK(std::fabs(tunedPitch(just, 62) - (60 + 12 * std::log2(5.0 / 4))) < 1e-9);
    CHECK(std::fabs(tunedPitch(just, 65) - (60 + 12 * std::log2(5.0))) < 1e-9);       // (a period on)
    CHECK(std::fabs(tunedPitch(just, 59) - (60 + 12 * std::log2(7.0 / 4 / 5))) < 1e-9);  // (a period below)

    Tuning minus = scale("down\n2\n-5.0\n1200.0\n");  // (cents below 1/1 are allowed)
    CHECK(std::fabs(tunedPitch(minus, 61) - 59.95) < 1e-9);

    // damaged files: refused, with a reason, the tuning left as it was
    for (const char* bad : {"neg\n2\n-3/2\n2/1\n", "short\n3\n100.0\n200.0\n", "word\n1\nhello\n", "zero\n1\n0/5\n",
                            "flat\n1\n0.0\n", "count\nmany\n100.0\n", "", "none\n0\n", "over\n1\n3/0\n"}) {
        Tuning t = equal;
        std::string error;
        bool read = readScale(bad, t, error);
        printf("refused: %s\n", error.c_str());
        CHECK(!read && !error.empty());
        CHECK(t.cents == equal.cents);
    }
}

void testKeyboardMap() {
    // A 440 on key 69, middle C the first degree, the black keys playing nothing (a 7-note scale on the white keys)
    Tuning t = scale("white keys, just\n7\n9/8\n5/4\n4/3\n3/2\n5/3\n15/8\n2/1\n");
    std::string error;
    const char* map = "! white.kbm\n12\n0\n127\n60\n69\n440.0\n7\n! the mapping\n0\nx\n1\nx\n2\n3\nx\n4\nx\n5\nx\n6\n";
    CHECK(readKeyboardMap(map, t, error));
    if (!error.empty()) printf("unexpected: %s\n", error.c_str());
    CHECK(std::fabs(tunedPitch(t, 69) - 69) < 1e-9);                                        // (the reference)
    CHECK(std::fabs(tunedPitch(t, 60) - (69 - 12 * std::log2(5.0 / 3))) < 1e-9);            // (1/1, a 5/3 below A)
    CHECK(std::fabs(tunedPitch(t, 64) - (tunedPitch(t, 60) + 12 * std::log2(5.0 / 4))) < 1e-9);
    CHECK(std::fabs(tunedPitch(t, 72) - (tunedPitch(t, 60) + 12)) < 1e-9);                 // (an octave of keys on)
    CHECK(std::fabs(tunedPitch(t, 59) - (tunedPitch(t, 60) - 12 * std::log2(16.0 / 15))) < 1e-9);
    CHECK(std::isnan(tunedPitch(t, 61)) && std::isnan(tunedPitch(t, 49)));                  // (black keys: none)

    // map size 0: linear, only the reference moved (A 432)
    Tuning equal = scale(EQUAL_12);
    CHECK(readKeyboardMap("0\n0\n127\n60\n69\n432.0\n0\n", equal, error));
    CHECK(std::fabs(hzOf(tunedPitch(equal, 69)) - 432) < 1e-6);
    CHECK(std::fabs(tunedPitch(equal, 70) - tunedPitch(equal, 69) - 1) < 1e-9);
    // a map without a scale: over equal temperament
    Tuning bare;
    CHECK(readKeyboardMap("0\n0\n127\n60\n69\n432.0\n0\n", bare, error));
    CHECK(std::fabs(hzOf(tunedPitch(bare, 81)) - 864) < 1e-6);

    for (const char* bad : {"12\n0\n127\n60\n69\n", "12\n0\n127\n60\n61\n440.0\n0\n0\nx\n",  // (short; its reference silent)
                            "1\n0\n127\n60\n60\n-5\n0\n0\n", "1\n0\n127\n60\n60\n440\n0\nq\n",  // (a negative Hz; not a degree)
                            "-3\n0\n127\n60\n60\n440\n0\n"}) {
        Tuning u = scale(EQUAL_12);
        bool read = readKeyboardMap(bad, u, error);
        printf("refused: %s\n", error.c_str());
        CHECK(!read && !error.empty());
        CHECK(u.mapSize == 0 && u.referenceKey == 60);
    }
}

// a patch of one sine through an open filter, with `tuning`
Patch sinePatch(const char* tuning) {
    Patch p;
    p.v[O1_WAVE] = SINE, p.v[CUTOFF] = 20000, p.v[E1_R] = 0.05;
    if (tuning) p.tuning = std::make_shared<const Tuning>(scale(tuning));
    return p;
}

std::vector<Note> oneNote(double pitch) {
    std::vector<Note> notes(1);
    notes[0].start = 0, notes[0].end = 0.5, notes[0].pitch = pitch, notes[0].velocity = 100;
    return notes;
}

void testHeard() {
    // offline: a 19-EDO key plays the pitch the scale gives it, sample for sample; a period up, an octave up
    Patch tuned = sinePatch(EDO_19), plain = sinePatch(nullptr);
    AudioPtr a = render(tuned, oneNote(61), SR, 0.5), b = render(plain, oneNote(60 + 12 * 63.158 / 1200), SR, 0.5);
    double worst = 0;
    for (size_t i = 0; i < a->samples.size() && i < b->samples.size(); i++)
        worst = std::max(worst, (double)std::fabs(a->samples[i] - b->samples[i]));
    printf("19-EDO key 61 vs the pitch 60.632: largest difference %.3g\n", worst);
    CHECK(a->samples.size() == b->samples.size() && worst < 1e-6);
    AudioPtr up = render(tuned, oneNote(79), SR, 0.5);
    double hz = peakHz(up->samples, 2000);
    printf("19-EDO key 79 (a period up): %.2f Hz (an octave above middle C: %.2f)\n", hz, 2 * hzOf(60));
    CHECK(std::fabs(hz - 2 * hzOf(60)) < 1.0);

    // live: the same as offline
    PatchPtr shared = std::make_shared<const Patch>(tuned);
    LiveSynth synth;
    synth.prepare(SR, 512);
    std::vector<float> l(a->frames(), 0.0f), r(a->frames(), 0.0f);
    for (size_t at = 0; at < (size_t)a->frames(); at += 512) {
        std::vector<NoteEvent> events;
        if (at == 0) events.push_back({NoteEvent::On, 0, 61});
        if (at <= 24000 && 24000 < at + 512) events.push_back({NoteEvent::Off, (int)(24000 - at), 61});
        int n = (int)std::min<size_t>(512, (size_t)a->frames() - at);
        synth.render(shared, events.data(), (int)events.size(), l.data() + at, r.data() + at, n, 0.5, 2);
    }
    worst = 0;
    for (size_t i = 0; i < l.size(); i++) worst = std::max(worst, (double)std::fabs(l[i] - a->samples[2 * i]));
    printf("19-EDO key 61 live vs offline: largest difference %.3g\n", worst);
    CHECK(worst < 1e-6);

    // a key the map leaves out plays nothing, offline and live; the others still play
    Patch white = sinePatch(EQUAL_12);
    Tuning mapped = *white.tuning;
    std::string error;
    CHECK(readKeyboardMap("12\n0\n127\n60\n60\n261.625565\n12\n0\nx\n2\n", mapped, error));
    white.tuning = std::make_shared<const Tuning>(mapped);
    auto peak = [](const std::vector<float>& s) {
        double m = 0;
        for (float v : s) m = std::max(m, (double)std::fabs(v));
        return m;
    };
    CHECK(peak(render(white, oneNote(61), SR, 0.5)->samples) == 0);
    CHECK(peak(render(white, oneNote(62), SR, 0.5)->samples) > 0.05);
    LiveSynth silent;
    silent.prepare(SR, 512);
    std::vector<float> sl(4096, 0.0f), sr(4096, 0.0f);
    NoteEvent on{NoteEvent::On, 0, 61}, off{NoteEvent::Off, 100, 61};
    NoteEvent both[2] = {on, off};
    PatchPtr whiteShared = std::make_shared<const Patch>(white);
    silent.render(whiteShared, both, 2, sl.data(), sr.data(), 4096, 0.5, 2);
    CHECK(peak(sl) == 0 && !silent.sounding());
}

void testSaved() {
    Patch p = sinePatch(JUST_5);
    Tuning t = *p.tuning;
    std::string error;
    CHECK(readKeyboardMap("0\n0\n127\n57\n69\n440.0\n0\n", t, error));
    t.name = "five";
    p.tuning = std::make_shared<const Tuning>(t);
    Patch back = fromJson(Json::parse(toJson(p).dump()));
    CHECK(back.tuning && back == p);
    CHECK(back.tuning->name == "five" && back.tuning->middle == 57);
    CHECK(std::fabs(tunedPitch(*back.tuning, 64) - tunedPitch(*p.tuning, 64)) < 1e-12);
    Patch untuned = p;
    untuned.tuning = nullptr;
    CHECK(untuned != p);
    CHECK(!fromJson(Json::parse(toJson(untuned).dump())).tuning);
    // a damaged tuning in a file: equal temperament, the rest of the patch kept
    Json j = toJson(p);
    Json damaged = j["tuning"];
    damaged.set("scale", Json(std::string("broken\n3\n")));
    j.set("tuning", damaged);
    Patch read = fromJson(j);
    CHECK(!read.tuning && read[O1_WAVE] == SINE);
}
}  // namespace

int main() {
    testScale();
    testKeyboardMap();
    testHeard();
    testSaved();
    TEST_MAIN_END();
}
