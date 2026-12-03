// The Delay's echo features (low cut, modulation, ducking, drive, diffusion, Mid/Side), the
// Limiter's maximiser features (look-ahead, character, stereo link, multi-band) and the
// Compressor's Glue-style extras (range, detector high-pass, soft clip): each doing what it should,
// and, left at their defaults, the three sounding bit for bit as they did before (copies of the old
// classes below are the reference), old projects' states included. No allocation in process().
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
#include "effects/builtin.h"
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

struct Stereo {
    std::vector<float> l, r;
    explicit Stereo(size_t n = 0) : l(n, 0.0f), r(n, 0.0f) {}
    size_t size() const { return l.size(); }
};

// a sine on both sides (the right `phaseR` later)
Stereo sine(double freq, double amp, double seconds, double phaseR = 0) {
    Stereo s((size_t)(seconds * SR));
    for (size_t i = 0; i < s.size(); i++) {
        s.l[i] = (float)(amp * std::sin(2 * PI * freq * i / SR));
        s.r[i] = (float)(amp * std::sin(2 * PI * freq * i / SR + phaseR));
    }
    return s;
}

// white noise, each side its own
Stereo noise(double amp, double seconds, unsigned seed = 7) {
    Stereo s((size_t)(seconds * SR));
    std::mt19937 random(seed);
    std::uniform_real_distribution<float> uniform(-1, 1);
    for (size_t i = 0; i < s.size(); i++) {
        s.l[i] = (float)(amp * uniform(random));
        s.r[i] = (float)(amp * uniform(random));
    }
    return s;
}

// a test sound with a bit of everything: an impulse, loud noise bursts, a tone, silence
Stereo mixture(double seconds = 2.0) {
    Stereo s = noise(0.9, seconds);
    Stereo tone = sine(220, 0.7, seconds, 1.0);
    for (size_t i = 0; i < s.size(); i++) {
        double burst = (i / 4800) % 3 == 0 ? 1.0 : 0.05;
        s.l[i] = (float)(s.l[i] * burst + tone.l[i] * 0.5);
        s.r[i] = (float)(s.r[i] * burst + tone.r[i] * 0.5);
        if (i > s.size() * 3 / 4) s.l[i] = s.r[i] = 0;
    }
    s.l[100] = 1.0f;
    return s;
}

bool countProcess = false;  // (count the allocations made by process() only)

// the sound through the effect in blocks
Stereo run(plug::Plugin& effect, const Stereo& in, int blockSize = 512) {
    Stereo out(in.size());
    counting = countProcess;
    for (size_t at = 0; at < in.size(); at += blockSize) {
        int n = (int)std::min<size_t>(blockSize, in.size() - at);
        const float* input[2] = {in.l.data() + at, in.r.data() + at};
        float* output[2] = {out.l.data() + at, out.r.data() + at};
        effect.process(input, nullptr, output, n);
    }
    counting = false;
    return out;
}

double rms(const std::vector<float>& x, size_t from, size_t to) {
    double sum = 0;
    for (size_t i = from; i < to; i++) sum += (double)x[i] * x[i];
    return std::sqrt(sum / std::max<size_t>(1, to - from));
}
double peak(const std::vector<float>& x, size_t from = 0, size_t to = (size_t)-1) {
    double highest = 0;
    for (size_t i = from; i < std::min(to, x.size()); i++) highest = std::max(highest, (double)std::fabs(x[i]));
    return highest;
}
// the rms of the frame-to-frame differences: mostly the highs
double highsRms(const std::vector<float>& x, size_t from, size_t to) {
    double sum = 0;
    for (size_t i = from + 1; i < to; i++) sum += ((double)x[i] - x[i - 1]) * ((double)x[i] - x[i - 1]);
    return std::sqrt(sum / std::max<size_t>(1, to - from));
}
bool same(const Stereo& a, const Stereo& b) { return a.l == b.l && a.r == b.r; }

