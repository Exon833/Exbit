// Shifter (effects/shifter.cpp: frequency shift, ring modulation), Time FX's Beat Repeat-style
// automatic stutters (interval, offset, chance, repeat length: effects/timefx.cpp) and Saturation's
// curves (effects/distortion.cpp): what each does, that old projects load and sound as before, and
// that process() never allocates.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <new>
#include <random>
#include <string>
#include <vector>

#include "check.h"
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#include "effects/effects.h"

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
const size_t BEAT = 24000, BAR = 4 * BEAT, SLICE = BEAT / 4;  // (120 BPM, 4/4, Time FX's default 1/16 slice)

struct Stereo {
    std::vector<float> l, r;
    explicit Stereo(size_t n = 0) : l(n, 0.0f), r(n, 0.0f) {}
    size_t size() const { return l.size(); }
};

// a sine on both sides
Stereo sine(double frequency, double amplitude, double seconds) {
    Stereo s((size_t)(seconds * SR));
    for (size_t i = 0; i < s.size(); i++) s.l[i] = s.r[i] = (float)(amplitude * std::sin(2 * PI * frequency * i / SR));
    return s;
}

// white noise, each side its own
Stereo noise(double seconds, double amplitude, unsigned seed) {
    std::mt19937 random(seed);
    std::uniform_real_distribution<float> uniform(-1.0f, 1.0f);
    Stereo s((size_t)(seconds * SR));
    for (size_t i = 0; i < s.size(); i++) {
        s.l[i] = (float)(amplitude * uniform(random));
        s.r[i] = (float)(amplitude * uniform(random));
    }
    return s;
}

// the sound through the effect in blocks; with countAllocations, the allocations process() made are counted
Stereo run(plug::Plugin& effect, const Stereo& input, int blockSize = 512, bool countAllocations = false) {
    Stereo output(input.size());
    counting = countAllocations;
    for (size_t at = 0; at < input.size(); at += blockSize) {
        int frames = (int)std::min<size_t>(blockSize, input.size() - at);
        const float* in[2] = {input.l.data() + at, input.r.data() + at};
        float* out[2] = {output.l.data() + at, output.r.data() + at};
        effect.process(in, nullptr, out, frames);
    }
    counting = false;
    return output;
}

// a parameter set in its own units
void set(Effect& effect, const std::string& key, double value) {
    int index = effect.key(key.c_str());
    effect.setParam((uint32_t)index, effect.params()[index].toNormal(value));
}

// the amplitude of one frequency in x[from, to) (a single DFT bin, as Goertzel)
double amplitudeAt(const std::vector<float>& x, size_t from, size_t to, double frequency) {
    double real = 0, imaginary = 0;
    for (size_t i = from; i < to; i++) {
        real += x[i] * std::cos(2 * PI * frequency * i / SR);
        imaginary -= x[i] * std::sin(2 * PI * frequency * i / SR);
    }
    return 2 * std::hypot(real, imaginary) / (double)(to - from);
}

double decibels(double ratio) { return 20 * std::log10(std::max(ratio, 1e-12)); }

double maxDifference(const Stereo& a, const Stereo& b, size_t from = 0, size_t to = (size_t)-1) {
    double largest = 0;
    for (size_t i = from; i < std::min({a.size(), b.size(), to}); i++)
        largest = std::max({largest, (double)std::fabs(a.l[i] - b.l[i]), (double)std::fabs(a.r[i] - b.r[i])});
    return largest;
}

// every sample finite and within ±bound
bool bounded(const Stereo& s, double bound) {
    for (size_t i = 0; i < s.size(); i++)
        if (!std::isfinite(s.l[i]) || !std::isfinite(s.r[i]) || std::fabs(s.l[i]) > bound || std::fabs(s.r[i]) > bound)
            return false;
    return true;
}

// --- Shifter ---

