// The dynamics effects (effects/compressor.py, multiband_compressor.py, gate.py, limiter.py, and
// their twins in native/effects.cpp, which is what plays).
#include <algorithm>
#include <cstdio>

#include "effects/builtin.h"

namespace effects {
namespace {

std::string dbText(double reduction) {  // f"{-reduction:.1f} dB"
    char buf[32];
    snprintf(buf, sizeof buf, "%.1f dB", -reduction);
    return buf;
}

// --- Compressor -------------------------------------------------------------------------------------
// Turns the sound down when it goes over the threshold, by the ratio (4:1: 4 dB over comes out 1 dB
// over), easing in over the knee, at the attack's and release's speed; makeup gain brings it back
// up. Mix below 100 % blends in the uncompressed sound (parallel compression). With Sidechain on,
// what is wired into its SC jack decides how much it compresses (ducking under a kick). Glue-style
// extras (each off at its default): Range, the most it turns down (60 dB: no limit); a high-pass on
// what it listens to (the bass pumps it less); a soft clip (tanh) on what comes out.

class Compressor : public Effect {
public:
    Compressor()
        : Effect("compressor", "Compressor",
                 {param("threshold", "Threshold", -60, 0, -18, "dB", Scale::Linear, 1),
                  param("ratio", "Ratio", 1, 20, 4, ":1", Scale::Log, 1),
                  param("attack", "Attack", 0.1, 100, 10, "ms", Scale::Log, 1),
                  param("release", "Release", 10, 1000, 120, "ms", Scale::Log),
                  param("knee", "Knee", 0, 18, 6, "dB", Scale::Linear, 1),
                  param("makeup", "Makeup gain", 0, 24, 0, "dB", Scale::Linear, 1),
                  choice("detector", "Detector", {"Peak", "RMS"}),
                  param("mix", "Mix", 0, 100, 100, "%"),
                  toggle("sidechain", "Sidechain"),
                  param("range", "Range", 0, 60, 60, "dB", Scale::Linear, 1),
                  param("detector_hpf", "Detector high-pass", 20, 500, 20, "Hz", Scale::Log),
                  toggle("soft_clip", "Soft clip")},
                 true) {
        curveYGrid = {{-1 + 2 * 40.0 / 60, "−20 dB"}, {-1 + 2 * 20.0 / 60, "−40 dB"}};
        curveXGrid = {{40.0 / 60, "−20"}, {20.0 / 60, "−40"}};
    }
    int threshold = key("threshold"), ratio = key("ratio"), attack = key("attack"), release = key("release"),
        knee = key("knee"), makeup = key("makeup"), detector = key("detector"), mix = key("mix"),
        sideOn = key("sidechain"), range = key("range"), detectorHpf = key("detector_hpf"), softClipOn = key("soft_clip");
    Envelope envelope;
    Filters detectorFilter;
    Rows filtered;  // (what it listens to, high-passed)
    double lastDb = 0;
    std::atomic<double> reduction{0};  // for the meter (dB, 0 or more)
    std::atomic<double> inputDb{-200};  // the level the detector heard last (dB): the window's dot on the curve
    std::vector<double> level, change;
    std::vector<float> curveFrames;

