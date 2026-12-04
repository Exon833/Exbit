// The EQs.
//
// EQ (effects/eq.py, its twin in native/effects.cpp): a low cut, a low shelf, a mid peak, a high
// shelf and a high cut, each a second-order filter (RBJ's cookbook). The window draws the response.
// Low cut at its lowest (10 Hz) and high cut at its highest (22 kHz) are off.
//
// Parametric EQ (FL Studio's Parametric EQ 2, Ableton's EQ Eight): eight bands, each off or on, each a
// bell, a low or high shelf, a low or high cut (12, 24, 36 or 48 dB an octave: Butterworth sections
// in a row; at 12 its width is a resonance), a notch or a band-pass, on both sides, the middle, the
// sides, the left or the right only. Its window draws the bands' nodes on the curve: drag one (its
// frequency and gain), the wheel over it (its width), double-click elsewhere for a new band there.
//
// Behind the response either window shows what the EQ hears (its analyzer): the spectrum of the sound
// going in ("Pre") or coming out ("Post"), on the same frequency scale, rising at once and falling
// back slowly. The audio thread only copies the sound for it (effects/tap.h) while the window looks;
// the FFT (audio/scope.h's Spectrum, as the master scope's) runs on the window's thread as it repaints.
#include <algorithm>
#include <atomic>
#include <cstdio>

#include "audio/scope.h"
#include "effects/builtin.h"
#include "effects/tap.h"

namespace effects {

double eqX(double freq) { return std::log(freq / EQ_LOW) / std::log(EQ_HIGH / EQ_LOW); }

namespace {

// An EQ with an analyzer behind its curve (±24 dB fills the curve's height)
class AnalyzedEq : public Effect {
public:
    AnalyzedEq(const std::string& id, const std::string& name, std::vector<Param> params)
        : Effect(id, name, std::move(params)) {
        curveYGrid = {{0.0, "0 dB"}, {0.5, "+12"}, {-0.5, "−12"}};
        curveXGrid = {{eqX(100), "100"}, {eqX(1000), "1k"}, {eqX(10000), "10k"}};
    }

    enum Listen { OFF, PRE, POST };
    std::atomic<int> listen{POST};
    SoundTap tap;
    // (the window's thread)
    scope::Spectrum spectrum;
    std::vector<float> heard;

    // its FFT: about 85 ms of sound (4096 points at 48 kHz)
    static size_t fftSize(double rate) {
        size_t n = 1024;
        while ((double)n < rate / 12) n <<= 1;
        return n;
    }
    void allocate(double rate, int) override { tap.allocate(fftSize(rate), rate); }
    // the sound for the analyzer, before (x) or after (y) the EQ, as it listens
    void listenTo(const float* const* sound, int n, Listen where) {
        if (listen.load(std::memory_order_relaxed) == where) tap.write(sound, n);
    }

    std::vector<std::string> analyzerChoices() const override { return {"Off", "Pre", "Post"}; }
    int analyzerChoice() const override { return listen.load(std::memory_order_relaxed); }
    void setAnalyzerChoice(int choice) override {
        listen.store(std::clamp(choice, (int)OFF, (int)POST), std::memory_order_relaxed);
        spectrum.reset();
    }
    // the levels -90…+12 dB as y -1…1 (room above 0 dB for the tilt), tilted 4.5 dB per octave
    // about 1 kHz (music then looks about flat), at bands spread as the curve's x (EQ_LOW…EQ_HIGH,
    // by frequency's logarithm)
    bool analyzer(int count, double dt, std::vector<CurvePoint>& out) override {
        out.clear();
        if (listen.load(std::memory_order_relaxed) == OFF || count <= 0 || !tap.size()) return false;
        heard.resize(tap.size());
        tap.read(heard.data(), heard.size());
        scope::SpectrumSettings settings;
        settings.fftSize = (int)tap.size();
        settings.fall = ANALYZER_FALL;
        settings.slope = 4.5;
        settings.floorDb = ANALYZER_FLOOR;
        spectrum.analyse(heard.data(), heard.size(), (int)sr, settings, count, dt);
        const auto& levels = spectrum.levels();
        auto power = [&](int b) {
            return std::pow(10.0, levels[(size_t)std::clamp(b, 0, (int)levels.size() - 1)] / 10);
        };
        for (int b = 0; b < (int)levels.size(); b++) {
            // (smoothed: a band's narrow dips filled from its neighbours', its peaks kept)
            double around = 10 * std::log10(0.25 * power(b - 1) + 0.5 * power(b) + 0.25 * power(b + 1));
            double level = std::max((double)levels[(size_t)b], around);
            double y = -1 + 2 * (level - ANALYZER_FLOOR) / (ANALYZER_TOP - ANALYZER_FLOOR);
            out.push_back({eqX(spectrum.bandHz(b)), std::clamp(y, -1.0, 1.0)});
        }
        return !out.empty();
    }
    static constexpr double ANALYZER_FLOOR = -90, ANALYZER_TOP = 12, ANALYZER_FALL = 24;  // dB, dB, dB per second