// the frequency shift (single sideband), its stereo spread, ring modulation, feedback, mix, state, no allocation
void testShifter() {
    auto shifter = create("shifter");
    CHECK(shifter->name() == "Shifter" && shifter->latency() == 0 && !shifter->hasSidechain());
    Stereo input = sine(1000, 0.5, 2.0);
    const size_t FROM = 48000, TO = 96000;  // (the second second: the filters settled)

    // +100 Hz: 1 kHz comes out at 1100 Hz, the image at 900 Hz and the original 1 kHz suppressed
    set(*shifter, "freq", 100);
    Stereo up = run(*shifter, input);
    double wanted = amplitudeAt(up.l, FROM, TO, 1100), image = amplitudeAt(up.l, FROM, TO, 900);
    fprintf(stderr, "  shifter +100 Hz: 1100 Hz %.4f, image 900 Hz %.6f (%.1f dB down), 1000 Hz %.6f\n", wanted, image,
            decibels(wanted / image), amplitudeAt(up.l, FROM, TO, 1000));
    CHECK_NEAR(wanted, 0.5, 0.02);
    CHECK(decibels(wanted / image) > 30);
    CHECK(decibels(wanted / amplitudeAt(up.l, FROM, TO, 1000)) > 30);

    // −100 Hz: down to 900 Hz
    auto down = create("shifter");
    set(*down, "freq", -100);
    Stereo lower = run(*down, input);
    CHECK(decibels(amplitudeAt(lower.l, FROM, TO, 900) / amplitudeAt(lower.l, FROM, TO, 1100)) > 30);

    // a spread of 200 Hz around +100 Hz: the left side shifted by 0 Hz, the right by +200 Hz
    auto spread = create("shifter");
    set(*spread, "freq", 100);
    set(*spread, "spread", 200);
    Stereo wide = run(*spread, input);
    CHECK(amplitudeAt(wide.l, FROM, TO, 1000) > 0.45 && amplitudeAt(wide.r, FROM, TO, 1200) > 0.45);
    CHECK(amplitudeAt(wide.r, FROM, TO, 1000) < 0.02);

    // ring modulation by 300 Hz: the sum and the difference, half each, no 1 kHz
    auto ring = create("shifter");
    set(*ring, "mode", 1);
    set(*ring, "freq", 300);
    Stereo ringed = run(*ring, input);
    CHECK_NEAR(amplitudeAt(ringed.l, FROM, TO, 1300), 0.25, 0.01);
    CHECK_NEAR(amplitudeAt(ringed.l, FROM, TO, 700), 0.25, 0.01);
    CHECK(amplitudeAt(ringed.l, FROM, TO, 1000) < 0.005);

    // mix 0: the input untouched
    auto dry = create("shifter");
    set(*dry, "freq", 500);
    set(*dry, "mix", 0);
    CHECK(maxDifference(run(*dry, input), input) == 0);

    // the most feedback and drive, either mode: stays bounded
    for (int mode = 0; mode < 2; mode++) {
        auto loud = create("shifter");
        set(*loud, "mode", mode);
        set(*loud, "freq", 37);
        set(*loud, "feedback", 90);
        set(*loud, "delay", 1);
        set(*loud, "drive", 24);
        CHECK(bounded(run(*loud, noise(3.0, 1.0, 7)), 12));
        run(*loud, Stereo((size_t)(5 * SR)));  // (the feedback dies away: it goes to sleep)
        CHECK(loud->asleep());
    }

    // feedback 50 %: each pass shifted again, at half the level (1100, 1200, 1300 Hz…)
    auto spiral = create("shifter");
    set(*spiral, "freq", 100);
    set(*spiral, "feedback", 50);
    Stereo spun = run(*spiral, input);
    CHECK_NEAR(amplitudeAt(spun.l, FROM, TO, 1100), 0.5, 0.03);
    CHECK_NEAR(amplitudeAt(spun.l, FROM, TO, 1200), 0.25, 0.03);
    CHECK_NEAR(amplitudeAt(spun.l, FROM, TO, 1300), 0.125, 0.03);

    // an old (or partial) state: what it names is set, the rest stays at the defaults
    auto loaded = create("shifter");
    loaded->setState("{\"freq\": 250.0, \"unknown\": 3}", "");
    CHECK(loaded->value("freq") == 250 && loaded->value("mix") == 100 && loaded->value("feedback") == 0);
    auto again = create("shifter");
    again->setState(loaded->componentState(), "");
    for (uint32_t i = 0; i < loaded->params().size(); i++) CHECK_NEAR(again->value((int)i), loaded->value((int)i), 1e-9);

    // no allocation in process(), every mode
    for (int mode = 0; mode < 2; mode++) {
        auto quiet = create("shifter");
        set(*quiet, "mode", mode);
        set(*quiet, "feedback", 30);
        allocations = 0;
        run(*quiet, noise(0.5, 0.5, 3), 256, true);
        CHECK(allocations == 0);
    }
}