    void allocate(double, int maxBlock) override {
        level.assign(blocksFor(maxBlock), 0.0);
        change.assign(blocksFor(maxBlock), 0.0);
        curveFrames.assign(maxBlock, 0.0f);
        filtered.allocate(maxBlock);
    }
    void start() override {
        envelope = Envelope();
        lastDb = 0;
        reduction = 0;
        detectorFilter.reset();
        inputDb = -200;
    }
    void changed() override { detectorFilter.set({biquad(Kind::Highpass, v(detectorHpf), sr)}); }
    // the gain change (dB) for a level (dB), no more than the range
    double gainChange(double levelDb) const {
        double db = compression(levelDb, v(threshold), v(ratio), v(knee));
        return v(range) < 59.95 ? std::max(db, -v(range)) : db;
    }
    void block(const float* const* x, const float* const* side, float* const* y, int n) override {
        const float* const* detect = v(sideOn) >= 0.5 && side ? side : x;
        if (v(detectorHpf) > 20.5) {
            detectorFilter.run(detect, filtered.rows(), n);
            detect = filtered.rows();
        }
        int blocks = 0;
        double size = envelope.follow(detect, n, v(attack), v(release), sr, v(detector) >= 0.5, level.data(), &blocks);
        double lowest = 0;
        for (int i = 0; i < blocks; i++) {
            change[i] = gainChange(level[i]);
            lowest = i == 0 ? change[i] : std::min(lowest, change[i]);
        }
        perFrame(change.data(), blocks, size, n, lastDb, curveFrames.data());
        lastDb = change[blocks - 1];
        reduction = -lowest;
        inputDb = level[blocks - 1];
        double m = v(mix) / 100;
        for (int i = 0; i < n; i++) {
            float gain = (float)dbToGain((double)curveFrames[i] + v(makeup));
            float factor = (float)(gain * m + (1 - m));
            for (int c = 0; c < 2; c++) y[c][i] = v(softClipOn) >= 0.5 ? std::tanh(x[c][i] * factor) : x[c][i] * factor;
        }
    }
    std::vector<Meter> meters() const override {
        double r = reduction.load();
        return {{"Gain reduction", r / 24, dbText(r)}};
    }
    bool hasCurve() const override { return true; }
    std::vector<CurvePoint> curve() const override {  // out against in, from −60 to 0 dB
        std::vector<CurvePoint> points;
        for (int i = 0; i <= 120; i++) {
            double lv = -60 + 60.0 * i / 120;
            double out = lv + gainChange(lv) + v(makeup);
            points.push_back({(lv + 60) / 60, (out + 60) / 60 * 2 - 1});
        }
        return points;
    }
    // the signal now on the curve: (in, out) as the detector hears it; under -60 dB (silence) none
    std::vector<CurveMark> curveMarks() const override {
        double in = inputDb.load();
        if (!(in >= -60)) return {};
        in = std::min(in, 0.0);
        double out = in + compression(in, v(threshold), v(ratio), v(knee)) + v(makeup);
        char text[64];
        snprintf(text, sizeof text, "Signal now: in %.1f dB, out %.1f dB", in, out);
        return {{(in + 60) / 60, std::clamp((out + 60) / 60 * 2 - 1, -1.0, 1.0), -1, text}};
    }
    // the 1:1 line with the makeup gain: between it and the curve, the gain reduction
    std::vector<CurvePoint> curveReference() const override {
        std::vector<CurvePoint> points;
        for (int i = 0; i <= 120; i++) {
            double lv = -60 + 60.0 * i / 120;
            points.push_back({(lv + 60) / 60, (lv + v(makeup) + 60) / 60 * 2 - 1});
        }
        return points;
    }
};

// --- Multi-band compressor --------------------------------------------------------------------------
// The sound split at two crossover frequencies into low, mid and high bands (Linkwitz-Riley
// crossovers, which add back up flat), each compressed on its own (its threshold, ratio and gain)
// and added together again: the bass held in check without dulling the highs, and so on.

std::vector<Param> multibandParams() {
    std::vector<Param> p = {param("low_cross", "Low / mid", 40, 1000, 200, "Hz", Scale::Log),
                            param("high_cross", "Mid / high", 1000, 12000, 3000, "Hz", Scale::Log)};
    const char* bands[3][2] = {{"low", "Low"}, {"mid", "Mid"}, {"high", "High"}};
    double thresholds[3] = {-20, -18, -16};
    for (int b = 0; b < 3; b++) {
        std::string k = bands[b][0], name = bands[b][1];
        p.push_back(param(k + "_threshold", name + " threshold", -60, 0, thresholds[b], "dB", Scale::Linear, 1));
        p.push_back(param(k + "_ratio", name + " ratio", 1, 20, 3, ":1", Scale::Log, 1));
        p.push_back(param(k + "_gain", name + " gain", -24, 24, 0, "dB", Scale::Linear, 1));
    }
    p.push_back(param("attack", "Attack", 0.1, 100, 8, "ms", Scale::Log, 1));
    p.push_back(param("release", "Release", 10, 1000, 150, "ms", Scale::Log));
    p.push_back(param("output", "Output", -24, 24, 0, "dB", Scale::Linear, 1));
    return p;
}

class MultibandCompressor : public Effect {
public:
    MultibandCompressor() : Effect("multiband_compressor", "Multi-band compressor", multibandParams()) {}
    int lowCross = key("low_cross"), highCross = key("high_cross"), attack = key("attack"), release = key("release"),
        output = key("output");
    int thresholds[3] = {key("low_threshold"), key("mid_threshold"), key("high_threshold")};
    int ratios[3] = {key("low_ratio"), key("mid_ratio"), key("high_ratio")};
    int bandGains[3] = {key("low_gain"), key("mid_gain"), key("high_gain")};
    Filters lowLp, lowHp, highLp, highHp, lowApLp, lowApHp;
    Envelope envelopes[3];
    double lastDb[3] = {0, 0, 0};
    std::atomic<double> reduction[3];
    Rows low, rest, band[3], apl, aph;
    std::vector<double> level, change;
    std::vector<float> curveFrames;