    bool hasCurve() const override { return true; }
    // the response of these sections and output gain as 200 points, 20 Hz…20 kHz
    std::vector<CurvePoint> responseCurve(const Sos* sections, int count, double outputDb) const {
        std::vector<CurvePoint> points;
        for (int i = 0; i < 200; i++) {
            double x = i / 199.0;
            double f = std::min(EQ_LOW * std::pow(EQ_HIGH / EQ_LOW, x), sr * 0.499);
            double db = 20 * std::log10(std::max(magnitude(sections, count, f, sr), 1e-6)) + outputDb;
            points.push_back({x, db / 24});
        }
        return points;
    }
};

// --- EQ ---------------------------------------------------------------------------------------------

class EQ : public AnalyzedEq {
public:
    EQ()
        : AnalyzedEq("eq", "EQ",
                     {param("low_cut", "Low cut", 10, 1000, 10, "Hz", Scale::Log),
                      param("low_freq", "Low shelf", 30, 500, 100, "Hz", Scale::Log),
                      param("low_gain", "Low shelf gain", -18, 18, 0, "dB", Scale::Linear, 1),
                      param("mid_freq", "Mid", 100, 10000, 1000, "Hz", Scale::Log),
                      param("mid_gain", "Mid gain", -18, 18, 0, "dB", Scale::Linear, 1),
                      param("mid_q", "Mid width (Q)", 0.3, 8, 0.9, "", Scale::Log, 2),
                      param("high_freq", "High shelf", 1000, 16000, 6000, "Hz", Scale::Log),
                      param("high_gain", "High shelf gain", -18, 18, 0, "dB", Scale::Linear, 1),
                      param("high_cut", "High cut", 1000, 22000, 22000, "Hz", Scale::Log),
                      param("output", "Output", -24, 24, 0, "dB", Scale::Linear, 1)}) {}

    int lowCut = key("low_cut"), lowFreq = key("low_freq"), lowGain = key("low_gain"), midFreq = key("mid_freq"),
        midGain = key("mid_gain"), midQ = key("mid_q"), highFreq = key("high_freq"), highGain = key("high_gain"),
        highCut = key("high_cut"), output = key("output");
    Filters filters;
    double gain = 1.0;