// a parameter set in its own units
void set(Effect& effect, const std::string& key, double value) {
    int index = effect.key(key.c_str());
    effect.setParam((uint32_t)index, effect.params()[index].toNormal(value));
}

// --- the old classes, copied as they were before the new features (the reference) ---

class OldDelay : public Effect {
public:
    OldDelay()
        : Effect("old_delay", "Delay",
                 {param("left", "Left time", 1, 2000, 250, "ms", Scale::Log),
                  param("right", "Right time", 1, 2000, 375, "ms", Scale::Log),
                  toggle("sync", "Sync to the tempo"),
                  choice("left_beats", "Left (synced)",
                         {"1/16", "1/8 triplet", "1/8", "dotted 1/8", "1/4", "dotted 1/4", "1/2", "1 bar (4/4)"}, 2.0),
                  choice("right_beats", "Right (synced)",
                         {"1/16", "1/8 triplet", "1/8", "dotted 1/8", "1/4", "dotted 1/4", "1/2", "1 bar (4/4)"}, 3.0),
                  param("feedback", "Feedback", 0, 95, 40, "%"),
                  toggle("pingpong", "Ping-pong"),
                  param("high_cut", "Echoes' high cut", 500, 20000, 6000, "Hz", Scale::Log),
                  param("mix", "Mix", 0, 100, 25, "%")}) {}
    int left = key("left"), right = key("right"), sync = key("sync"), leftBeats = key("left_beats"),
        rightBeats = key("right_beats"), feedback = key("feedback"), pingpong = key("pingpong"),
        highCut = key("high_cut"), mix = key("mix");
    int64_t size = 1, at = 0;
    std::vector<double> ring[2];
    double damped[2] = {0, 0};
    void allocate(double rate, int) override {
        size = (int64_t)(4.0 * rate) + 1;
        for (auto& r : ring) r.assign(size, 0.0);
    }
    void start() override {
        for (auto& r : ring) std::fill(r.begin(), r.end(), 0.0);
        at = 0;
        damped[0] = damped[1] = 0;
    }
    double sleepAfter() const override {
        int64_t d[2];
        times(d);
        return SLEEP_AFTER_S * sr + std::max(d[0], d[1]);
    }
    void times(int64_t out[2]) const {
        double seconds[2];
        if (v(sync) >= 0.5) {
            double beatS = 60.0 / std::max(tempo(), 1.0);
            seconds[0] = DELAY_BEATS[std::min(7, std::max(0, (int)v(leftBeats)))] * beatS;
            seconds[1] = DELAY_BEATS[std::min(7, std::max(0, (int)v(rightBeats)))] * beatS;
        } else {
            seconds[0] = v(left) / 1000;
            seconds[1] = v(right) / 1000;
        }
        for (int c = 0; c < 2; c++) out[c] = std::min(size - 1, std::max<int64_t>(1, (int64_t)roundEven(seconds[c] * sr)));
    }
    void block(const float* const* x, const float* const*, float* const* y, int n) override {
        int64_t delays[2];
        times(delays);
        double fb = v(feedback) / 100, cut = std::min(v(highCut), sr * 0.45);
        double damp = std::exp(-2 * PI * cut / sr), m = v(mix) / 100;
        bool pp = v(pingpong) >= 0.5;
        for (int j = 0; j < n; j++) {
            double echo[2];
            for (int c = 0; c < 2; c++) {
                double heard = ring[c][((at - delays[c]) % size + size) % size];
                echo[c] = (1 - damp) * heard + damped[c];
                damped[c] = damp * echo[c];
            }
            for (int c = 0; c < 2; c++) {
                double dry = pp ? (c == 0 ? ((double)x[0][j] + (double)x[1][j]) / 2 : 0.0) : (double)x[c][j];
                ring[c][at] = dry + fb * (pp ? echo[1 - c] : echo[c]);
                y[c][j] = (float)((double)(float)(x[c][j] * (1 - m)) + echo[c] * m);
            }
            at = (at + 1) % size;
        }
    }
};