    void crossovers(double rate) {
        double lo = v(lowCross), hi = std::max(v(highCross), v(lowCross) * 1.5);
        Sos s[2];
        linkwitzRiley(Kind::Lowpass, lo, rate, s);
        lowLp.set(s, 2);
        linkwitzRiley(Kind::Highpass, lo, rate, s);
        lowHp.set(s, 2);
        linkwitzRiley(Kind::Lowpass, hi, rate, s);
        highLp.set(s, 2);
        lowApLp.set(s, 2);  // (the low band goes through the upper crossover's two halves as well: in phase)
        linkwitzRiley(Kind::Highpass, hi, rate, s);
        highHp.set(s, 2);
        lowApHp.set(s, 2);
    }
    void allocate(double, int maxBlock) override {
        for (Rows* r : {&low, &rest, &band[0], &band[1], &band[2], &apl, &aph}) r->allocate(maxBlock);
        level.assign(blocksFor(maxBlock), 0.0);
        change.assign(blocksFor(maxBlock), 0.0);
        curveFrames.assign(maxBlock, 0.0f);
    }
    void start() override {
        for (Filters* f : {&lowLp, &lowHp, &highLp, &highHp, &lowApLp, &lowApHp}) *f = Filters();
        crossovers(sr);
        for (int b = 0; b < 3; b++) {
            envelopes[b] = Envelope();
            lastDb[b] = 0;
            reduction[b] = 0;
        }
    }
    void changed() override { crossovers(sr); }
    void block(const float* const* x, const float* const*, float* const* y, int n) override {
        float* const* l = low.rows();
        float* const* r = rest.rows();
        float* const* a = apl.rows();
        float* const* b2 = aph.rows();
        lowLp.run(x, l, n);
        lowApLp.run(l, a, n);
        lowApHp.run(l, b2, n);
        float* const* bands[3] = {band[0].rows(), band[1].rows(), band[2].rows()};
        for (int c = 0; c < 2; c++)
            for (int i = 0; i < n; i++) bands[0][c][i] = a[c][i] + b2[c][i];
        lowHp.run(x, r, n);
        highLp.run(r, bands[1], n);
        highHp.run(r, bands[2], n);
        for (int c = 0; c < 2; c++) std::fill(y[c], y[c] + n, 0.0f);
        for (int k = 0; k < 3; k++) {
            int blocks = 0;
            double size = envelopes[k].follow(bands[k], n, v(attack), v(release), sr, false, level.data(), &blocks);
            double lowest = 0;
            for (int i = 0; i < blocks; i++) {
                change[i] = compression(level[i], v(thresholds[k]), v(ratios[k]), 6.0);
                lowest = i == 0 ? change[i] : std::min(lowest, change[i]);
            }
            perFrame(change.data(), blocks, size, n, lastDb[k], curveFrames.data());
            lastDb[k] = change[blocks - 1];
            reduction[k] = -lowest;
            for (int i = 0; i < n; i++) {
                float gain = (float)dbToGain((double)curveFrames[i] + v(bandGains[k]));
                for (int c = 0; c < 2; c++) y[c][i] += bands[k][c][i] * gain;
            }
        }
        float outGain = (float)dbToGain(v(output));
        for (int c = 0; c < 2; c++)
            for (int i = 0; i < n; i++) y[c][i] *= outGain;
    }
    std::vector<Meter> meters() const override {
        const char* names[3] = {"Low reduction", "Mid reduction", "High reduction"};
        std::vector<Meter> m;
        for (int b = 0; b < 3; b++) {
            double r = reduction[b].load();
            m.push_back({names[b], r / 24, dbText(r)});
        }
        return m;
    }
};

// --- Gate -------------------------------------------------------------------------------------------
// Lets the sound through while it is louder than the threshold, and turns it down by the range
// (80 dB: silence) while it is quieter, after holding open for the hold time: cuts the hiss and
// spill between notes and hits. It closes only once the level is the hysteresis below the
// threshold, so a level hovering there doesn't chatter. With Sidechain on, what is wired into its
// SC jack opens it.

class Gate : public Effect {
public:
    Gate()
        : Effect("gate", "Gate",
                 {param("threshold", "Threshold", -80, 0, -40, "dB", Scale::Linear, 1),
                  param("range", "Range", 0, 80, 80, "dB"),
                  param("attack", "Attack", 0.05, 50, 0.5, "ms", Scale::Log, 2),
                  param("hold", "Hold", 0, 500, 30, "ms"),
                  param("release", "Release", 5, 2000, 100, "ms", Scale::Log),
                  param("hysteresis", "Hysteresis", 0, 12, 3, "dB", Scale::Linear, 1),
                  toggle("sidechain", "Sidechain")},
                 true) {}
    int threshold = key("threshold"), range = key("range"), attack = key("attack"), hold = key("hold"),
        release = key("release"), hysteresis = key("hysteresis"), sideOn = key("sidechain");
    double gain = 0, held = 0;  // gain 0 (shut, down by the range) … 1 (open); seconds it stays open
    bool open = false;
    std::atomic<double> meterGain{0};
    std::atomic<bool> meterOpen{false};
    std::vector<double> gains;
    std::vector<float> curveFrames;