    void sections(double rate, Sos out[5]) const {
        Sos flat = biquad(Kind::Flat, 0, rate);
        out[0] = v(lowCut) > 10.5 ? biquad(Kind::Highpass, v(lowCut), rate) : flat;
        out[1] = v(lowGain) != 0 ? biquad(Kind::Lowshelf, v(lowFreq), rate, 0.707, v(lowGain)) : flat;
        out[2] = v(midGain) != 0 ? biquad(Kind::Peak, v(midFreq), rate, v(midQ), v(midGain)) : flat;
        out[3] = v(highGain) != 0 ? biquad(Kind::Highshelf, v(highFreq), rate, 0.707, v(highGain)) : flat;
        out[4] = v(highCut) < std::min(21500.0, rate * 0.45) ? biquad(Kind::Lowpass, v(highCut), rate) : flat;
    }
    void start() override {
        Sos s[5];
        sections(sr, s);
        filters = Filters();
        filters.set(s, 5);
        gain = 1.0;
    }
    void changed() override {
        Sos s[5];
        sections(sr, s);
        filters.set(s, 5);  // (always five sections: the filters keep their state)
        gain = dbToGain(v(output));
    }
    void block(const float* const* x, const float* const*, float* const* y, int n) override {
        listenTo(x, n, PRE);
        filters.run(x, y, n);
        for (int c = 0; c < 2; c++)
            for (int i = 0; i < n; i++) y[c][i] = (float)(y[c][i] * gain);
        listenTo(y, n, POST);
    }
    std::vector<CurvePoint> curve() const override {
        Sos s[5];
        sections(sr, s);
        return responseCurve(s, 5, v(output));
    }
    // a node per band at (its frequency, its gain), the output added as the curve has it; the cuts on the 0 dB line,
    // and only while on
    std::vector<CurveMark> curveMarks() const override {
        struct Band { const char* name; const char* freq; const char* gain; bool on; };
        const Band bands[5] = {{"Low cut", "low_cut", nullptr, value("low_cut") > 10},
                               {"Low shelf", "low_freq", "low_gain", true},
                               {"Mid", "mid_freq", "mid_gain", true},
                               {"High shelf", "high_freq", "high_gain", true},
                               {"High cut", "high_cut", nullptr, value("high_cut") < 22000}};
        std::vector<CurveMark> marks;
        for (int b = 0; b < 5; b++) {
            if (!bands[b].on) continue;
            double hz = value(bands[b].freq), db = bands[b].gain ? value(bands[b].gain) : 0;
            char text[64];
            snprintf(text, sizeof text, "%s %.0f Hz %+.1f dB", bands[b].name, hz, db);
            marks.push_back({std::clamp(eqX(hz), 0.0, 1.0), std::clamp((db + v(output)) / 24, -1.0, 1.0), b, text});
        }
        return marks;
    }
};

// --- Parametric EQ ----------------------------------------------------------------------------------

constexpr int BANDS = 8;
constexpr int MOST_SECTIONS = 4;  // (a 48 dB-an-octave cut)
enum BandType { BELL, LOW_SHELF, HIGH_SHELF, LOW_CUT, HIGH_CUT, NOTCH, BAND_PASS };
enum BandChannel { STEREO, MID, SIDE, LEFT, RIGHT };

// one band's parameters: "b3_on", "b3_type"… in the group "Band 3"
std::vector<Param> bandParams(int band) {
    static const double FREQUENCIES[BANDS] = {30, 120, 400, 1000, 2500, 5000, 10000, 18000};
    std::string key = "b" + std::to_string(band + 1) + "_", name = "Band " + std::to_string(band + 1);
    int type = band == 0 ? LOW_CUT : band == BANDS - 1 ? HIGH_CUT : BELL;
    std::vector<Param> params = {
        toggle(key + "on", name + " on"),
        choice(key + "type", name + " type", {"Bell", "Low shelf", "High shelf", "Low cut", "High cut", "Notch", "Band-pass"},
               type),
        param(key + "freq", name + " frequency", EQ_LOW, EQ_HIGH, FREQUENCIES[band], "Hz", Scale::Log),
        param(key + "gain", name + " gain", -24, 24, 0, "dB", Scale::Linear, 1),
        param(key + "q", name + " width (Q)", 0.1, 18, 1, "", Scale::Log, 2),
        choice(key + "slope", name + " slope", {"12 dB/oct", "24 dB/oct", "36 dB/oct", "48 dB/oct"}, 1),
        choice(key + "channel", name + " channel", {"Stereo", "Mid", "Side", "Left", "Right"}),
    };
    for (auto& p : params) p.group = name;
    return params;
}

std::vector<Param> parametricParams() {
    std::vector<Param> params;
    for (int b = 0; b < BANDS; b++)
        for (auto& p : bandParams(b)) params.push_back(p);
    params.push_back(param("output", "Output", -24, 24, 0, "dB", Scale::Linear, 1));
    return params;
}

class ParametricEq : public AnalyzedEq {
public:
    ParametricEq() : AnalyzedEq("parametric_eq", "Parametric EQ", parametricParams()) {}

    static constexpr int PER_BAND = 7;  // (on, type, freq, gain, q, slope, channel)
    int output = key("output");
    int at(int band, int field) const { return band * PER_BAND + field; }
    bool on(int band) const { return v(at(band, 0)) >= 0.5; }
    int type(int band) const { return std::clamp((int)std::lround(v(at(band, 1))), 0, (int)BAND_PASS); }

    // (the audio thread's) each band's sections and their state: per section z0, z1 of each side
    struct Band {
        bool on = false;
        int channel = STEREO, count = 0;
        Sos sections[MOST_SECTIONS];
        double state[MOST_SECTIONS][2][2] = {};
    };
    Band bands[BANDS];
    double gain = 1.0;

    // a band's sections at this rate (count: how many)
    void sectionsOf(int band, double rate, Sos out[MOST_SECTIONS], int& count) const {
        double freq = v(at(band, 2)), gainDb = v(at(band, 3)), q = v(at(band, 4));
        int t = type(band);
        count = 1;
        if (t == LOW_CUT || t == HIGH_CUT) {
            Kind kind = t == LOW_CUT ? Kind::Highpass : Kind::Lowpass;
            int order = 2 * (std::clamp((int)std::lround(v(at(band, 5))), 0, 3) + 1);
            if (order == 2) {  // (12 dB an octave: its width is a resonance)
                out[0] = biquad(kind, freq, rate, q);
                return;
            }
            count = order / 2;  // (Butterworth: the poles' Qs, 1 / (2 cos(π (2k − 1) / 2n)))
            for (int k = 0; k < count; k++) out[k] = biquad(kind, freq, rate, 1 / (2 * std::cos(PI * (2 * k + 1) / (2.0 * order))));
            return;
        }
        static const Kind KINDS[] = {Kind::Peak, Kind::Lowshelf, Kind::Highshelf, Kind::Flat, Kind::Flat, Kind::Notch, Kind::Bandpass};
        out[0] = biquad(KINDS[t], freq, rate, q, gainDb);
    }