class OldLimiter : public Effect {
public:
    OldLimiter()
        : Effect("old_limiter", "Limiter",
                 {param("gain", "Gain", 0, 24, 0, "dB", Scale::Linear, 1),
                  param("ceiling", "Ceiling", -12, 0, -0.3, "dB", Scale::Linear, 1),
                  param("release", "Release", 1, 1000, 60, "ms", Scale::Log)}) {}
    int gainDb = key("gain"), ceilingDb = key("ceiling"), release = key("release");
    int ahead = 1;
    std::vector<std::array<float, 2>> audio;
    std::vector<float> needed, lowest;
    double released = 1.0;
    std::vector<float> neededAll, lowestAll, smooth, curveFrames;
    std::vector<double> curveBlocks;
    std::vector<std::array<float, 2>> boosted, tail;
    void allocate(double rate, int maxBlock) override {
        ahead = std::max(1, (int)roundEven(2.0 * 0.001 * rate));
        audio.assign(ahead, {0.0f, 0.0f});
        tail.assign(ahead, {0.0f, 0.0f});
        needed.assign(ahead, 1.0f);
        lowest.assign(ahead - 1, 1.0f);
        neededAll.assign(ahead + maxBlock, 1.0f);
        lowestAll.assign(ahead - 1 + maxBlock, 1.0f);
        smooth.assign(maxBlock, 1.0f);
        curveFrames.assign(maxBlock, 1.0f);
        curveBlocks.assign(blocksFor(maxBlock), 1.0);
        boosted.assign(maxBlock, {0.0f, 0.0f});
    }
    void start() override {
        std::fill(audio.begin(), audio.end(), std::array<float, 2>{0.0f, 0.0f});
        std::fill(needed.begin(), needed.end(), 1.0f);
        std::fill(lowest.begin(), lowest.end(), 1.0f);
        released = 1.0;
    }
    int effectLatency() const override { return ahead; }
    void block(const float* const* x, const float* const*, float* const* y, int n) override {
        int L = ahead;
        float ceiling = (float)dbToGain(v(ceilingDb));
        float boost = (float)dbToGain(v(gainDb));
        std::copy(needed.begin(), needed.end(), neededAll.begin());
        for (int i = 0; i < n; i++) {
            boosted[i] = {x[0][i] * boost, x[1][i] * boost};
            float p = std::max(std::fabs(boosted[i][0]), std::fabs(boosted[i][1]));
            neededAll[L + i] = std::min(1.0f, ceiling / std::max(p, 1e-9f));
        }
        std::copy(lowest.begin(), lowest.end(), lowestAll.begin());
        for (int i = 0; i < n; i++) {
            float m = neededAll[i];
            for (int k = 1; k <= L; k++) m = std::min(m, neededAll[i + k]);
            lowestAll[L - 1 + i] = m;
        }
        for (int i = 0; i < n; i++) {
            double sum = 0;
            for (int k = 0; k < L; k++) sum += lowestAll[i + k];
            smooth[i] = (float)(sum / L);
        }
        std::copy(neededAll.begin() + n, neededAll.begin() + n + L, needed.begin());
        if (L > 1) std::copy(lowestAll.begin() + n, lowestAll.begin() + n + L - 1, lowest.begin());
        int blocks = std::max(1, n / ENVELOPE_BLOCK);
        int per = n >= ENVELOPE_BLOCK ? ENVELOPE_BLOCK : n;
        double size = (double)n / blocks;
        double r = timeCoeff(v(release), sr, size);
        double g = released;
        for (int b = 0; b < blocks; b++) {
            double low = smooth[b * per];
            for (int i = b * per; i < b * per + per; i++) low = std::min(low, (double)smooth[i]);
            g = std::min(low, 1.0 + r * (g - 1.0));
            curveBlocks[b] = g;
        }
        perFrame(curveBlocks.data(), blocks, size, n, released, curveFrames.data());
        released = curveBlocks[blocks - 1];
        for (int i = 0; i < n; i++) {
            float gain = std::min(smooth[i], curveFrames[i]);
            std::array<float, 2> sample = i < L ? audio[i] : boosted[i - L];
            for (int c = 0; c < 2; c++) y[c][i] = std::min(ceiling, std::max(-ceiling, sample[c] * gain));
        }
        for (int k = 0; k < L; k++) {
            int index = n + k;
            tail[k] = index < L ? audio[index] : boosted[index - L];
        }
        audio.swap(tail);
    }
};

