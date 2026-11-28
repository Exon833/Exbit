// The built-in synth's newer controls, heard through the whole voice (synth_voice.cpp): Osc 3, the wavetables and
// their frame, warps (phase warps, FM and RM), spectral morphs, where each sound goes (filter 1, 2, both, direct),
// filter 2 in parallel and in series and every filter model, unison of 16 stacked and blended, Env 3, LFO 2 and 3
// (their new shapes, phase, fade, one shot), the note's sources (velocity, key, random) and the macros, velocity
// tracking, and the effects after the voices (their tails heard, a live note's too).
#include <cmath>
#include <cstdio>
#include <functional>

#include "audio/fft.h"
#include "audio/synth/filter_unit.h"
#include "audio/synth/lfo.h"
#include "audio/synth/wavetable.h"
#include "audio/synth_patch.h"
#include "check.h"
#include "core/util.h"

using namespace subsynth;

namespace {
constexpr int SR = 48000;

struct Stats {
    bool finite = true;
    double peak = 0, rms = 0;
};
// a rendering's level: finite, peak, rms
Stats stats(const std::vector<float>& samples) {
    Stats st;
    double sum = 0;
    for (float v : samples) {
        if (!std::isfinite(v)) st.finite = false;
        st.peak = std::max(st.peak, (double)std::fabs(v));
        sum += (double)v * v;
    }
    st.rms = samples.empty() ? 0 : std::sqrt(sum / samples.size());
    return st;
}

// a note from start to end (seconds) at pitch and velocity
Note noteOf(double start, double end, double pitch, double velocity = 100) {
    Note n;
    n.start = start, n.end = end, n.pitch = pitch, n.velocity = velocity;
    return n;
}

// one note of a patch, stereo interleaved
std::vector<float> play(const Patch& p, double pitch = 48, double seconds = 0.5, double velocity = 100) {
    return render(p, {noteOf(0, seconds, pitch, velocity)}, SR, seconds)->samples;
}

// how far apart two renderings are (rms of the difference, over the shorter)
double difference(const std::vector<float>& a, const std::vector<float>& b) {
    size_t n = std::min(a.size(), b.size());
    double sum = 0;
    for (size_t i = 0; i < n; i++) sum += (double)(a[i] - b[i]) * (a[i] - b[i]);
    return n ? std::sqrt(sum / n) : 0;
}

// the share of a mono stretch's energy above `hz` (a Hann-windowed FFT of 8192 frames from `from`)
double energyAbove(const std::vector<float>& stereo, size_t from, double hz) {
    const int N = 8192;
    std::vector<fft::cd> buf((size_t)N);
    for (int i = 0; i < N; i++)
        buf[(size_t)i] = stereo[(from + (size_t)i) * 2] * (0.5 - 0.5 * std::cos(2 * M_PI * i / N));
    fft::Plan(N).forward(buf.data());
    double above = 0, all = 0;
    for (int k = 1; k < N / 2; k++) {
        double e = std::norm(buf[(size_t)k]);
        all += e;
        if (k * (double)SR / N > hz) above += e;
    }
    return all > 0 ? above / all : 0;
}

void testOscillators() {
    Patch base;
    std::vector<float> one = play(base);
    // Osc 3 joins in: louder; a wavetable, its frame swept, warped, morphed: each its own sound, all finite
    Patch three = base;
    three.v[O3_LEVEL] = 1, three.v[O3_OCT] = 1;
    CHECK(stats(play(three)).rms > stats(one).rms * 1.1);
    for (int t = 0; t < wavetable::TABLES; t++) {
        Patch p = base;
        p.v[O1_WAVE] = TABLE_WAVES + t;
        std::vector<float> start = play(p);
        p.v[O1_FRAME] = 1;
        std::vector<float> end = play(p);
        Stats a = stats(start), b = stats(end);
        CHECK(a.finite && b.finite && a.rms > 1e-3 && b.peak < 2);
        CHECK(difference(start, end) > 1e-3);  // (the frame moves the sound)
    }
    for (int w = 1; w < wavetable::PHASE_WARPS + 4; w++) {
        Patch p = base;
        p.v[O1_WARP] = w, p.v[O1_WARP_AMOUNT] = 0.6, p.v[O2_LEVEL] = 0.8, p.v[O2_WAVE] = SINE, p.v[O3_LEVEL] = 0.5;
        Stats st = stats(play(p));
        CHECK(st.finite && st.rms > 1e-3 && st.peak < 4);
        Patch q = p;
        q.v[O1_WARP] = 0;
        if (difference(play(p), play(q)) <= 1e-3) printf("warp %d changes nothing\n", w);
        CHECK(difference(play(p), play(q)) > 1e-3);
    }
    for (int m = 1; m < wavetable::MORPHS; m++) {
        Patch p = base;
        p.v[O1_MORPH] = m, p.v[O1_MORPH_AMOUNT] = 0.7;
        Stats st = stats(play(p));
        CHECK(st.finite && st.rms > 1e-4 && st.peak < 4);
        CHECK(difference(play(p), one) > 1e-4);
    }
    // a wavetable an octave from the top, its frame modulated fast: band-limited (almost nothing near Nyquist)
    Patch high = base;
    high.v[O1_WAVE] = TABLE_WAVES + wavetable::HARMONIC_SERIES, high.v[O1_FRAME] = 1, high.v[CUTOFF] = 20000;
    high.v[O1_WARP] = wavetable::WARP_SYNC, high.v[O1_WARP_AMOUNT] = 0.5;
    high.setMod(LFO, O1_FRAME, -0.5);
    std::vector<float> h = play(high, 100, 1.0);
    double folded = energyAbove(h, SR / 4, 0.47 * SR);
    printf("a warped wavetable at note 100: %.2e of its energy within 3%% of Nyquist\n", folded);
    CHECK(folded < 1e-3);
    // pan: one oscillator hard left
    Patch left = base;
    left.v[O1_PAN] = -1;
    std::vector<float> l = play(left);
    double sumL = 0, sumR = 0;
    for (size_t i = 0; i < l.size(); i += 2) sumL += std::fabs(l[i]), sumR += std::fabs(l[i + 1]);
    CHECK(sumL > 0.1 && sumR < sumL * 1e-3);
}

void testRouting() {
    // filter 1 closed: an oscillator sent past the filters (Direct) is still heard, one through filter 1 isn't
    Patch closed;
    closed.v[CUTOFF] = 20, closed.v[F_TYPE] = LOWPASS, closed.v[F_SLOPE] = 1;
    double muffled = stats(play(closed, 72)).rms;
    Patch direct = closed;
    direct.v[O1_DEST] = TO_DIRECT;
    CHECK(stats(play(direct, 72)).rms > muffled * 10);
    // filter 2: on, high-pass at 5 kHz; osc 1 to filter 2: brighter than through the closed filter 1
    Patch two = closed;
    two.v[F2_ON] = 1, two.v[F2_TYPE] = HIGHPASS, two.v[F2_CUTOFF] = 5000, two.v[O1_DEST] = TO_FILTER2;
    std::vector<float> parallel = play(two, 60);
    CHECK(stats(parallel).rms > muffled * 2);
    // in series (filter 1 into filter 2): the closed low-pass then the high-pass: almost nothing
    two.v[O1_DEST] = TO_FILTER1, two.v[F_ROUTING] = 1;
    CHECK(stats(play(two, 60)).rms < stats(parallel).rms * 0.2);
    // every model of both filters, every response, both slopes, resonant and driven: finite and heard
    for (int model = 0; model < FILTER_MODELS; model++)
        for (int response = 0; response < 4; response++) {
            Patch p;
            p.v[F_MODEL] = model, p.v[F_TYPE] = response, p.v[CUTOFF] = 1500, p.v[RESO] = 0.9, p.v[DRIVE] = 0.7;
            p.v[F_SLOPE] = response % 2, p.v[F_MORPH] = 0.5, p.v[NOISE] = 0.3;
            p.v[F2_ON] = 1, p.v[F2_MODEL] = (model + 3) % FILTER_MODELS, p.v[F2_TYPE] = response, p.v[O2_DEST] = TO_BOTH;
            p.v[O2_LEVEL] = 0.5;
            p.setMod(ENV2, CUTOFF, 0.8), p.setMod(LFO, F2_CUTOFF, 0.5), p.setMod(LFO, F_MORPH, 0.5);
            Stats st = stats(play(p, 40 + response * 12));
            if (!(st.finite && st.peak < 8 && st.rms > 1e-5))
                printf("filter model %s, response %d: finite %d peak %.2f rms %.2e\n", filterModelName(model), response,
                       st.finite, st.peak, st.rms);
            CHECK(st.finite && st.peak < 8 && st.rms > 1e-5);
        }
    // the filter's mix at 0: as if there were no filter
    Patch dry = closed;
    dry.v[F_MIX] = 0;
    Patch open;
    open.v[CUTOFF] = 20000;
    CHECK(stats(play(dry)).rms > stats(play(closed)).rms * 5);
}

void testUnison() {
    Patch p;
    p.v[UNISON] = MAX_UNISON, p.v[SPREAD] = 40;
    Stats wide = stats(play(p));
    CHECK(wide.finite && wide.peak < 2 && wide.rms > 1e-3);
    // width 0: both channels the same
    p.v[UNISON_WIDTH] = 0;
    std::vector<float> narrow = play(p);
    double side = 0;
    for (size_t i = 0; i < narrow.size(); i += 2) side += std::fabs(narrow[i] - narrow[i + 1]);
    CHECK(side < 1e-3);
    // stacked an octave: more energy an octave up; blend 0: the middle voices alone
    Patch stack;
    stack.v[UNISON] = 4, stack.v[O1_WAVE] = SINE, stack.v[CUTOFF] = 20000, stack.v[UNISON_STACK] = 1, stack.v[SPREAD] = 0;
    CHECK(energyAbove(play(stack, 48, 1.0), SR / 4, 200) > 0.2);  // (C3 130.8 Hz; its octave 261.6)
    Patch blend = p;
    blend.v[UNISON_BLEND] = 0;
    CHECK(difference(play(blend), play(p)) > 1e-3);
}

void testModulators() {
    Patch base;
    base.v[CUTOFF] = 300;
    std::vector<float> plain = play(base);
    // Env 3, LFO 2, LFO 3 (each new shape), the macros, velocity, key and random, each onto the cutoff
    for (int source : {ENV3, LFO2, LFO3, MACRO1_SOURCE, VELOCITY, KEY, RANDOM}) {
        Patch p = base;
        p.v[E3_S] = 1, p.v[MACRO1] = 1, p.v[LFO2_SHAPE] = LFO_SMOOTH_RANDOM, p.v[LFO3_SHAPE] = LFO_CHAOS;
        p.setMod(source, CUTOFF, 0.6);
        std::vector<float> moved = play(p, 60, 0.5, 120);
        if (difference(moved, plain) <= 1e-4) printf("%s moves nothing\n", sourceName(source));
        CHECK(stats(moved).finite && difference(moved, plain) > 1e-4);
    }
    // every LFO shape, phase, fade and one shot: finite
    for (int shape = 0; shape < LFO_SHAPES; shape++) {
        Patch p = base;
        p.v[LFO_SHAPE] = shape, p.v[LFO_PHASE] = 0.3, p.v[LFO_FADE] = 0.2, p.v[LFO_ONESHOT] = shape % 2, p.v[LFO_RATE] = 12;
        p.setMod(LFO, CUTOFF, 1);
        CHECK(stats(play(p)).finite);
    }
    // the envelope's delay: nothing heard during it
    Patch delayed = base;
    delayed.v[E1_DELAY] = 0.2;
    std::vector<float> d = play(delayed);
    double early = 0;
    for (size_t i = 0; i < (size_t)(0.19 * SR) * 2; i++) early = std::max(early, (double)std::fabs(d[i]));
    CHECK(early == 0 && stats(d).rms > 1e-4);
    // velocity tracking 0: a soft note as loud as a hard one
    Patch flat = base;
    flat.v[VELOCITY_TRACK] = 0;
    CHECK_NEAR(stats(play(flat, 48, 0.5, 20)).rms, stats(play(flat, 48, 0.5, 127)).rms, 1e-6);
    CHECK(stats(play(base, 48, 0.5, 20)).rms < stats(play(base, 48, 0.5, 127)).rms * 0.5);
}

void testEffects() {
    Patch dry;
    dry.v[E1_R] = 0.05;
    AudioPtr a = render(dry, {noteOf(0, 0.2, 60)}, SR, 0.3);
    Patch wet = dry;
    wet.v[FX_FIRST + fx::FX_REVERB_ON] = 1, wet.v[FX_FIRST + fx::FX_DELAY_ON] = 1;
    wet.v[FX_FIRST + fx::FX_DELAY_FEEDBACK] = 60;
    AudioPtr b = render(wet, {noteOf(0, 0.2, 60)}, SR, 0.3);
    // longer (the tail rung out), and still sounding well after the dry note is over
    CHECK(b->frames() > a->frames() + SR);
    double late = 0;
    for (size_t i = (size_t)(0.6 * SR) * 2; i < b->samples.size(); i++) late = std::max(late, (double)std::fabs(b->samples[i]));
    CHECK(late > 1e-4 && stats(b->samples).finite);
    // a live note: its echoes too
    std::vector<float> live = renderNote(wet, 60, 100, 0.2, SR);
    CHECK(live.size() > renderNote(dry, 60, 100, 0.2, SR).size() + SR);
    CHECK(fxTailS(wet, 0.5) > 1 && fxTailS(dry, 0.5) == 0);
    // every effect on at once: finite and bounded
    Patch all = dry;
    for (int i = 0; i < fx::FX_PARAMS; i++)
        if (fx::fxInfo(i).kind == ParamInfo::Toggle) all.v[FX_FIRST + i] = 1;
    Stats st = stats(render(all, {noteOf(0, 0.5, 48), noteOf(0, 0.5, 55)}, SR, 0.5)->samples);
    CHECK(st.finite && st.peak < 20);
}

void testFiles() {
    // every new control and source saved and loaded back; an old file (no new keys): the new controls' defaults
    Patch p;
    for (int i = 0; i < PARAMS; i++) p.v[i] = clampValue(i, info(i).lo + (info(i).hi - info(i).lo) * 0.37);
    for (int s = 0; s < SOURCES; s++) p.setMod(s, CUTOFF, 0.1 + 0.05 * s);
    Patch back = fromJson(Json::parse(toJson(p).dump(2)));
    CHECK(back == p);
    Patch old = fromJson(Json::parse(R"({"format":"exbit-synth","params":{"cutoff":800}})"));
    CHECK(old[CUTOFF] == 800 && old[O3_LEVEL] == 0 && old[F2_ON] == 0 && old[FX_FIRST + fx::FX_REVERB_ON] == 0);
    // every control has a name, a section, a key of its own and text for its value
    for (int i = 0; i < PARAMS; i++) {
        CHECK(info(i).key && info(i).name && info(i).section && !valueText(i, info(i).def).empty());
        for (int j = 0; j < i; j++)
            if (std::string(info(i).key) == info(j).key) {
                printf("key %s twice\n", info(i).key);
                CHECK(false);
            }
    }
    CHECK(paramOf("fx_reverb_mix") == FX_FIRST + fx::FX_REVERB_MIX && paramOf("osc3_frame") == O3_FRAME);
}

// every control at once, far from its default, every source on every target: 16 voices of 16 unison
void testWorstCase() {
    Patch p;
    for (int i = 0; i < PARAMS; i++) p.v[i] = clampValue(i, info(i).lo + (info(i).hi - info(i).lo) * 0.61);
    p.v[UNISON] = MAX_UNISON, p.v[O1_WAVE] = TABLE_WAVES + 1, p.v[O2_WARP] = wavetable::PHASE_WARPS;  // (FM ← Osc 1)
    p.v[OUTPUT] = 0, p.v[E1_DELAY] = 0, p.v[E1_HOLD] = 0.2;  // (heard within the notes: not delayed past them)
    int k = 0;
    for (int s = 0; s < SOURCES; s++)
        for (int t = 0; t < PARAMS; t++)
            if (info(t).mod) p.setMod(s, t, ((k++ % 7) - 3) / 3.0);
    std::vector<Note> notes;
    for (int i = 0; i < 16; i++) notes.push_back(noteOf(0.01 * i, 1.0, 36 + i * 3, 20 + i * 6));
    double t0 = util::wallClock();
    AudioPtr a = render(p, notes, SR, 1.0);
    double took = util::wallClock() - t0;
    Stats st = stats(a->samples);
    printf("every control at once: 16 notes x unison 16 x 3 oscillators, %zu routings, %.2f s for %.2f s of audio, peak "
           "%.2f\n", p.mods.size(), took, (double)a->frames() / SR, st.peak);
    CHECK(st.finite && st.peak > 1e-3 && st.peak < 200);
    CHECK(render(p, notes, SR, 1.0)->samples == a->samples);  // (the same every time)
}
}  // namespace

int main() {
    testOscillators();
    testRouting();
    testUnison();
    testModulators();
    testEffects();
    testFiles();
    testWorstCase();
    TEST_MAIN_END();
}