// --- Time FX: automatic stutters ---

// a Time FX set to Stutter, playing from the song's start at 120 BPM in 4/4
std::unique_ptr<Effect> stutter() {
    auto effect = create("time_fx");
    effect->setTransport(120, 4, 4, true, 0);
    set(*effect, "mode", 1);
    return effect;
}

// the defaults leave today's behaviour; the interval fires a beat's stutter on each bar line (its
// slice the 1/16 before it); offset moves it; chance decides each one the same way every time
void testTimeFxRepeats() {
    auto fresh = create("time_fx");
    CHECK(fresh->value("interval") == 0 && fresh->value("offset") == 0 && fresh->value("chance") == 100 &&
          fresh->value("repeat_length") == 4);
    Stereo input = noise(9.0, 0.5, 11);
    // interval Off (the default): the trigger off is the input bit for bit, as before
    CHECK(maxDifference(run(*stutter(), input), input) == 0);
    // an old state without the new keys: interval Off
    auto old = create("time_fx");
    old->setState("{\"mode\": 1, \"slice\": 2, \"trigger\": false}", "");
    CHECK(old->value("slice") == 2 && old->value("interval") == 0 && old->value("chance") == 100);

    // every bar, chance 100 %: each bar's first beat repeats the 1/16 before its bar line, then the live sound
    auto everyBar = stutter();
    set(*everyBar, "interval", 3);  // (1 bar)
    Stereo out = run(*everyBar, input);
    for (size_t bar = BAR; bar + BAR <= input.size(); bar += BAR) {
        double difference = 0;
        for (size_t i = 400; i < SLICE; i++)
            for (size_t repeat = 0; repeat < 3; repeat++)
                difference = std::max(difference,
                                      (double)std::fabs(out.l[bar + repeat * SLICE + i] - input.l[bar - SLICE + i]));
        CHECK(difference < 1e-6);
        CHECK(maxDifference(out, input, bar + BEAT + 400, bar + BAR) == 0);  // (the rest of the bar: live)
    }
    // the same at any block size (it fires on its frame, not a block's start)
    auto otherBlocks = stutter();
    set(*otherBlocks, "interval", 3);
    CHECK(maxDifference(run(*otherBlocks, input, 333), out) < 1e-6);

    // offset 8/16: half way through each bar instead
    auto offset = stutter();
    set(*offset, "interval", 3);
    set(*offset, "offset", 8);
    Stereo moved = run(*offset, input);
    CHECK(maxDifference(moved, input, BAR + 400, BAR + 2 * BEAT) == 0);
    double difference = 0;
    for (size_t i = 400; i < SLICE; i++)
        difference = std::max(difference, (double)std::fabs(moved.l[BAR + 2 * BEAT + SLICE + i] - input.l[BAR + 2 * BEAT - SLICE + i]));
    CHECK(difference < 1e-6);

    // chance 0: never
    auto never = stutter();
    set(*never, "interval", 1);
    set(*never, "chance", 0);
    CHECK(maxDifference(run(*never, input), input) == 0);

    // chance 50 % every beat: some beats and not others, and the same ones every render
    auto half = stutter();
    set(*half, "interval", 1);
    set(*half, "chance", 50);
    Stereo first = run(*half, input);
    auto halfAgain = stutter();
    set(*halfAgain, "interval", 1);
    set(*halfAgain, "chance", 50);
    CHECK(maxDifference(run(*halfAgain, input), first) == 0);
    int fired = 0, beats = 0;
    for (size_t beat = BEAT; beat + BEAT <= input.size(); beat += BEAT, beats++)
        if (maxDifference(first, input, beat + 400, beat + BEAT / 2) > 0) fired++;
    fprintf(stderr, "  time_fx chance 50 %%: %d of %d beats fired\n", fired, beats);
    CHECK(fired > 0 && fired < beats);

    // the transport stopped: nothing fires
    auto stopped = stutter();
    stopped->setTransport(120, 4, 4, false, 0);
    set(*stopped, "interval", 1);
    CHECK(maxDifference(run(*stopped, input), input) == 0);

    // no allocation in process()
    auto counted = stutter();
    set(*counted, "interval", 1);
    set(*counted, "chance", 50);
    allocations = 0;
    run(*counted, input, 256, true);
    CHECK(allocations == 0);
}