class OldCompressor : public Effect {
public:
    OldCompressor()
        : Effect("old_compressor", "Compressor",
                 {param("threshold", "Threshold", -60, 0, -18, "dB", Scale::Linear, 1),
                  param("ratio", "Ratio", 1, 20, 4, ":1", Scale::Log, 1),
                  param("attack", "Attack", 0.1, 100, 10, "ms", Scale::Log, 1),
                  param("release", "Release", 10, 1000, 120, "ms", Scale::Log),
                  param("knee", "Knee", 0, 18, 6, "dB", Scale::Linear, 1),
                  param("makeup", "Makeup gain", 0, 24, 0, "dB", Scale::Linear, 1),
                  choice("detector", "Detector", {"Peak", "RMS"}),
                  param("mix", "Mix", 0, 100, 100, "%"),
                  toggle("sidechain", "Sidechain")},
                 true) {}
    int threshold = key("threshold"), ratio = key("ratio"), attack = key("attack"), release = key("release"),
        knee = key("knee"), makeup = key("makeup"), detector = key("detector"), mix = key("mix"),
        sideOn = key("sidechain");
    Envelope envelope;
    double lastDb = 0;
    std::vector<double> level, change;
    std::vector<float> curveFrames;
    void allocate(double, int maxBlock) override {
        level.assign(blocksFor(maxBlock), 0.0);
        change.assign(blocksFor(maxBlock), 0.0);
        curveFrames.assign(maxBlock, 0.0f);
    }
    void start() override {
        envelope = Envelope();
        lastDb = 0;
    }
    void block(const float* const* x, const float* const* side, float* const* y, int n) override {
        const float* const* detect = v(sideOn) >= 0.5 && side ? side : x;
        int blocks = 0;
        double size = envelope.follow(detect, n, v(attack), v(release), sr, v(detector) >= 0.5, level.data(), &blocks);
        for (int i = 0; i < blocks; i++) change[i] = compression(level[i], v(threshold), v(ratio), v(knee));
        perFrame(change.data(), blocks, size, n, lastDb, curveFrames.data());
        lastDb = change[blocks - 1];
        double m = v(mix) / 100;
        for (int i = 0; i < n; i++) {
            float gain = (float)dbToGain((double)curveFrames[i] + v(makeup));
            float factor = (float)(gain * m + (1 - m));
            for (int c = 0; c < 2; c++) y[c][i] = x[c][i] * factor;
        }
    }
};

// the new effect and the old one, both set the same (old keys only), give the same sound bit for bit;
// the new one also loaded from the old one's saved state
void checkSameAsOld(const char* id, Effect& old, const std::vector<std::pair<std::string, double>>& settings,
                    const Stereo& in) {
    auto current = create(id);
    old.prepare(SR);
    for (const auto& s : settings) {
        set(*current, s.first, s.second);
        set(old, s.first, s.second);
    }
    for (Effect* e : {current.get(), &old}) e->setTransport(100, 4, 4, true, 0);
    for (int blockSize : {333, 512}) {
        current->reset();
        old.reset();
        Stereo expected = run(old, in, blockSize);
        CHECK(same(run(*current, in, blockSize), expected));
        auto loaded = create(id);
        loaded->setState(old.componentState(), "");
        loaded->setTransport(100, 4, 4, true, 0);
        CHECK(same(run(*loaded, in, blockSize), expected));
    }
}

// --- the Delay ---