    void start() override {
        for (auto& b : bands) b = Band();
        changed();
    }
    void changed() override {
        for (int b = 0; b < BANDS; b++) {
            Band& band = bands[b];
            int count = 0;
            sectionsOf(b, sr, band.sections, count);
            bool nowOn = on(b);
            if (count != band.count || (nowOn && !band.on))  // (a new shape, or turned on: from silence)
                std::fill(&band.state[0][0][0], &band.state[0][0][0] + MOST_SECTIONS * 4, 0.0);
            band.count = count;
            band.on = nowOn;
            band.channel = std::clamp((int)std::lround(v(at(b, 6))), 0, (int)RIGHT);
        }
        gain = dbToGain(v(output));
    }
    // a band's sections over one row of sound, in place (transposed direct form II)
    static void filterRow(Band& band, int side, float* row, int n) {
        for (int s = 0; s < band.count; s++) {
            const Sos& c = band.sections[s];
            double z0 = band.state[s][side][0], z1 = band.state[s][side][1];
            for (int i = 0; i < n; i++) {
                double in = row[i], out = c[0] * in + z0;
                z0 = c[1] * in - c[4] * out + z1;
                z1 = c[2] * in - c[5] * out;
                row[i] = (float)out;
            }
            band.state[s][side][0] = z0;
            band.state[s][side][1] = z1;
        }
    }
    // left and right as middle and side, or back (the same sums: middle = (l + r) / 2, l = m + s)
    static void midSide(float* const* y, int n, bool toMidSide) {
        for (int i = 0; i < n; i++) {
            double a = y[0][i], b = y[1][i];
            y[0][i] = (float)(toMidSide ? (a + b) / 2 : a + b);
            y[1][i] = (float)(toMidSide ? (a - b) / 2 : a - b);
        }
    }
    void block(const float* const* x, const float* const*, float* const* y, int n) override {
        listenTo(x, n, PRE);
        for (int c = 0; c < 2; c++) std::copy(x[c], x[c] + n, y[c]);
        for (auto& band : bands) {
            if (!band.on) continue;
            bool split = band.channel == MID || band.channel == SIDE;
            if (split) midSide(y, n, true);
            if (band.channel == STEREO || band.channel == MID || band.channel == LEFT) filterRow(band, 0, y[0], n);
            if (band.channel == STEREO || band.channel == SIDE || band.channel == RIGHT) filterRow(band, 1, y[1], n);
            if (split) midSide(y, n, false);
        }
        if (gain != 1.0)
            for (int c = 0; c < 2; c++)
                for (int i = 0; i < n; i++) y[c][i] = (float)(y[c][i] * gain);
        listenTo(y, n, POST);
    }

    // (the window's thread) the bands that are on, together
    std::vector<CurvePoint> curve() const override {
        Sos all[BANDS * MOST_SECTIONS];
        int total = 0;
        for (int b = 0; b < BANDS; b++) {
            int count = 0;
            if (on(b)) sectionsOf(b, sr, all + total, count);
            total += count;
        }
        return responseCurve(all, total, v(output));
    }
    std::vector<CurveHandle> curveHandles() const override {
        std::vector<CurveHandle> handles;
        for (int b = 0; b < BANDS; b++) {
            CurveHandle h;
            int t = type(b);
            bool hasGain = t == BELL || t == LOW_SHELF || t == HIGH_SHELF;
            h.x = eqX(v(at(b, 2)));
            h.y = hasGain ? v(at(b, 3)) / 24 : 0;
            h.on = on(b);
            h.xParam = at(b, 2);
            h.yParam = hasGain ? at(b, 3) : -1;
            h.widthParam = at(b, 4);
            h.onParam = at(b, 0);
            h.label = std::to_string(b + 1);
            handles.push_back(h);
        }
        return handles;
    }
};

}  // namespace

std::unique_ptr<Effect> makeEq() { return std::make_unique<EQ>(); }
std::unique_ptr<Effect> makeParametricEq() { return std::make_unique<ParametricEq>(); }

}  // namespace effects