// --- Saturation: curves ---

// "Curve" left at "Shape" is the shape as before; the new curves stay bounded and do what they say
void testSaturationCurves() {
    auto fresh = create("saturation");
    CHECK(fresh->value("curve") == 0);
    Stereo input = sine(200, 0.8, 1.0);
    const size_t FROM = 12000, TO = 48000;
    // an old state (no curve): the shape it names, and the same sound as a fresh one set to that shape
    auto old = create("saturation");
    old->setState("{\"drive\": 20.0, \"shape\": 2}", "");
    auto same = create("saturation");
    set(*same, "drive", 20);
    set(*same, "shape", 2);
    Stereo oldSound = run(*old, input);
    CHECK(old->value("curve") == 0 && maxDifference(oldSound, run(*same, input)) == 0);

    // each new curve: bounded at the most drive, unlike the others at 12 dB
    std::vector<Stereo> sounds;
    for (int curve = 1; curve < (int)fresh->params()[fresh->key("curve")].choices.size(); curve++) {
        auto loudest = create("saturation");
        set(*loudest, "curve", curve);
        set(*loudest, "drive", 36);
        CHECK(bounded(run(*loudest, input), 2.0) && bounded(run(*loudest, noise(0.5, 1.0, 5)), 2.0));
        auto effect = create("saturation");
        set(*effect, "curve", curve);
        set(*effect, "drive", 12);
        sounds.push_back(run(*effect, input));
    }
    auto soft = create("saturation");
    set(*soft, "drive", 12);
    Stereo softSound = run(*soft, input);
    for (size_t a = 0; a < sounds.size(); a++) {
        CHECK(maxDifference(sounds[a], softSound) > 0.01);
        for (size_t b = a + 1; b < sounds.size(); b++) CHECK(maxDifference(sounds[a], sounds[b]) > 0.01);
    }
    // Asymmetric: even harmonics (the 2nd, 400 Hz) where Soft has none; Rectify: the octave up, no fundamental
    fprintf(stderr, "  saturation 400 Hz: asymmetric %.4f, soft %.5f; rectify 400 Hz %.4f, 200 Hz %.5f\n",
            amplitudeAt(sounds[0].l, FROM, TO, 400), amplitudeAt(softSound.l, FROM, TO, 400),
            amplitudeAt(sounds[1].l, FROM, TO, 400), amplitudeAt(sounds[1].l, FROM, TO, 200));
    CHECK(amplitudeAt(sounds[0].l, FROM, TO, 400) > 0.02);
    CHECK(amplitudeAt(softSound.l, FROM, TO, 400) < 0.002);
    CHECK(amplitudeAt(sounds[1].l, FROM, TO, 400) > 10 * amplitudeAt(sounds[1].l, FROM, TO, 200));
}

}  // namespace

int main() {
    testShifter();
    testTimeFxRepeats();
    testSaturationCurves();
    TEST_MAIN_END();
}