void testDelayUnchanged() {
    Stereo in = mixture();
    using Settings = std::vector<std::pair<std::string, double>>;
    for (const Settings& settings :
         {Settings{}, Settings{{"feedback", 90}, {"high_cut", 800}, {"mix", 70}},
          Settings{{"pingpong", 1}, {"left", 33}, {"right", 1}},
          Settings{{"sync", 1}, {"left_beats", 0}, {"right_beats", 5}, {"feedback", 60}}}) {
        OldDelay old;
        checkSameAsOld("delay", old, settings, in);
    }
    // ping-pong keeps its meaning with Mid/Side on (ping-pong wins)
    OldDelay old;
    old.prepare(SR);
    set(old, "pingpong", 1);
    auto delay = create("delay");
    set(*delay, "pingpong", 1);
    set(*delay, "mid_side", 1);
    CHECK(same(run(*delay, in), run(old, in)));
}

// a delay with the echoes alone (mix 100 %), no feedback, both sides `ms` late, the high cut open
std::unique_ptr<Effect> plainDelay(double ms = 100) {
    auto delay = create("delay");
    set(*delay, "mix", 100);
    set(*delay, "feedback", 0);
    set(*delay, "high_cut", 20000);
    set(*delay, "left", ms);
    set(*delay, "right", ms);
    return delay;
}

void testDelayLowCut() {
    Stereo bass = sine(60, 0.5, 0.1), treble = sine(5000, 0.5, 0.1);
    bass.l.resize(24000), bass.r.resize(24000), treble.l.resize(24000), treble.r.resize(24000);
    auto delay = plainDelay();
    double bassOpen = rms(run(*delay, bass).l, 4800, 9600), trebleOpen = rms(run(*delay, treble).l, 4800, 9600);
    set(*delay, "low_cut", 1000);
    delay->reset();
    double bassCut = rms(run(*delay, bass).l, 4800, 9600);
    delay->reset();
    double trebleCut = rms(run(*delay, treble).l, 4800, 9600);
    CHECK(bassOpen > 0.3 && bassCut < bassOpen * 0.15);       // (the lows out of the echoes)
    CHECK(trebleCut > trebleOpen * 0.9);                       // (the highs kept)
}

void testDelayModulation() {
    Stereo tone = sine(1000, 0.5, 1.0);
    auto delay = plainDelay();
    Stereo still = run(*delay, tone);
    set(*delay, "mod_depth", 5);
    set(*delay, "mod_rate", 2);
    delay->reset();
    Stereo moving = run(*delay, tone);
    double most = 0;
    for (size_t i = 12000; i < tone.size(); i++) most = std::max(most, (double)std::fabs(moving.l[i] - still.l[i]));
    CHECK(most > 0.2);                                         // (the echo's time and pitch sway)
    CHECK(peak(moving.l, 12000) < 0.52 && peak(moving.l, 12000) > 0.45);  // (read between frames smoothly)
    // its sleep waits for the longest echo
    set(*delay, "mod_depth", 10);
    Stereo imp((size_t)(2.0 * SR));
    imp.l[0] = imp.r[0] = 1.0f;
    delay->reset();
    CHECK(peak(run(*delay, imp).l, 4000) > 0.3);
}

void testDelayDucking() {
    Stereo in = sine(300, 0.5, 0.5);
    in.l.resize(72000), in.r.resize(72000);  // (then a second of silence)
    auto delay = plainDelay();
    set(*delay, "feedback", 60);
    set(*delay, "mix", 50);
    Stereo open = run(*delay, in);
    set(*delay, "duck", 100);
    set(*delay, "duck_release", 100);
    delay->reset();
    Stereo ducked = run(*delay, in);
    // while the input plays the output is the dry sound (half) and next to no echoes
    CHECK(rms(open.l, 9600, 24000) > 0.3 && rms(ducked.l, 9600, 24000) < 0.5 * 0.5 / std::sqrt(2.0) * 1.05);
    // and the echoes come back once it stops
    CHECK(rms(ducked.l, 40000, 48000) > 0.6 * rms(open.l, 40000, 48000) && rms(open.l, 40000, 48000) > 0.01);
}