    void allocate(double, int maxBlock) override {
        gains.assign(blocksFor(maxBlock), 0.0);
        curveFrames.assign(maxBlock, 0.0f);
    }
    void start() override {
        gain = held = 0;
        open = false;
        meterGain = 0;
        meterOpen = false;
    }
    void block(const float* const* x, const float* const* side, float* const* y, int n) override {
        const float* const* detect = v(sideOn) >= 0.5 && side ? side : x;
        int blocks = std::max(1, n / ENVELOPE_BLOCK);
        int per = n >= ENVELOPE_BLOCK ? ENVELOPE_BLOCK : n;
        double size = (double)n / blocks;
        double a = timeCoeff(v(attack), sr, size), r = timeCoeff(v(release), sr, size), blockS = size / sr;
        double last = gain;
        for (int b = 0; b < blocks; b++) {
            double peak = 0;
            for (int i = b * per; i < b * per + per; i++)
                peak = std::max({peak, (double)std::fabs(detect[0][i]), (double)std::fabs(detect[1][i])});
            double level = gainToDb(peak);
            if (level > v(threshold)) {
                open = true;
                held = v(hold) * 0.001;
            } else if (open && level < v(threshold) - v(hysteresis)) {
                held -= blockS;
                if (held <= 0) open = false;
            }
            double target = open ? 1.0 : 0.0;
            gain = target + (target > gain ? a : r) * (gain - target);
            gains[b] = gain;
        }
        double floor = v(range) >= 79.9 ? 0.0 : std::pow(10.0, -v(range) / 20);
        perFrame(gains.data(), blocks, size, n, last, curveFrames.data());
        for (int i = 0; i < n; i++) {
            float factor = (float)(floor + (1 - floor) * curveFrames[i]);
            for (int c = 0; c < 2; c++) y[c][i] = x[c][i] * factor;
        }
        meterGain = gain;
        meterOpen = open;
    }
    std::vector<Meter> meters() const override {
        double g = meterGain.load();
        char buf[32];
        snprintf(buf, sizeof buf, "%.0f %%", g * 100);
        return {{meterOpen.load() ? "Open" : "Shut", g, buf}};
    }
};

// --- Limiter ----------------------------------------------------------------------------------------
// Keeps the sound under the ceiling, however loud it comes in (gain pushes it up first). It looks
// the look-ahead's time ahead (the track is that much late; delay compensation makes up for it) and
// turns down smoothly before each peak arrives, rather than clipping it, then back up at the
// release's speed. The gain needed for each frame is the lowest needed anywhere in the lookahead;
// that, averaged over the lookahead, falls smoothly and is still low enough when the peak comes. A
// last clip at the ceiling catches what is left (a release made faster mid-peak).
//
// A mastering maximiser's extras, each the old limiter at its default: Character (Clean; Auto
// release: it comes back up to where the gain has been lately, slowly after long loud passages and
// fast after lone peaks, as FabFilter Pro-L's and FFmpeg alimiter's; Soft clip: rounded off before
// the limiter), Stereo link (Unlinked: each side limited on its own) and Multi-band (the multi-band
// compressor's three bands, each limited on its own and added back up, then the full-band limiter:
// twice the look-ahead late).

constexpr double LOOKAHEAD_MS = 2.0, LONGEST_LOOKAHEAD_MS = 10.0;

// One look-ahead gain (a side's, both sides', a band's): gains[] for the frames `ahead` back
struct LookaheadGain {
    int ahead = 1;
    std::vector<float> peaks, needed, lowest, neededAll, lowestAll, smooth, gains;  // (needed, lowest: the last frames')
    std::vector<double> curveBlocks;
    double released = 1.0, lately = 1.0;  // the gain the release left; where it has been lately (auto release)