void testDelayDrive() {
    auto delay = plainDelay();
    set(*delay, "feedback", 95);
    set(*delay, "drive", 24);
    Stereo loud = noise(1.0, 1.0);
    Stereo out = run(*delay, loud);
    CHECK(peak(out.l, 4800) <= 1 / dbToGain(24) + 1e-6);   // (the echoes bounded)
    CHECK(peak(out.l, 4800) > 0.5 / dbToGain(24));
    // quiet echoes stay as they were (level-matched)
    Stereo quiet = noise(0.001, 0.2);
    auto clean = plainDelay();
    delay->reset();
    double ratio = rms(run(*delay, quiet).l, 4800, 9600) / rms(run(*clean, quiet).l, 4800, 9600);
    CHECK(std::fabs(ratio - 1) < 0.01);
}

void testDelayDiffusion() {
    Stereo imp((size_t)(0.5 * SR));
    imp.l[0] = imp.r[0] = 1.0f;
    auto delay = plainDelay();
    double sharp = peak(run(*delay, imp).l, 4800, 4900);
    set(*delay, "diffusion", 100);
    delay->reset();
    Stereo out = run(*delay, imp);
    double energy = 0;
    for (size_t i = 4800; i < 12000; i++) energy += (double)out.l[i] * out.l[i];
    CHECK(sharp > 0.9 && peak(out.l, 4800, 4900) < 0.8);  // (the echo smeared)
    CHECK(energy > 0.7 && energy < 1.2);                  // (but as loud: allpasses)
}

void testDelayMidSide() {
    auto delay = plainDelay();
    set(*delay, "right", 200);
    set(*delay, "mid_side", 1);
    Stereo mid((size_t)(0.5 * SR)), sideOnly((size_t)(0.5 * SR));
    mid.l[0] = mid.r[0] = 1.0f;
    sideOnly.l[0] = 1.0f, sideOnly.r[0] = -1.0f;
    Stereo out = run(*delay, mid);
    CHECK(peak(out.l, 4800, 4900) > 0.9 && peak(out.r, 4800, 4900) > 0.9 && peak(out.l, 9000) < 1e-3);
    delay->reset();
    out = run(*delay, sideOnly);  // (the side on the right's time, still opposite on the two sides)
    CHECK(peak(out.l, 0, 9600) < 1e-3 && out.l[9600] > 0.9 && out.r[9600] < -0.9);
}

// --- the Limiter ---

void testLimiterUnchanged() {
    Stereo in = mixture();
    using Settings = std::vector<std::pair<std::string, double>>;
    for (const Settings& settings :
         {Settings{}, Settings{{"gain", 12}, {"ceiling", -1}}, Settings{{"gain", 24}, {"release", 1}},
          Settings{{"gain", 6}, {"ceiling", -12}, {"release", 1000}}}) {
        OldLimiter old;
        checkSameAsOld("limiter", old, settings, in);
    }
}

void testLimiterLatency() {
    auto limiter = create("limiter");
    CHECK(limiter->latency() == 96);
    for (double ms : {0.5, 5.0, 10.0}) {
        set(*limiter, "lookahead", ms);
        int frames = (int)std::lround(ms * 48);
        Stereo imp(4096);
        imp.l[10] = 0.5f;
        Stereo out = run(*limiter, imp, 256);
        CHECK(limiter->latency() == frames && out.l[10 + frames] == 0.5f);
        set(*limiter, "multiband", 1);
        CHECK(limiter->latency() == 2 * frames);  // (the bands' limiters, then the last one)
        set(*limiter, "multiband", 0);
    }
}

void testLimiterCeiling() {
    std::mt19937 random(7);
    std::uniform_real_distribution<float> uniform(-1, 1);
    Stereo noisy((size_t)SR);
    for (size_t i = 0; i < noisy.size(); i++) {
        float burst = (i / 4800) % 2 ? 1.0f : 0.05f;
        noisy.l[i] = uniform(random) * burst + 0.8f * (float)std::sin(2 * PI * 60 * i / SR);
        noisy.r[i] = (i % 997 == 0) ? 1.0f : uniform(random) * burst * 0.5f;
    }
    double ceiling = dbToGain(-1);
    for (double ms : {0.5, 2.0, 10.0})
        for (int character : {0, 1, 2})
            for (int link : {0, 1})
                for (int multiband : {0, 1}) {
                    auto limiter = create("limiter");
                    set(*limiter, "gain", 12);
                    set(*limiter, "ceiling", -1);
                    set(*limiter, "lookahead", ms);
                    set(*limiter, "character", character);
                    set(*limiter, "link", link);
                    set(*limiter, "multiband", multiband);
                    for (int blockSize : {64, 333}) {
                        limiter->reset();
                        Stereo out = run(*limiter, noisy, blockSize);
                        bool under = peak(out.l) <= ceiling + 1e-6 && peak(out.r) <= ceiling + 1e-6;
                        CHECK(under && peak(out.l) > ceiling * 0.9);
                        if (!under) fprintf(stderr, "  over: %g ms, character %d, link %d, multiband %d\n", ms, character, link, multiband);
                    }
                }
    // the look-ahead moved while it plays: still under the ceiling
    auto limiter = create("limiter");
    set(*limiter, "gain", 12);
    Stereo out(noisy.size());
    for (size_t at = 0; at < noisy.size(); at += 512) {
        set(*limiter, "lookahead", at / 512 % 2 ? 7.0 : 1.0);
        const float* input[2] = {noisy.l.data() + at, noisy.r.data() + at};
        float* output[2] = {out.l.data() + at, out.r.data() + at};
        limiter->process(input, nullptr, output, (int)std::min<size_t>(512, noisy.size() - at));
    }
    CHECK(peak(out.l) <= dbToGain(-0.3) + 1e-6);
}

void testLimiterCharacter() {
    // a long loud passage, then a quiet one: the auto release comes back up more slowly at first
    Stereo in = sine(200, 1.0, 2.0);
    for (size_t i = (size_t)SR; i < in.size(); i++) in.l[i] *= 0.1f, in.r[i] *= 0.1f;
    auto clean = create("limiter"), automatic = create("limiter");
    for (Effect* e : {clean.get(), automatic.get()}) set(*e, "gain", 12);
    set(*automatic, "character", 1);
    size_t from = (size_t)SR + 96 + 1440, to = from + 1440;  // (30…60 ms after)
    double cleanLevel = rms(run(*clean, in).l, from, to), autoLevel = rms(run(*automatic, in).l, from, to);
    CHECK(autoLevel < cleanLevel * 0.9);
    // a lone click in a quiet tone: the auto release lets go about as fast
    Stereo quiet = sine(200, 0.1, 1.0);
    quiet.l[4800] = quiet.r[4800] = 1.0f;
    clean->reset(), automatic->reset();
    from = 4800 + 96 + 9600, to = from + 4800;  // (200…300 ms after)
    CHECK(rms(run(*automatic, quiet).l, from, to) > 0.9 * rms(run(*clean, quiet).l, from, to));
    // soft clip: quiet sound untouched, the loud one rounded (it differs from Clean)
    auto soft = create("limiter");
    set(*soft, "character", 2);
    Stereo imp(2048);
    imp.l[10] = 0.2f;
    CHECK(run(*soft, imp).l[106] == 0.2f);
    set(*soft, "gain", 12);
    clean->reset();
    soft->reset();
    Stereo loud = noise(1.0, 0.2);
    Stereo a = run(*clean, loud), b = run(*soft, loud);
    CHECK(!same(a, b) && peak(b.l) <= dbToGain(-0.3) + 1e-6);
}