    // room for the longest look-ahead (main thread)
    void allocate(int longest, int maxBlock) {
        for (auto* values : {&needed, &lowest}) values->assign(longest, 1.0f);
        for (auto* values : {&neededAll, &lowestAll}) values->assign(longest + maxBlock, 1.0f);
        for (auto* values : {&peaks, &smooth, &gains}) values->assign(maxBlock, 1.0f);
        curveBlocks.assign(blocksFor(maxBlock), 1.0);
    }
    // nothing held, the look-ahead `frames` long
    void clear(int frames) {
        ahead = frames;
        std::fill(needed.begin(), needed.end(), 1.0f);
        std::fill(lowest.begin(), lowest.end(), 1.0f);
        released = lately = 1.0;
    }
    // peaks[] (n frames) → gains[]; returns the least
    float run(int n, float ceiling, double releaseMs, bool autoRelease, double sr) {
        int L = ahead;
        std::copy(needed.begin(), needed.begin() + L, neededAll.begin());
        for (int i = 0; i < n; i++) neededAll[L + i] = std::min(1.0f, ceiling / std::max(peaks[i], 1e-9f));
        std::copy(lowest.begin(), lowest.begin() + L - 1, lowestAll.begin());
        for (int i = 0; i < n; i++) {  // for the frame L back: the lowest of what is coming
            float m = neededAll[i];
            for (int k = 1; k <= L; k++) m = std::min(m, neededAll[i + k]);
            lowestAll[L - 1 + i] = m;
        }
        for (int i = 0; i < n; i++) {  // falls over the lookahead
            double sum = 0;
            for (int k = 0; k < L; k++) sum += lowestAll[i + k];
            smooth[i] = (float)(sum / L);
        }
        std::copy(neededAll.begin() + n, neededAll.begin() + n + L, needed.begin());
        if (L > 1) std::copy(lowestAll.begin() + n, lowestAll.begin() + n + L - 1, lowest.begin());
        int blocks = std::max(1, n / ENVELOPE_BLOCK);
        int per = n >= ENVELOPE_BLOCK ? ENVELOPE_BLOCK : n;
        double size = (double)n / blocks;
        double r = timeCoeff(releaseMs, sr, size), slow = timeCoeff(releaseMs * 10, sr, size);
        double g = released;
        for (int b = 0; b < blocks; b++) {
            double low = smooth[b * per];
            for (int i = b * per; i < b * per + per; i++) low = std::min(low, (double)smooth[i]);
            double toward = 1.0;
            if (autoRelease) toward = lately = low + slow * (lately - low);
            g = std::min(low, toward + r * (g - toward));  // down at once (it was eased already), up at the release's speed
            curveBlocks[b] = g;
        }
        perFrame(curveBlocks.data(), blocks, size, n, released, gains.data());
        released = curveBlocks[blocks - 1];
        float least = 1e30f;
        for (int i = 0; i < n; i++) {
            gains[i] = std::min(smooth[i], gains[i]);
            least = std::min(least, gains[i]);
        }
        return least;
    }
};

// Stereo frames held back (the look-ahead's delay)
struct HeldFrames {
    std::vector<std::array<float, 2>> audio, tail;  // the frames still held back
    // room for the longest look-ahead (main thread)
    void allocate(int longest) {
        audio.assign(longest, {0.0f, 0.0f});
        tail.assign(longest, {0.0f, 0.0f});
    }
    // nothing held
    void clear() { std::fill(audio.begin(), audio.end(), std::array<float, 2>{0.0f, 0.0f}); }
    // in → out (n frames, 2 rows, not the same), `frames` later
    void run(const float* const* in, float* const* out, int n, int frames) {
        for (int i = 0; i < n; i++)
            for (int c = 0; c < 2; c++) out[c][i] = i < frames ? audio[i][c] : in[c][i - frames];
        for (int k = 0; k < frames; k++)  // the last frames of (held back, then this block) for the next block
            for (int c = 0; c < 2; c++) tail[k][c] = n + k < frames ? audio[n + k][c] : in[c][n + k - frames];
        audio.swap(tail);
    }
};

// The multi-band compressor's split in three (Linkwitz-Riley crossovers that add back up flat)
struct ThreeBands {
    Filters lowLp, lowHp, highLp, highHp, lowApLp, lowApHp;
    Rows low, rest, apl, aph, band[3];
    // (main thread)
    void allocate(int maxBlock) {
        for (Rows* r : {&low, &rest, &apl, &aph, &band[0], &band[1], &band[2]}) r->allocate(maxBlock);
    }
    // the crossovers at these frequencies (the filters' state kept, unless `fresh`)
    void set(double lowHz, double highHz, double rate, bool fresh) {
        if (fresh)
            for (Filters* f : {&lowLp, &lowHp, &highLp, &highHp, &lowApLp, &lowApHp}) *f = Filters();
        double hi = std::max(highHz, lowHz * 1.5);
        Sos s[2];
        linkwitzRiley(Kind::Lowpass, lowHz, rate, s);
        lowLp.set(s, 2);
        linkwitzRiley(Kind::Highpass, lowHz, rate, s);
        lowHp.set(s, 2);
        linkwitzRiley(Kind::Lowpass, hi, rate, s);
        highLp.set(s, 2);
        lowApLp.set(s, 2);  // (the low band goes through the upper crossover's two halves as well: in phase)
        linkwitzRiley(Kind::Highpass, hi, rate, s);
        highHp.set(s, 2);
        lowApHp.set(s, 2);
    }
    // x → band[0…2]
    void split(const float* const* x, int n) {
        lowLp.run(x, low.rows(), n);
        lowApLp.run(low.rows(), apl.rows(), n);
        lowApHp.run(low.rows(), aph.rows(), n);
        for (int c = 0; c < 2; c++)
            for (int i = 0; i < n; i++) band[0].rows()[c][i] = apl.rows()[c][i] + aph.rows()[c][i];
        lowHp.run(x, rest.rows(), n);
        highLp.run(rest.rows(), band[1].rows(), n);
        highHp.run(rest.rows(), band[2].rows(), n);
    }
};

// soft clip: as it was up to half the ceiling, then rounded off towards twice it
float softClip(float sample, float ceiling) {
    float knee = ceiling * 0.5f, span = ceiling * 1.5f, over = std::fabs(sample) - knee;
    return over <= 0 ? sample : std::copysign(knee + span * std::tanh(over / span), sample);
}

class Limiter : public Effect {
public:
    Limiter()
        : Effect("limiter", "Limiter",
                 {param("gain", "Gain", 0, 24, 0, "dB", Scale::Linear, 1),
                  param("ceiling", "Ceiling", -12, 0, -0.3, "dB", Scale::Linear, 1),
                  param("release", "Release", 1, 1000, 60, "ms", Scale::Log),
                  param("lookahead", "Look-ahead", 0.5, LONGEST_LOOKAHEAD_MS, LOOKAHEAD_MS, "ms", Scale::Linear, 1),
                  choice("character", "Character", {"Clean", "Auto release", "Soft clip"}),
                  choice("link", "Stereo link", {"Linked", "Unlinked"}),
                  toggle("multiband", "Multi-band"),
                  param("low_cross", "Low / mid", 40, 1000, 200, "Hz", Scale::Log),
                  param("high_cross", "Mid / high", 1000, 12000, 3000, "Hz", Scale::Log)}) {}
    int gainDb = key("gain"), ceilingDb = key("ceiling"), release = key("release"), lookahead = key("lookahead"),
        character = key("character"), link = key("link"), multiband = key("multiband"), lowCross = key("low_cross"),
        highCross = key("high_cross");
    int ahead = 1;
    bool bandsOn = false;
    LookaheadGain sides[2], bandGains[3];  // (linked: sides[0] for both)
    HeldFrames held, bandHeld[3];
    ThreeBands bands;
    Rows boosted, delayed;
    std::atomic<double> reduction{0};