void testLimiterLinkAndBands() {
    // unlinked: a loud left leaves a quiet right alone
    Stereo in = sine(200, 1.0, 0.5, 0.3);
    for (float& s : in.r) s *= 0.1f;
    auto linked = create("limiter"), unlinked = create("limiter");
    for (Effect* e : {linked.get(), unlinked.get()}) set(*e, "gain", 6);
    set(*unlinked, "link", 1);
    double inputRight = rms(in.r, 12000, 24000) * 2;  // (6 dB up)
    CHECK(rms(run(*unlinked, in).r, 12000, 24000) > inputRight * 0.99);
    CHECK(rms(run(*linked, in).r, 12000, 24000) < inputRight * 0.7);
    // multi-band: a loud bass doesn't pull a quiet high tone down with it
    Stereo bass = sine(60, 1.0, 0.5), high = sine(6000, 0.05, 0.5);
    for (size_t i = 0; i < bass.size(); i++) bass.l[i] += high.l[i], bass.r[i] += high.r[i];
    auto single = create("limiter"), bands = create("limiter");
    for (Effect* e : {single.get(), bands.get()}) set(*e, "gain", 12);
    set(*bands, "multiband", 1);
    CHECK(highsRms(run(*bands, bass).l, 12000, 24000) > 1.5 * highsRms(run(*single, bass).l, 12000, 24000));
    // and a quiet sound goes through as it was, 12 dB up (the bands add back up flat)
    Stereo tone = sine(1000, 0.1, 0.5);
    bands->reset();
    CHECK(std::fabs(rms(run(*bands, tone).l, 12000, 24000) / rms(tone.l, 12000, 24000) / dbToGain(12) - 1) < 0.01);
}

// --- the Compressor ---

void testCompressor() {
    Stereo in = mixture();
    using Settings = std::vector<std::pair<std::string, double>>;
    for (const Settings& settings : {Settings{}, Settings{{"threshold", -40}, {"ratio", 20}, {"makeup", 12}, {"mix", 70}}}) {
        OldCompressor old;
        checkSameAsOld("compressor", old, settings, in);
    }
    // range: never more than 6 dB down
    Stereo loud = sine(300, 1.0, 0.5);
    auto compressor = create("compressor");
    set(*compressor, "threshold", -50);
    set(*compressor, "ratio", 20);
    set(*compressor, "range", 6);
    CHECK(rms(run(*compressor, loud).l, 12000, 24000) > rms(loud.l, 12000, 24000) * dbToGain(-6) * 0.99);
    // the detector's high-pass: a bass compressed less
    Stereo bass = sine(50, 0.5, 0.5);
    auto plain = create("compressor"), filtered = create("compressor");
    set(*filtered, "detector_hpf", 400);
    CHECK(rms(run(*filtered, bass).l, 12000, 24000) > 1.5 * rms(run(*plain, bass).l, 12000, 24000));
    // soft clip: the output kept under 0 dB
    auto clipped = create("compressor");
    set(*clipped, "makeup", 24);
    set(*clipped, "soft_clip", 1);
    CHECK(peak(run(*clipped, loud).l) <= 1.0);
}

// --- no allocation, everything on ---

void testNoAllocation() {
    Stereo in = mixture(1.0);
    for (const char* id : {"delay", "limiter", "compressor"}) {
        auto effect = create(id);
        for (const char* key : {"low_cut", "mod_depth", "duck", "drive", "diffusion", "mid_side", "lookahead",
                                "character", "link", "multiband", "range", "detector_hpf", "soft_clip"})
            for (size_t i = 0; i < effect->params().size(); i++)
                if (effect->params()[i].key == key) effect->setParam((uint32_t)i, 0.7);
        allocations = 0;
        countProcess = true;
        run(*effect, in);
        run(*effect, Stereo((size_t)(20 * SR)));
        countProcess = false;
        CHECK(allocations == 0);
        CHECK(effect->asleep());
    }
}

}  // namespace

int main() {
    testDelayUnchanged();
    testDelayLowCut();
    testDelayModulation();
    testDelayDucking();
    testDelayDrive();
    testDelayDiffusion();
    testDelayMidSide();
    testLimiterUnchanged();
    testLimiterLatency();
    testLimiterCeiling();
    testLimiterCharacter();
    testLimiterLinkAndBands();
    testCompressor();
    testNoAllocation();
    TEST_MAIN_END();
}