    // the look-ahead in frames, as set
    int aheadFrames() const { return std::max(1, (int)roundEven(v(lookahead) * 0.001 * sr)); }
    void allocate(double rate, int maxBlock) override {
        int longest = std::max(1, (int)roundEven(LONGEST_LOOKAHEAD_MS * 0.001 * rate));
        for (auto* lane : {&sides[0], &sides[1], &bandGains[0], &bandGains[1], &bandGains[2]}) lane->allocate(longest, maxBlock);
        for (auto* frames : {&held, &bandHeld[0], &bandHeld[1], &bandHeld[2]}) frames->allocate(longest);
        bands.allocate(maxBlock);
        boosted.allocate(maxBlock);
        delayed.allocate(maxBlock);
    }
    void start() override {
        ahead = aheadFrames();
        bandsOn = v(multiband) >= 0.5;
        for (auto* lane : {&sides[0], &sides[1], &bandGains[0], &bandGains[1], &bandGains[2]}) lane->clear(ahead);
        for (auto* frames : {&held, &bandHeld[0], &bandHeld[1], &bandHeld[2]}) frames->clear();
        bands.set(v(lowCross), v(highCross), sr, true);
        reduction = 0;
    }
    void changed() override {
        if (aheadFrames() != ahead || (v(multiband) >= 0.5) != bandsOn) start();  // (what it held no longer fits)
        bands.set(v(lowCross), v(highCross), sr, false);
    }
    int effectLatency() const override { return aheadFrames() * (v(multiband) >= 0.5 ? 2 : 1); }
    void block(const float* const* x, const float* const*, float* const* y, int n) override {
        float ceiling = (float)dbToGain(v(ceilingDb));
        float boost = (float)dbToGain(v(gainDb));
        bool softClipping = (int)v(character) == 2, autoRelease = (int)v(character) == 1, unlinked = v(link) >= 0.5;
        float* const* in = boosted.rows();
        float* const* late = delayed.rows();
        for (int c = 0; c < 2; c++)
            for (int i = 0; i < n; i++) in[c][i] = softClipping ? softClip(x[c][i] * boost, ceiling) : x[c][i] * boost;
        if (bandsOn) {  // each band limited on its own, added back up into `in`
            bands.split(in, n);
            for (int k = 0; k < 3; k++) {
                float* const* band = bands.band[k].rows();
                for (int i = 0; i < n; i++) bandGains[k].peaks[i] = std::max(std::fabs(band[0][i]), std::fabs(band[1][i]));
                bandGains[k].run(n, ceiling, v(release), autoRelease, sr);
                bandHeld[k].run(band, late, n, ahead);
                for (int c = 0; c < 2; c++)
                    for (int i = 0; i < n; i++) in[c][i] = (k ? in[c][i] : 0.0f) + late[c][i] * bandGains[k].gains[i];
            }
        }
        float least = 1e30f;
        for (int s = 0; s < (unlinked ? 2 : 1); s++) {
            for (int i = 0; i < n; i++)
                sides[s].peaks[i] = unlinked ? std::fabs(in[s][i]) : std::max(std::fabs(in[0][i]), std::fabs(in[1][i]));
            least = std::min(least, sides[s].run(n, ceiling, v(release), autoRelease, sr));
        }
        held.run(in, late, n, ahead);
        for (int c = 0; c < 2; c++)
            for (int i = 0; i < n; i++)
                y[c][i] = std::min(ceiling, std::max(-ceiling, late[c][i] * sides[unlinked ? c : 0].gains[i]));
        reduction = -gainToDb(least);
    }
    std::vector<Meter> meters() const override {
        double r = reduction.load();
        return {{"Gain reduction", r / 24, dbText(r)}};
    }
};

}  // namespace

std::unique_ptr<Effect> makeCompressor() { return std::make_unique<Compressor>(); }
std::unique_ptr<Effect> makeMultibandCompressor() { return std::make_unique<MultibandCompressor>(); }
std::unique_ptr<Effect> makeGate() { return std::make_unique<Gate>(); }
std::unique_ptr<Effect> makeLimiter() { return std::make_unique<Limiter>(); }

}  // namespace effects
