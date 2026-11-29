// The built-in synth's sound (synth_patch.h SOUND): voices rendered ahead of time.
//
// A VOICE is one note, or a run of notes played by one voice: a sliding note taking over the note before
// (note_props::slides, poly), or in mono every note overlapping the one before (legato: no new attack). Its
// envelopes start with its first note and let go after its last; its pitch, level and pan glide from note to
// note. In mono a voice is cut off (in CUT_FADE frames) where the next one begins.
//
// Per voice: unison copies of both oscillators (each with its own start phase, detune and place in the
// stereo field), noise, a state-variable filter per channel, Env 1 on the level. Modulation (Env 1, Env 2,
// the LFO onto the knobs; drift; glide) is worked out every CONTROL frames; the oscillators, filter and
// Env 1 every frame.
#include <algorithm>
#include <cmath>
#include <numeric>

#include "audio/fft.h"
#include "audio/synth_patch.h"
#include "audio/synth/colored_noise.h"
#include "audio/synth/custom_wavetable.h"
#include "audio/synth/sample_oscillator.h"
#include "audio/synth/envelope.h"
#include "audio/synth/filter_unit.h"
#include "audio/synth/lfo.h"
#include "audio/synth/lfo_line_shape.h"
#include "audio/synth/live_synth.h"
#include "audio/synth/oversampling.h"
#include "audio/synth/random.h"
#include "audio/synth/unison_stack.h"
#include "audio/synth/tuning.h"
#include "audio/synth/wavetable.h"
#include "audio/workers.h"
#include "effects/effect.h"
#include "core/util.h"

namespace subsynth {

namespace {

constexpr double PI = 3.14159265358979323846;
constexpr int CUT_FADE = 64;          // frames a mono voice fades out over where the next begins
constexpr double ENV_SHAPE = 5.0;     // decay and release: exponential, e^-5 (under 1 %) at their time
constexpr double FILTER_ENV_OCT = 6;  // the filter's Env 2 amount at 100 %: octaves
constexpr double DRIFT_CENTS = 18;    // drift at 100 %: the slow pitch wander's reach…
constexpr double DRIFT_OCT = 0.4;     // …the cutoff's…
constexpr double DRIFT_STATIC = 6;    // …and each unison voice's own fixed detune (cents)
constexpr int SPECTRAL_BLOCK = 256;   // frames between a spectral oscillator's new cycles (crossfaded across)
constexpr double FM_DEPTH = 2.0;      // FM at full warp amount: the phase moved this many cycles at full level

// [0, 1), and the state stepped on (synth/random.h)
inline double unit(uint64_t& state) { return unitRandom(state); }

// PolyBLEP: the band-limited step's residual around a wrap at t = 0 (t: the phase 0…1, dt: per frame)
inline double blep(double t, double dt) {
    if (t < dt) {
        t /= dt;
        return t + t - t * t - 1;
    }
    if (t > 1 - dt) {
        t = (t - 1) / dt;
        return t * t + t + t + 1;
    }
    return 0;
}
// PolyBLAMP: the band-limited ramp's residual (the integral of blep, in frames) around a corner at t = 0
inline double blamp(double t, double dt) {
    if (t < dt) {
        double x = 1 - t / dt;
        return x * x * x / 3;
    }
    if (t > 1 - dt) {
        double x = 1 + (t - 1) / dt;
        return x * x * x / 3;
    }
    return 0;
}
inline double wrap(double p) { return p - std::floor(p); }

// A DRAWN WAVE as Osc 1 plays it for one voice: TABLE frames of one cycle, its harmonics above `fMax`'s Nyquist
// (and its DC) taken away, so no partial folds back however sharp the drawing (an FFT of the drawn points joined
// by straight lines; the bins kept, transformed back), then scaled to peak where the drawing peaks. Built for the voice's highest pitch: lower notes of a
// sliding run keep the same top harmonic, never one past Nyquist.
constexpr int TABLE = 2048;
constexpr int DRAWN = -1;  // (oscillate's wave for it)
// (into out, TABLE + 1 values, and x its FFT's room: both reused, so a live voice allocates nothing)
void drawnTableInto(const std::vector<float>& drawn, double fMax, int sr, std::vector<float>& out,
                    std::vector<fft::cd>& x) {
    x.resize((size_t)TABLE);  // (reserved: no allocation once it has its room)
    const size_t n = drawn.size();
    for (int i = 0; i < TABLE; i++) {
        double at = (double)i * n / TABLE;
        size_t a = (size_t)at % n, b = (a + 1) % n;
        x[(size_t)i] = drawn[a] + (drawn[b] - drawn[a]) * (at - std::floor(at));
    }
    static const fft::Plan plan(TABLE);  // (const after it is made: shared by the workers)
    plan.forward(x.data());
    int keep = std::clamp((int)std::floor(0.5 * sr / std::max(1.0, fMax)), 1, TABLE / 2 - 1);
    x[0] = 0;
    for (int k = keep + 1; k <= TABLE - keep - 1; k++) x[(size_t)k] = 0;
    plan.inverse(x.data());
    // scaled back to the drawing's own peak (taking the DC away, or the harmonics past Nyquist, moves it): drawn to
    // the very top, it peaks at full scale
    double drawnPeak = 0, peak = 0;
    for (float v : drawn) drawnPeak = std::max(drawnPeak, (double)std::fabs(v));
    for (int i = 0; i < TABLE; i++) peak = std::max(peak, std::fabs(x[(size_t)i].real() / TABLE));
    double scale = peak > 1e-9 ? drawnPeak / peak : 0.0;  // (a flat line: silence)
    out.resize((size_t)TABLE + 1);  // (one more: the first again, for interpolating at the end)
    for (int i = 0; i < TABLE; i++) out[(size_t)i] = (float)(x[(size_t)i].real() / TABLE * scale);
    out[TABLE] = out[0];
}

// n frames of a wave into out (added at `gain`), its phase stepped on; `table`: a DRAWN wave's (drawnTable)
void oscillate(int wave, double& phase, double dt, double width, float gainL, float gainR, float* l, float* r, int n,
               const float* table = nullptr) {
    double p = phase;
    for (int i = 0; i < n; i++) {
        double v;
        switch (wave) {
        case DRAWN: {
            double at = p * TABLE;
            int k = (int)at;
            v = table[k] + (table[k + 1] - table[k]) * (at - k);
            break;
        }
        case SINE: v = std::sin(2 * PI * p); break;
        case TRIANGLE: {
            v = p < 0.5 ? 4 * p - 1 : 3 - 4 * p;
            v += 4 * dt * (blamp(p, dt) - blamp(wrap(p + 0.5), dt));  // (its corners at 0 and ½)
            break;
        }
        case SAW: v = 2 * p - 1 - blep(p, dt); break;
        default: {  // pulse: up at 0, down at `width`; its DC taken away
            v = (p < width ? 1.0 : -1.0) + blep(p, dt) - blep(wrap(p - width + 1), dt) - (2 * width - 1);
            break;
        }
        }
        l[i] += (float)(v * gainL);
        r[i] += (float)(v * gainR);
        p += dt;
        if (p >= 1) p -= 1;
    }
    phase = p;
}

struct Part {
    int64_t at;        // frames into the voice
    double pitch, gain, pan;
    double glideS;     // how long it glides from the pitch before (0: at once)
};
struct Voice {
    std::vector<Part> parts;
    int64_t start = 0;    // its first frame in the output
    int64_t gate = 1;     // frames held (then it lets go)
    int64_t cut = -1;     // a mono voice: frames until the next voice (-1: none)
    double fromPitch = 0; // the pitch its first part glides from
    double startS = 0;    // where it starts (s): a free-running LFO's phase
    uint64_t seed = 0;
};

// the pitch a note plays: its key's in the patch's tuning (NaN: the tuning gives that key none), and its own cents
double heardPitch(const Patch& P, const Note& n) {
    return (P.tuning ? tunedPitch(*P.tuning, (int)std::lround(n.pitch)) + (n.pitch - std::lround(n.pitch)) : n.pitch) +
           n.fine / 100;
}

// an oscillator's per-voice state: the unison voices' phases, and (the spectral path: wavetables, warps, morphs) the
// band-limited cycle playing now and the one before it, crossfaded across each SPECTRAL_BLOCK
struct OscState {
    double phase[MAX_UNISON] = {};
    bool spectral = false;     // played from cycles (else the PolyBLEP shapes, as ever)
    bool modulates = false;    // another oscillator's FM or RM reads it (its mono output kept: `mono`)
    bool cycleReady = false;   // (a cycle made since the voice started)
    std::vector<float> cycle, previous;
    wavetable::Spectrum spectrum;
    float mono[CONTROL] = {};  // its last block, mono, at full level (what FM and RM read, whatever its own level)
};

// the cents an oscillator's unison voice u (of n) is detuned by: the spread, its voices placed along the curve
double unisonCents(const double* val, int u, int n) {
    if (n <= 1) return 0.0;
    double place = 2.0 * u / (n - 1) - 1;
    if (val[UNISON_SHAPE] != 0) place = (place < 0 ? -1 : 1) * std::pow(std::fabs(place), std::pow(4.0, val[UNISON_SHAPE]));
    return val[SPREAD] * place;
}

// how far along a glide is at `along` 0…1 of its time, bent by the patch's glide curve (-1…1: 0 straight; > 0 slow
// then fast, < 0 fast then slow)
double glideShape(double along, double curve) {
    double p = 6 * curve;
    return (std::exp(p * along) - 1) / (std::exp(p) - 1);
}

constexpr int64_t NEVER = INT64_MAX / 4;  // a gate not known yet (a note still held, played live)
constexpr int MAX_PARTS = 64;
constexpr int TIMBRE_CC = 74;             // MPE's third dimension (timbre): control change 74             // a voice's notes kept at once (a long legato run: its oldest dropped)

// A VOICE, worked out a CONTROL step at a time from its own start (the same steps however its frames are asked
// for: offline all at once, live a block at a time). What comes from the patch (derive) is worked out again
// whenever the patch is another one, so a knob turned while it sounds is heard in it; its phases, envelopes, LFOs,
// filters and randomness carry on. Its gate and cut: known ahead (offline) or set when they happen (live).
struct SynthVoice {
    Voice v;                     // its notes (parts), gate (NEVER while held), cut, the pitch it glides from, seed
    int key = -1;                // (live) the key its latest note plays: the one that lets it go
    int channel = -1;            // (live, MPE) the member channel its latest note came on (-1: none of its own)
    double note[3] = {0, 0, 0.5};  // (live, MPE) its own bend (semitones), pressure and timbre (at rest: 0.5)
    int sr = 48000;
    double beatS = 0.5;
    int64_t length = NEVER;      // frames it lasts (known once its gate is)
    int64_t i0 = 0;              // its next step's first frame
    int64_t produced = 0;        // frames handed out
    float chunkL[CONTROL] = {}, chunkR[CONTROL] = {};
    int chunkFrames = 0, chunkRead = 0;  // a step's frames, and how many of them handed out
    // --- set when it starts ---
    int startUnison = 1;
    uint64_t rng = 0, moreRng = 0;
    double rawDrift[MAX_UNISON] = {}, driftRate[4] = {}, driftPhase[4] = {};
    ColoredNoise noise;
    uint64_t lfoSeed = 0;
    double randomSource = 0;
    SamplePlayer samplePlayer;
    bool sampleStarted = false;
    Envelope env[ENVELOPES];
    LfoState lfo[LFOS];
    FilterUnit filterUnit[FILTERS][2];
    OscState osc[OSCILLATORS];
    size_t part = 0;
    double pitchFrom = 0, gainFrom = 0, panFrom = 0, pitch = 0, gain = 0, pan = 0;
    std::vector<float> table;        // (a Drawn synth's Osc 1: band-limited for the voice's highest pitch)
    std::vector<fft::cd> tableWork;  // (its FFT's room)
    bool drawn = false;
    const std::vector<float>* drawnFrom = nullptr;
    // --- from the patch (derive) ---
    const Patch* derivedFrom = nullptr;
    int unison = 1, waves[OSCILLATORS] = {};
    double base[PARAMS] = {}, val[PARAMS] = {};
    struct Route { int source, target; double depth; const Mod* mod; };
    Route routes[64] = {};
    int nRoutes = 0;
    bool modded[PARAMS] = {};
    bool oscOn[OSCILLATORS] = {}, noiseOn = false, sampleOn = false, filter2On = false, serial = false;
    bool toFilter2 = false, toDirect = false, stereo = false;
    int sampleDest = 0, noiseColor = 0, dest[OSCILLATORS + 1] = {};
    int warpOf[OSCILLATORS] = {}, modFrom[OSCILLATORS] = {}, oscOrder[OSCILLATORS] = {};
    bool ringMod[OSCILLATORS] = {};
    double uPan[MAX_UNISON] = {}, uDrift[MAX_UNISON] = {}, uStack[MAX_UNISON] = {};
    float uL[MAX_UNISON] = {}, uR[MAX_UNISON] = {};
    bool envUsed[ENVELOPES] = {}, lfoUsed[LFOS] = {};
    double lfoRate[LFOS] = {};
    int lfoSync[LFOS] = {};
    double src[SOURCES] = {};
    double outBase = OUT_GAIN;
    // --- knobs the patch changed while it sounds (live: automation, a turn) glide there over KNOB_GLIDE_S ---
    static constexpr double KNOB_GLIDE_S = 0.01;
    double knobFrom[PARAMS] = {};          // (0…1) where each gliding one came from
    int gliding[PARAMS] = {}, glidingCount = 0;
    int64_t glideLeft = 0, glideFrames = 1;

    // its buffers allocated (the main thread, before it plays live)
    void reserve(double maxSampleRate) {
        for (OscState& o : osc) {
            o.cycle.reserve(wavetable::CYCLE + 3), o.previous.reserve(wavetable::CYCLE + 3);
            o.spectrum.reserve(wavetable::HARMONICS + 1);
        }
        table.reserve(TABLE + 1), tableWork.resize(TABLE);
        v.parts.reserve(MAX_PARTS);
        for (auto& channels : filterUnit)
            for (FilterUnit& unit : channels) unit.reserve(maxSampleRate);
    }

    // frames handed out so far that are past `frame` (a gate or cut asked for after its step was worked out moves to
    // the next step: live only, by under CONTROL frames)
    int64_t notBefore(int64_t frame) const { return std::max(frame, i0); }

    // its Drawn synth table for its highest pitch so far (as tuned)
    void makeDrawnTable(const Patch& P) {
        drawnFrom = P.drawn ? P.drawn.get() : nullptr;
        drawn = false;
        if (!P.drawn || P.drawn->size() < 2) return;
        double top = v.fromPitch;
        for (const Part& pt : v.parts) top = std::max(top, pt.pitch);
        top += 12 * P[O1_OCT] + P[O1_SEMI] + (P[O1_FINE] + P[SPREAD] + std::abs(DRIFT_STATIC) + DRIFT_CENTS) / 100;
        drawnTableInto(*P.drawn, 440.0 * std::pow(2.0, (top - 69) / 12), sr, table, tableWork);
        drawn = true;
    }

    // what the voice takes from the patch: worked out when it starts, and again whenever the patch is another one
    void derive(const Patch& P, bool starting) {
        derivedFrom = &P;
        unison = std::clamp((int)P[UNISON], 1, MAX_UNISON);  // (a patch made in code may hold anything)
        for (int o = 0; o < OSCILLATORS; o++) waves[o] = std::clamp((int)P[OSC[o].wave], 0, customWave());
        if (P.drawn) waves[0] = DRAWN;
        if (!starting && (P.drawn ? P.drawn.get() : nullptr) != drawnFrom) makeDrawnTable(P);
        double before[PARAMS];
        std::copy(std::begin(base), std::end(base), std::begin(before));
        for (int p = 0; p < PARAMS; p++) base[p] = toNorm(p, P[p]);
        nRoutes = 0;
        std::fill(modded, modded + PARAMS, false);
        for (const Mod& m : P.mods)
            if (nRoutes < 64 && !m.bypass && m.target >= 0 && m.target < PARAMS && m.source >= 0 && m.source < SOURCES) {
                routes[nRoutes++] = {m.source, m.target, m.depth, &m};
                modded[m.target] = true;
            }
        for (int p = 0; p < PARAMS; p++) val[p] = P[p];
        // a continuous knob changed while it sounds: from where it was heard (base: mid-glide too), step by step
        bool glides[PARAMS] = {};
        if (!starting) {
            glidingCount = 0;
            for (int p = 0; p < PARAMS; p++) {
                const ParamInfo& in = info(p);
                if (before[p] == base[p] || (in.kind != ParamInfo::Number && in.kind != ParamInfo::Log)) continue;
                knobFrom[p] = before[p], gliding[glidingCount++] = p, glides[p] = true;
            }
            if (glidingCount) glideLeft = glideFrames = std::max<int64_t>(1, std::llround(KNOB_GLIDE_S * sr));
        }
        // (an oscillator silent with nothing raising its level isn't worked out; one gliding down still is)
        for (int o = 0; o < OSCILLATORS; o++) oscOn[o] = P[OSC[o].level] > 0 || modded[OSC[o].level] || glides[OSC[o].level];
        noiseOn = P[NOISE] > 0 || modded[NOISE] || glides[NOISE];
        // the sample oscillator: a sound loaded, and its level up (or raised by something)
        sampleOn = P.sample && !P.sample->left.empty() && (P[SMP_LEVEL] > 0 || modded[SMP_LEVEL] || glides[SMP_LEVEL]);
        sampleDest = std::clamp((int)P[SMP_DEST], 0, 3);
        noiseColor = std::clamp((int)P[NOISE_COLOR], 0, 2);
        // where each sound goes: filter 1, filter 2, both, or past the filters (only what is used is summed: an old
        // patch's sound takes the same additions, bit for bit)
        for (int o = 0; o <= OSCILLATORS; o++) dest[o] = std::clamp((int)P[o < OSCILLATORS ? OSC[o].dest : NOISE_DEST], 0, 3);
        filter2On = P[F2_ON] >= 0.5, serial = P[F_ROUTING] >= 0.5;
        toFilter2 = toDirect = false;
        for (int o = 0; o <= OSCILLATORS; o++)
            if (o == OSCILLATORS ? noiseOn : oscOn[o]) {
                toFilter2 |= dest[o] == TO_FILTER2 || dest[o] == TO_BOTH;
                toDirect |= dest[o] == TO_DIRECT;
            }
        if (sampleOn) toFilter2 |= sampleDest == TO_FILTER2 || sampleDest == TO_BOTH, toDirect |= sampleDest == TO_DIRECT;
        // each oscillator's warp (a phase warp, or FM / RM from another oscillator) and whether it plays from cycles
        for (OscState& o : osc) o.modulates = false;
        for (int o = 0; o < OSCILLATORS; o++) {
            int w = std::clamp((int)P[OSC[o].warp], 0, wavetable::PHASE_WARPS + 2 * (OSCILLATORS - 1) - 1);
            warpOf[o] = w < wavetable::PHASE_WARPS ? w : wavetable::WARP_NONE;
            modFrom[o] = -1, ringMod[o] = false;
            if (w >= wavetable::PHASE_WARPS) {  // FM / RM: from the other oscillators, in their order
                int k = w - wavetable::PHASE_WARPS, other = k % (OSCILLATORS - 1);
                ringMod[o] = k >= OSCILLATORS - 1;
                modFrom[o] = other >= o ? other + 1 : other;
                if (oscOn[o]) osc[modFrom[o]].modulates = true;  // (a modulator runs even at level 0: heard only through o)
            }
            osc[o].spectral = waves[o] != DRAWN &&
                              (waves[o] >= TABLE_WAVES || warpOf[o] != wavetable::WARP_NONE || modFrom[o] >= 0 ||
                               std::clamp((int)P[OSC[o].morph], 0, wavetable::MORPHS - 1) != wavetable::MORPH_NONE);
        }
        // the order they are worked out in: an oscillator another one's FM / RM reads, first (the rest as ever)
        int ordered = 0;
        for (int pass = 0; pass < 2; pass++)
            for (int o = 0; o < OSCILLATORS; o++)
                if ((modFrom[o] < 0) == (pass == 0)) oscOrder[ordered++] = o;
        // the unison voices' places across the stereo field, blend, stack and drift detunes
        double weights[MAX_UNISON], weightSum = 0;
        for (int u = 0; u < unison; u++) {
            double place = unison > 1 ? 2.0 * u / (unison - 1) - 1 : 0.0;
            weights[u] = P[UNISON_BLEND] >= 1 ? 1.0 : 1 - (1 - P[UNISON_BLEND]) * std::fabs(place);
            weightSum += weights[u] * weights[u];
        }
        for (int u = 0; u < unison; u++) {
            uPan[u] = unison > 1 ? P[UNISON_WIDTH] * (2.0 * u / (unison - 1) - 1) : 0.0;
            uDrift[u] = rawDrift[u] * DRIFT_STATIC * P[DRIFT];
            uStack[u] = unisonStackSemitones((int)P[UNISON_STACK], u, unison);
            double l, r;
            note_props::panGains(uPan[u], l, r);
            double norm = P[UNISON_BLEND] >= 1 ? 1 / std::sqrt((double)unison) : weights[u] / std::sqrt(weightSum);
            uL[u] = (float)(l * norm), uR[u] = (float)(r * norm);
        }
        bool oscPanned = false;
        for (int o = 0; o < OSCILLATORS; o++) oscPanned |= oscOn[o] && (P[OSC[o].pan] != 0 || modded[OSC[o].pan]);
        // (a voice of one unison voice, unpanned, through filter 1 alone: one channel worked out, the other a copy)
        bool wasStereo = stereo;
        stereo = unison > 1 || oscPanned || toFilter2 || toDirect || sampleOn;
        if (!starting && stereo && !wasStereo)  // (the right side taken up while it sounds: from where the left is)
            for (auto& channels : filterUnit) channels[1] = channels[0];
        // (Env 3 on and the LFOs after the first: only stepped when something listens)
        for (int e = 0; e < ENVELOPES; e++) envUsed[e] = e < 2;
        for (int l = 0; l < LFOS; l++) lfoUsed[l] = l == 0;
        for (int r = 0; r < nRoutes; r++) {
            for (int e = 2; e < ENVELOPES; e++) envUsed[e] = envUsed[e] || routes[r].source == ENV_SOURCE[e];
            for (int l = 1; l < LFOS; l++) lfoUsed[l] = lfoUsed[l] || routes[r].source == LFO_SOURCE[l];
        }
        for (int l = 0; l < LFOS; l++) {
            const LfoParams& lp = LFO_PARAMS[l];
            lfoSync[l] = std::clamp((int)P[lp.sync], 0, 11);
            lfoRate[l] = lfoSync[l] > 0 ? 1.0 / (SYNC_BEATS[lfoSync[l]] * std::max(1e-3, beatS)) : P[lp.rate];
            if (!starting)
                lfo[l].reshape((int)P[lp.shape], P[lp.phase], P[lp.fade], (int)P[lp.mode], P[lp.loopPoint],
                               P.lfoShapes[l].get());
        }
        if (!starting)
            for (int e = 0; e < ENVELOPES; e++) {
                const EnvParams& ep = ENV[e];
                env[e].retime(P[ep.delay], P[ep.attack], P[ep.hold], P[ep.decay], P[ep.sustain], P[ep.release],
                              P[ep.attackCurve], P[ep.curve], sr);
            }
        for (int m = 0; m < MACROS; m++) src[MACRO1_SOURCE + m] = P[MACRO1 + m];
        drawn = drawn && P.drawn;
        outBase = drawn ? 1.0 : OUT_GAIN;
    }

    // a new voice: its notes, and everything random from its seed (in the order the voice always drew it)
    void start(const Patch& P, const Voice& voice, int sampleRate, double beatSeconds) {
        start(P, voice, voice.parts.data(), voice.parts.size(), sampleRate, beatSeconds);
    }
    // (the notes apart from the rest: a live voice's one note, into its own reserved list: nothing allocated)
    void start(const Patch& P, const Voice& voice, const Part* parts, size_t partCount, int sampleRate, double beatSeconds) {
        sr = sampleRate, beatS = beatSeconds;
        v.parts.clear();
        for (size_t k = 0; k < partCount; k++) v.parts.push_back(parts[k]);
        v.start = voice.start, v.gate = voice.gate, v.cut = voice.cut, v.fromPitch = voice.fromPitch;
        v.startS = voice.startS, v.seed = voice.seed;
        length = NEVER, i0 = 0, produced = 0, chunkFrames = chunkRead = 0;
        stereo = false;
        startUnison = std::clamp((int)P[UNISON], 1, MAX_UNISON);
        drawnFrom = nullptr, drawn = false;
        makeDrawnTable(P);
        rng = mix64(v.seed);
        moreRng = mix64(v.seed ^ 0x5bd1e9955bd1e995ULL);  // (what the synth grew: apart, so old voices stay)
        uint64_t laterRng = mix64(v.seed ^ 0x2545f4914f6cdd1dULL);  // (unison voices added while it sounds)
        for (OscState& o : osc) o.cycleReady = false;
        for (int u = 0; u < startUnison; u++) {
            for (int o = 0; o < 2; o++) osc[o].phase[u] = startUnison > 1 ? unit(rng) * P[UNISON_PHASE] : 0.0;
            osc[2].phase[u] = startUnison > 1 ? unit(moreRng) * P[UNISON_PHASE] : 0.0;
            rawDrift[u] = unit(rng) * 2 - 1;
        }
        for (int u = startUnison; u < MAX_UNISON; u++) {
            for (OscState& o : osc) o.phase[u] = unit(laterRng);
            rawDrift[u] = unit(laterRng) * 2 - 1;
        }
        derive(P, true);
        for (int k = 0; k < 4; k++) driftRate[k] = 0.08 + 0.35 * unit(rng), driftPhase[k] = unit(rng);
        noise = ColoredNoise();
        noise.state = (uint32_t)(rng >> 32) | 1u;
        lfoSeed = mix64(rng);
        randomSource = unit(moreRng);
        sampleStarted = false;
        if (sampleOn) {  // (where it starts: Start of its length, or anywhere after it with Random start)
            double from = std::clamp(P[SMP_START], 0.0, 1.0);
            if (P[SMP_RANDOM_START] >= 0.5) from += (1 - from) * unit(moreRng);
            samplePlayer.start(from * (double)P.sample->left[0].size());
            sampleStarted = true;
        }
        for (int e = 0; e < ENVELOPES; e++) {
            const EnvParams& ep = ENV[e];
            env[e].start(P[ep.delay], P[ep.attack], P[ep.hold], P[ep.decay], P[ep.sustain], P[ep.release],
                         P[ep.attackCurve], P[ep.curve], sr);
        }
        for (int l = 0; l < LFOS; l++) {
            const LfoParams& lp = LFO_PARAMS[l];
            bool retrig = P[lp.retrigger] >= 0.5;
            double startPhase = retrig ? 0.0 : wrap(v.startS * lfoRate[l]);
            int64_t startCycle = retrig ? 0 : (int64_t)std::floor(v.startS * lfoRate[l]);
            uint64_t seed = l == 0 ? lfoSeed : mix64(moreRng + (uint64_t)l);
            lfo[l].start((int)P[lp.shape], P[lp.phase], P[lp.fade], (int)P[lp.mode], seed, startPhase, startCycle,
                         P[lp.loopPoint], P.lfoShapes[l].get());
        }
        std::fill(src, src + SOURCES, 0.0);
        for (int m = 0; m < MACROS; m++) src[MACRO1_SOURCE + m] = P[MACRO1 + m];
        src[RANDOM] = randomSource;
        for (auto& channels : filterUnit)
            for (FilterUnit& unit : channels) unit.reset();
        part = 0;
        const Part& p0 = v.parts[0];
        pitchFrom = v.fromPitch, gainFrom = p0.gain, panFrom = p0.pan;
        pitch = v.fromPitch, gain = p0.gain, pan = p0.pan;
    }

    // let go at `frame` of the voice (its envelopes' releases), its length from then on known
    void release(const Patch& P, int64_t frame) {
        if (v.gate != NEVER) return;
        v.gate = notBefore(frame);
        length = std::min(length, v.gate + (int64_t)(tailS(P) * sr) + 1);
    }
    // cut off from `frame` (faded out over CUT_FADE): taken over by another note
    void cutAt(int64_t frame) {
        if (v.cut >= 0) return;
        v.cut = notBefore(frame);
        length = std::min(length, v.cut + CUT_FADE);
    }
    bool finished() const { return produced >= length; }
    // a note joining the voice at its present frame (legato, a slide): it glides there
    void addPart(double newPitch, double newGain, double newPan, double glideS) {
        if (v.parts.size() >= (size_t)MAX_PARTS) {  // (the oldest note, long done, makes room)
            v.parts.erase(v.parts.begin());
            if (part > 0) part--;
        }
        v.parts.push_back({notBefore(produced), newPitch, newGain, newPan, glideS});
    }

    // the next CONTROL frames into chunkL / chunkR (live: bend, the mod wheel and aftertouch as they are now)
    void step(const Patch& P, const double* live) {
        if (&P != derivedFrom) derive(P, false);
        const int m = (int)std::min<int64_t>(CONTROL, length - i0);
        if (glideLeft > 0) {  // (the knobs changed while it sounds: a step nearer; at the end, exactly the patch's)
            glideLeft = std::max<int64_t>(0, glideLeft - m);
            const double left = (double)glideLeft / (double)glideFrames;
            for (int k = 0; k < glidingCount; k++) {
                const int p = gliding[k];
                const double target = toNorm(p, P[p]);
                base[p] = target + (knobFrom[p] - target) * left;
                if (!modded[p]) val[p] = glideLeft > 0 ? fromNorm(p, base[p]) : P[p];
            }
        }
        float* outL = chunkL;
        float* outR = chunkR;
        // --- the notes: which part, its glide ---
        while (part + 1 < v.parts.size() && i0 >= v.parts[part + 1].at) {
            part++;
            pitchFrom = pitch, gainFrom = gain, panFrom = pan;
        }
        const Part& pt = v.parts[part];
        double glideF = pt.glideS * sr;
        double along = glideF >= 1 ? std::min(1.0, (double)(i0 - pt.at) / glideF) : 1.0;
        if (P[GLIDE_CURVE] != 0) along = glideShape(along, P[GLIDE_CURVE]);
        pitch = pitchFrom + (pt.pitch - pitchFrom) * along;
        gain = gainFrom + (pt.gain - gainFrom) * along;
        pan = panFrom + (pt.pan - panFrom) * along;
        const double bent = live[1] + note[0];  // (the wheel's semitones, and the note's own)
        const double heard = bent != 0 ? pitch + bent : pitch;

        // --- the modulation sources (Env 1 as it is now, the other envelopes stepped a block, the LFOs) ---
        src[ENV1] = env[0].level;
        for (int e = 1; e < ENVELOPES; e++) {
            if (!envUsed[e]) continue;
            for (int k = 0; k < m; k++) {
                if (i0 + k == v.gate) env[e].letGo();
                env[e].next();
            }
            src[ENV_SOURCE[e]] = env[e].level;
        }
        src[VELOCITY] = pt.gain;
        src[KEY] = pt.pitch / 127;
        src[MODWHEEL] = live[0], src[BEND] = live[2];
        src[PRESSURE] = channel >= 0 ? std::max(live[3], note[1]) : live[3];  // (MPE: its own, or the zone's)
        src[TIMBRE] = channel >= 0 ? std::clamp(note[2] + live[4] - 0.5, 0.0, 1.0) : live[4];
        for (int l = 0; l < LFOS; l++) {
            if (!lfoUsed[l]) continue;
            const int rateParam = LFO_PARAMS[l].rate;
            double rate = lfoRate[l];
            if (lfoSync[l] == 0 && modded[rateParam]) {
                double nr = base[rateParam];
                for (int r = 0; r < nRoutes; r++)
                    if (routes[r].target == rateParam) nr += routes[r].depth * routedValue(*routes[r].mod, src[routes[r].source]);
                rate = fromNorm(rateParam, nr);
            }
            if (v.gate >= i0 && v.gate < i0 + m) lfo[l].release();  // (let go: Sustain and Loop hold play on)
            src[LFO_SOURCE[l]] = lfo[l].advance(rate * m / sr, (double)m / sr);
        }
        if (nRoutes) {
            double norm[PARAMS];
            for (int r = 0; r < nRoutes; r++) norm[routes[r].target] = base[routes[r].target];
            for (int r = 0; r < nRoutes; r++)
                norm[routes[r].target] += routes[r].depth * routedValue(*routes[r].mod, src[routes[r].source]);
            for (int r = 0; r < nRoutes; r++) {
                int t = routes[r].target;
                const ParamInfo& in = info(t);
                double nn = std::clamp(norm[t], 0.0, 1.0);  // (Int steps glide when modulated: semitones bend)
                val[t] = in.kind == ParamInfo::Log ? in.lo * std::pow(in.hi / in.lo, nn) : in.lo + nn * (in.hi - in.lo);
            }
        }
        double t = (double)(i0) / sr;
        auto drift = [&](int k) { return std::sin(2 * PI * (driftPhase[k] + driftRate[k] * t)); };
        double driftCents = P[DRIFT] > 0 ? val[DRIFT] * DRIFT_CENTS * (0.6 * drift(0) + 0.4 * drift(1)) : 0.0;
        double driftOct = P[DRIFT] > 0 ? val[DRIFT] * DRIFT_OCT * (0.6 * drift(2) + 0.4 * drift(3)) : 0.0;

        // --- the oscillators, a block ---
        float bl[CONTROL], br[CONTROL], b2l[CONTROL], b2r[CONTROL], bdl[CONTROL], bdr[CONTROL];
        std::fill(bl, bl + m, 0.0f);
        std::fill(br, br + m, 0.0f);
        if (toFilter2) std::fill(b2l, b2l + m, 0.0f), std::fill(b2r, b2r + m, 0.0f);
        if (toDirect) std::fill(bdl, bdl + m, 0.0f), std::fill(bdr, bdr + m, 0.0f);
        const float* drawnTable = drawn ? table.data() : nullptr;
        for (int oi = 0; oi < OSCILLATORS; oi++) {
            const int o = oscOrder[oi];
            OscState& os = osc[o];
            if (!oscOn[o] && !os.modulates) continue;
            const OscParams& op = OSC[o];
            double level = std::clamp(val[op.level], 0.0, 1.0);
            if (level <= 0 && !os.modulates) continue;
            double semis = heard + 12 * P[op.octave] + val[op.semi] + (val[op.fine] + driftCents) / 100;
            double width = std::clamp(val[op.width], 0.05, 0.95);
            float panL = 1, panR = 1;
            if (P[op.pan] != 0 || modded[op.pan]) {
                double l, r;
                note_props::panGains(std::clamp(val[op.pan], -1.0, 1.0), l, r);
                panL = (float)(l * std::sqrt(2.0)), panR = (float)(r * std::sqrt(2.0));  // (centre: as unpanned)
            }
            float *toL = dest[o] == TO_FILTER2 ? b2l : dest[o] == TO_DIRECT ? bdl : bl;
            float *toR = dest[o] == TO_FILTER2 ? b2r : dest[o] == TO_DIRECT ? bdr : br;
            if (os.spectral && (i0 % SPECTRAL_BLOCK == 0 || !os.cycleReady)) {
                // a new band-limited cycle for this stretch: the frame (or classic wave) as modulated now, morphed,
                // with no harmonic past Nyquist at the highest unison voice's pitch and the warp's speed-up
                int wave = waves[o];
                const double frame = std::clamp(val[op.frame], 0.0, 1.0);
                if (wave == customWave() && P.customTables[o]) customSpectrum(*P.customTables[o], frame, os.spectrum);
                else if (wave == customWave()) wavetable::classicSpectrum(SAW, width, os.spectrum);  // (no table: a saw)
                else if (wave >= TABLE_WAVES) wavetable::tableSpectrum(wave - TABLE_WAVES, frame, os.spectrum);
                else wavetable::classicSpectrum(wave, width, os.spectrum);
                wavetable::morphSpectrum(std::clamp((int)P[op.morph], 0, wavetable::MORPHS - 1),
                                         std::clamp(val[op.morphAmount], 0.0, 1.0), os.spectrum);
                double highest = semis + (val[SPREAD] + DRIFT_STATIC + DRIFT_CENTS) / 100;
                for (int u = 0; u < unison; u++) highest = std::max(highest, semis + uStack[u] + val[SPREAD] / 100);
                double topHz = 440.0 * std::pow(2.0, (highest - 69) / 12) *
                               wavetable::warpSpeed(warpOf[o], std::clamp(val[op.warpAmount], 0.0, 1.0));
                int maxHarmonic = std::clamp((int)std::floor(0.5 * sr / std::max(1.0, topHz)), 1, wavetable::HARMONICS);
                std::swap(os.previous, os.cycle);
                wavetable::bandLimitedCycle(os.spectrum, maxHarmonic, os.cycle);
                if (!os.cycleReady) os.previous = os.cycle;
                os.cycleReady = true;
            }
            const double warpAmount = std::clamp(val[op.warpAmount], 0.0, 1.0);
            const float* fm = modFrom[o] >= 0 ? osc[modFrom[o]].mono : nullptr;
            if (os.modulates) std::fill(os.mono, os.mono + m, 0.0f);
            for (int u = 0; u < unison; u++) {
                double cents = unisonCents(val, u, unison);
                double f = 440.0 * std::pow(2.0, (semis + uStack[u] - 69 + (cents + uDrift[u]) / 100) / 12);
                double dt = std::min(0.45, f / sr);
                float gl = (float)level * (stereo ? uL[u] : 1.0f), gr = (float)level * (stereo ? uR[u] : 1.0f);
                if (panL != 1 || panR != 1) gl *= panL, gr *= panR;
                if (waves[o] == DRAWN && !drawn) continue;  // (a drawn wave of under 2 points: silent)
                if (!os.spectral) {
                    if (os.modulates) {  // (its mono copy for FM / RM: the same phases, stepped separately)
                        double copy = os.phase[u];
                        float scratch[CONTROL];
                        oscillate(waves[o], copy, dt, width, 1.0f / unison, 0.0f, os.mono, scratch, m, drawnTable);
                    }
                    if (dest[o] == TO_BOTH) {  // (the same again into filter 2: its phase stepped once)
                        double copy = os.phase[u];
                        oscillate(waves[o], copy, dt, width, gl, gr, b2l, b2r, m, drawnTable);
                    }
                    oscillate(waves[o], os.phase[u], dt, width, gl, gr, toL, toR, m, drawnTable);
                    continue;
                }
                double p = os.phase[u];
                for (int k = 0; k < m; k++) {
                    double read = p, warpGain = 1;
                    if (warpOf[o] != wavetable::WARP_NONE) read = wavetable::warpPhase(warpOf[o], warpAmount, p, warpGain);
                    if (fm && !ringMod[o]) read += fm[k] * warpAmount * warpAmount * FM_DEPTH;
                    float fade = (float)((i0 % SPECTRAL_BLOCK + k) / (double)SPECTRAL_BLOCK);
                    float s = wavetable::readCycle(os.previous.data(), read) * (1 - fade) +
                              wavetable::readCycle(os.cycle.data(), read) * fade;
                    s *= (float)warpGain;
                    if (fm && ringMod[o]) s *= (float)(1 - warpAmount + warpAmount * fm[k]);
                    toL[k] += s * gl, toR[k] += s * gr;
                    if (dest[o] == TO_BOTH) b2l[k] += s * gl, b2r[k] += s * gr;
                    if (os.modulates) os.mono[k] += s / unison;  // (FM and RM read it at full level)
                    p += dt;
                    if (p >= 1) p -= 1;
                }
                os.phase[u] = p;
            }
        }
        if (noiseOn) {
            float level = (float)std::clamp(val[NOISE], 0.0, 1.0);
            const int d = dest[OSCILLATORS];
            float *toL = d == TO_FILTER2 ? b2l : d == TO_DIRECT ? bdl : bl, *toR = d == TO_FILTER2 ? b2r : d == TO_DIRECT ? bdr : br;
            for (int k = 0; k < m; k++) {
                float w = noise.next(noiseColor) * level;
                toL[k] += w, toR[k] += w;
                if (d == TO_BOTH) b2l[k] += w, b2r[k] += w;
            }
        }
        if (sampleOn) {
            if (!sampleStarted) {  // (a sound loaded, or its level raised, while the note sounds: from its Start)
                samplePlayer.start(std::clamp(P[SMP_START], 0.0, 1.0) * (double)P.sample->left[0].size());
                sampleStarted = true;
            }
            float level = (float)std::clamp(val[SMP_LEVEL], 0.0, 1.0);
            double semis = (P[SMP_KEYTRACK] >= 0.5 ? heard - 60 : 0.0) + val[SMP_TRANSPOSE] + val[SMP_TUNE] / 100;
            double rate = std::pow(2.0, semis / 12) * P.sample->sampleRate / sr;
            double l, r;
            note_props::panGains(std::clamp(val[SMP_PAN], -1.0, 1.0), l, r);
            float sl[CONTROL] = {}, sr2[CONTROL] = {};
            samplePlayer.render(*P.sample, rate, P[SMP_LOOP] >= 0.5, P[SMP_BOUNCE] >= 0.5, level * (float)(l * std::sqrt(2.0)),
                                level * (float)(r * std::sqrt(2.0)), sl, sr2, m, P[SMP_LOOP_START], P[SMP_LOOP_END]);
            for (int k = 0; k < m; k++) {
                if (sampleDest == TO_FILTER2 || sampleDest == TO_BOTH) b2l[k] += sl[k], b2r[k] += sr2[k];
                if (sampleDest == TO_FILTER1 || sampleDest == TO_BOTH) bl[k] += sl[k], br[k] += sr2[k];
                if (sampleDest == TO_DIRECT) bdl[k] += sl[k], bdr[k] += sr2[k];
            }
        }

        // --- the filters ---
        FilterSettings fs[FILTERS];
        double mix[FILTERS] = {1, 1};
        for (int f = 0; f < FILTERS; f++) {
            if (f == 1 && !filter2On) continue;
            const FilterParams& fp = FILTER[f];
            double oct = std::log2(std::max(20.0, val[fp.cutoff])) + val[fp.keytrack] * (pt.pitch - 60) / 12 +
                         val[fp.env] * FILTER_ENV_OCT * src[ENV2] + driftOct;
            fs[f].model = std::clamp((int)P[fp.model], 0, FILTER_MODELS - 1);
            fs[f].response = std::clamp((int)P[fp.type], 0, 3);
            fs[f].steep = P[fp.slope] >= 0.5;
            fs[f].cutoffHz = std::clamp(std::exp2(oct), 20.0, 0.45 * sr);
            fs[f].resonance = std::clamp(val[fp.reso], 0.0, 1.0);
            fs[f].drive = std::clamp(val[fp.drive], 0.0, 1.0);
            fs[f].morph = std::clamp(val[fp.morph], 0.0, 1.0);
            fs[f].sampleRate = sr;
            mix[f] = std::clamp(val[fp.mix], 0.0, 1.0);
            filterUnit[f][0].configure(fs[f]);
            if (stereo) filterUnit[f][1].configure(fs[f]);
        }
        // (a filter's dry / wet: only worked out when not fully wet)
        auto filtered = [&](int f, int channel, double x) {
            double y = filterUnit[f][channel].process((float)x);
            return mix[f] >= 1 ? y : x + (y - x) * mix[f];
        };

        // --- level and pan, frame by frame ---
        double nl, nr;
        note_props::panGains(pan, nl, nr);
        double velocityGain = P[VELOCITY_TRACK] >= 1 ? gain : 1 - P[VELOCITY_TRACK] + P[VELOCITY_TRACK] * gain;
        double out = outBase * velocityGain * dsp::dbToGain(val[OUTPUT], -1000);
        for (int k2 = 0; k2 < m; k2++) {
            int64_t i = i0 + k2;
            if (i == v.gate) env[0].letGo();
            double envelope = env[0].next();
            double yl = drawn ? bl[k2] : filtered(0, 0, bl[k2]);
            double yr = !stereo ? yl : drawn ? br[k2] : filtered(0, 1, br[k2]);
            if (toFilter2 || filter2On) {
                double inL = toFilter2 ? b2l[k2] : 0.0, inR = toFilter2 ? b2r[k2] : 0.0;
                if (serial) inL += yl, inR += yr, yl = yr = 0;
                if (filter2On) inL = filtered(1, 0, inL), inR = filtered(1, 1, inR);
                yl += inL, yr += inR;
            }
            if (toDirect) yl += bdl[k2], yr += bdr[k2];
            double level = out * envelope;
            if (v.cut >= 0 && i >= v.cut) level *= std::max(0.0, 1.0 - (double)(i - v.cut) / CUT_FADE);
            outL[k2] = (float)(yl * level * nl);
            outR[k2] = (float)(yr * level * nr);
        }
        i0 += m;
        chunkFrames = m, chunkRead = 0;
    }

    // up to `frames` of it into l / r (add: summed into them; else written), stepping as it needs to; the frames
    // given (fewer once it is over)
    int render(const Patch& P, const double* live, float* l, float* r, int frames, bool add) {
        int done = 0;
        while (done < frames) {
            if (chunkRead == chunkFrames) {
                if (i0 >= length) break;
                step(P, live);
            }
            int take = std::min(frames - done, chunkFrames - chunkRead);
            for (int k = 0; k < take; k++) {
                if (add) l[done + k] += chunkL[chunkRead + k], r[done + k] += chunkR[chunkRead + k];
                else l[done + k] = chunkL[chunkRead + k], r[done + k] = chunkR[chunkRead + k];
            }
            done += take, chunkRead += take, produced += take;
        }
        return done;
    }
};

// the voice as stereo frames into l / r (resized): its gate and cut known ahead (an offline render)
void renderVoice(const Patch& P, const Voice& voice, int sr, double beatS, std::vector<float>& outL,
                 std::vector<float>& outR) {
    int64_t n = voice.gate + (int64_t)(tailS(P) * sr) + 1;
    if (voice.cut >= 0) n = std::min(n, voice.cut + CUT_FADE);
    n = std::max<int64_t>(n, 1);
    outL.assign((size_t)n, 0.0f);
    outR.assign((size_t)n, 0.0f);
    auto sv = std::make_unique<SynthVoice>();
    sv->reserve(sr);
    sv->start(P, voice, sr, beatS);
    sv->v.gate = voice.gate, sv->v.cut = voice.cut, sv->length = n;
    const double live[5] = {0, 0, 0, 0, 0.5};
    sv->render(P, live, outL.data(), outR.data(), (int)n, false);
}

// glides per octave (Voice ▸ Per octave): each part's glide time scaled by the octaves it travels
void scaleGlides(const Patch& P, std::vector<Voice>& voices) {
    if (P[GLIDE_SCALE] < 0.5) return;
    for (Voice& v : voices) {
        double before = v.fromPitch;
        for (Part& part : v.parts) {
            part.glideS *= std::fabs(part.pitch - before) / 12;
            before = part.pitch;
        }
    }
}

// over the patch's polyphony (Voice ▸ Voices), a new voice takes a sounding one's place: one already let go (the
// earliest) first, else the oldest, lowest or highest held one (Steal); it is cut where the new one starts (CUT_FADE)
void limitVoices(const Patch& P, std::vector<Voice>& voices, int sr) {
    const int limit = POLYPHONY_VOICES[std::clamp((int)P[POLYPHONY], 0, 10)];
    if (limit <= 0) return;
    const int64_t tail = (int64_t)(tailS(P) * sr) + 1;
    const int steal = std::clamp((int)P[STEAL], 0, 2);
    auto endOf = [&](const Voice& w) { return w.cut >= 0 ? w.start + w.cut + CUT_FADE : w.start + w.gate + tail; };
    std::vector<size_t> sounding;
    int stolen = 0;
    for (size_t i = 0; i < voices.size(); i++) {
        const int64_t at = voices[i].start;
        sounding.erase(std::remove_if(sounding.begin(), sounding.end(), [&](size_t k) { return endOf(voices[k]) <= at; }),
                       sounding.end());
        while ((int)sounding.size() >= limit) {
            size_t pick = 0;
            for (size_t j = 1; j < sounding.size(); j++) {
                const Voice &a = voices[sounding[j]], &b = voices[sounding[pick]];
                bool aLetGo = a.start + a.gate <= at, bLetGo = b.start + b.gate <= at;
                if (aLetGo != bLetGo) {
                    if (aLetGo) pick = j;
                    continue;
                }
                bool better = aLetGo ? a.start + a.gate < b.start + b.gate
                              : steal == STEAL_LOWEST ? a.parts[0].pitch < b.parts[0].pitch
                              : steal == STEAL_HIGHEST ? a.parts[0].pitch > b.parts[0].pitch
                                                       : a.start < b.start;
                if (better) pick = j;
            }
            Voice& victim = voices[sounding[pick]];
            victim.cut = std::max<int64_t>(1, at - victim.start);
            sounding.erase(sounding.begin() + (long)pick);
            stolen++;
        }
        sounding.push_back(i);
    }
    if (stolen) util::debugf("synth: %d voices at most: %d taken over\n", limit, stolen);
}

// the notes as voices, in note order (see the top)
std::vector<Voice> voicesOf(const Patch& P, const std::vector<Note>& given, int sr) {
    std::vector<Note> mapped;  // (a key the tuning's map leaves out: no note)
    if (P.tuning)
        for (const Note& n : given)
            if (!std::isnan(heardPitch(P, n))) mapped.push_back(n);
    const std::vector<Note>& notes = P.tuning ? mapped : given;
    std::vector<Voice> out;
    if (notes.empty()) return out;
    double glide = P[GLIDE];
    bool mono = P[MONO] >= 0.5, glideLegato = P[GLIDE_LEGATO] >= 0.5;
    std::vector<int> order(notes.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        if (notes[a].start != notes[b].start) return notes[a].start < notes[b].start;
        return notes[a].pitch < notes[b].pitch;
    });
    auto partOf = [&](const Note& note, int64_t a0, double glideS) {
        return Part{std::max<int64_t>(0, (int64_t)(note.start * sr) - a0), heardPitch(P, note), note.velocity / 127.0,
                    note.pan, glideS};
    };
    auto seedOf = [](const Note& n) {
        uint64_t k = mix64((uint64_t)(int64_t)std::llround(n.start * 1e6));
        return mix64(k ^ (uint64_t)(int64_t)std::llround(n.pitch * 100));
    };
    if (!mono) {
        std::vector<note_props::Slide> slid = note_props::slides(notes);
        std::vector<int> takenBy(notes.size(), -1);
        for (size_t i = 0; i < notes.size(); i++)
            if (slid[i].legato) takenBy[(size_t)slid[i].from] = (int)i;
        int prev = -1;
        for (int k : order) {
            const Note& note = notes[(size_t)k];
            int before = prev;
            prev = k;
            if (slid[(size_t)k].legato) continue;  // (played by the voice it took over)
            Voice v;
            v.start = (int64_t)(note.start * sr);
            v.startS = note.start;
            v.seed = seedOf(note);
            // (gliding from the note before: always, or only from one still held when glides are legato only)
            bool legatoFrom = before >= 0 && (!glideLegato || notes[(size_t)before].end > note.start);
            int from = slid[(size_t)k].from >= 0 ? slid[(size_t)k].from : glide > 0 && legatoFrom ? before : -1;
            double firstGlide = slid[(size_t)k].from >= 0 ? std::max(glide, note_props::GLIDE_S) : glide;
            v.fromPitch = from >= 0 ? heardPitch(P, notes[(size_t)from]) : heardPitch(P, note);
            v.parts.push_back(partOf(note, v.start, from >= 0 ? firstGlide : 0.0));
            int last = k;
            for (size_t guard = 0; takenBy[(size_t)last] >= 0 && guard < notes.size(); guard++) {
                last = takenBy[(size_t)last];
                v.parts.push_back(partOf(notes[(size_t)last], v.start, std::max(glide, note_props::GLIDE_S)));
            }
            v.gate = std::max<int64_t>(1, (int64_t)((notes[(size_t)last].end - note.start) * sr));
            out.push_back(std::move(v));
        }
        scaleGlides(P, out);
        limitVoices(P, out, sr);
        return out;
    }
    // mono: a voice for each run of overlapping notes, cut off where the next begins
    double lastPitch = -1;
    for (size_t j = 0; j < order.size();) {
        const Note& first = notes[(size_t)order[j]];
        Voice v;
        v.start = (int64_t)(first.start * sr);
        v.startS = first.start;
        v.seed = seedOf(first);
        bool glides = lastPitch >= 0 && ((glide > 0 && !glideLegato) || first.slide);
        v.fromPitch = glides ? lastPitch : heardPitch(P, first);
        v.parts.push_back(partOf(first, v.start, glides ? std::max(glide, first.slide ? note_props::GLIDE_S : 0.0) : 0.0));
        double end = first.end;
        size_t k = j + 1;
        for (; k < order.size() && notes[(size_t)order[k]].start < end; k++) {
            const Note& nn = notes[(size_t)order[k]];
            v.parts.push_back(partOf(nn, v.start, glide > 0 || nn.slide ? std::max(glide, nn.slide ? note_props::GLIDE_S : 0.0) : 0.0));
            end = std::max(end, nn.end);
        }
        v.gate = std::max<int64_t>(1, (int64_t)((end - first.start) * sr));
        if (k < order.size()) v.cut = std::max<int64_t>(1, (int64_t)(notes[(size_t)order[k]].start * sr) - v.start);
        lastPitch = v.parts.back().pitch;
        out.push_back(std::move(v));
        j = k;
    }
    scaleGlides(P, out);
    return out;
}

}  // namespace

AudioPtr render(const Patch& patch, const std::vector<Note>& notes, int sr, double lengthS, double beatS) {
    double t0 = util::wallClock();
    const double fxTail = fx::fxTailSeconds(&patch.v[FX_FIRST], beatS);
    int64_t len = (int64_t)((lengthS + std::max(synth::RELEASE_S, tailS(patch)) + fxTail) * sr) + 1;
    // (Quality 2x oversampled: the voices at twice the rate, brought down before the effects)
    const int factor = patch[QUALITY] >= 0.5 ? 2 : 1, workSr = sr * factor;
    const int64_t workLen = len * factor;
    auto out = std::make_shared<AudioBuffer>();
    out->samples.assign((size_t)workLen * 2, 0.0f);
    std::vector<Voice> voices = voicesOf(patch, notes, workSr);
    // (voices starting outside the clip's audio: left out, as the classic voice does)
    voices.erase(std::remove_if(voices.begin(), voices.end(), [&](const Voice& v) { return v.start < 0 || v.start >= workLen; }),
                 voices.end());
    // Each voice rendered on its own, on every core when there are several (a batch at a time), then summed in
    // note order: the same, bit for bit, however many threads
    int threads = voices.size() >= 4 && !workers::inJob() ? workers::workersFor(workers::chosenCores()) : 0;
    threads = std::max(0, std::min(threads, (int)voices.size() - 1));
    struct Work {
        const Patch* patch;
        const std::vector<Voice>* voices;
        int sr;
        double beatS;
        size_t from;
        std::vector<std::vector<float>> l, r;
    } work{&patch, &voices, workSr, beatS, 0, {}, {}};
    std::unique_ptr<workers::Pool> pool;
    if (threads > 0) pool = std::make_unique<workers::Pool>(threads, false);  // (as a render's: never outranking playback)
    size_t batch = 2 * ((size_t)threads + 1);
    work.l.resize(batch), work.r.resize(batch);
    for (size_t from = 0; from < voices.size(); from += batch) {
        size_t count = std::min(batch, voices.size() - from);
        work.from = from;
        auto job = [](void* ctx, int i) {
            Work& w = *static_cast<Work*>(ctx);
            renderVoice(*w.patch, (*w.voices)[w.from + (size_t)i], w.sr, w.beatS, w.l[(size_t)i], w.r[(size_t)i]);
        };
        if (pool) pool->run((int)count, job, &work);
        else
            for (size_t i = 0; i < count; i++) job(&work, (int)i);
        for (size_t i = 0; i < count; i++) {
            const Voice& v = voices[from + i];
            int64_t m = std::min<int64_t>((int64_t)work.l[i].size(), workLen - v.start);
            float* o = out->samples.data() + v.start * 2;
            const float* l = work.l[i].data();
            const float* r = work.r[i].data();
            for (int64_t k = 0; k < m; k++) o[2 * k] += l[k], o[2 * k + 1] += r[k];
        }
    }
    if (factor == 2) {
        out->samples = halvedRate(out->samples);
        out->samples.resize((size_t)len * 2, 0.0f);
    }
    // the effects, over the voices summed (their tails rung out within the length)
    fx::Chain chain;
    chain.prepare(&patch.v[FX_FIRST], sr, beatS);
    if (chain.active()) {
        std::vector<float> left((size_t)len), right((size_t)len);
        for (int64_t k = 0; k < len; k++) left[(size_t)k] = out->samples[(size_t)(2 * k)], right[(size_t)k] = out->samples[(size_t)(2 * k + 1)];
        chain.process(left.data(), right.data(), (int)len);
        for (int64_t k = 0; k < len; k++) out->samples[(size_t)(2 * k)] = left[(size_t)k], out->samples[(size_t)(2 * k + 1)] = right[(size_t)k];
    }
    util::debugf("synth: %zu notes as %zu voices (patch \"%s\", unison %d, %zu modulations) rendered in %.3f s on %d "
                 "worker threads +1\n",
                 notes.size(), voices.size(), patch.name.c_str(), (int)patch[UNISON], patch.mods.size(),
                 util::wallClock() - t0, threads);
    return out;
}

std::vector<float> renderNote(const Patch& patch, int pitch, int velocity, double durationS, int sr, double beatS) {
    Note n;
    n.start = 0, n.end = std::max(1.0 / sr, durationS), n.pitch = pitch, n.velocity = velocity;
    const int factor = patch[QUALITY] >= 0.5 ? 2 : 1;
    std::vector<Voice> voices = voicesOf(patch, {n}, sr * factor);
    std::vector<float> l, r;
    renderVoice(patch, voices[0], sr * factor, beatS, l, r);
    if (factor == 2) {  // (oversampled: brought down to the rate)
        std::vector<float> both(l.size() * 2);
        for (size_t i = 0; i < l.size(); i++) both[2 * i] = l[i], both[2 * i + 1] = r[i];
        both = halvedRate(both);
        l.resize(both.size() / 2), r.resize(both.size() / 2);
        for (size_t i = 0; i < l.size(); i++) l[i] = both[2 * i], r[i] = both[2 * i + 1];
    }
    const double fxTail = fx::fxTailSeconds(&patch.v[FX_FIRST], beatS);
    size_t frames = l.size() + (size_t)(fxTail * sr);  // (room for the effects' tail: a live note's own echoes)
    std::vector<float> out(frames * 2, 0.0f);
    for (size_t i = 0; i < l.size(); i++) out[2 * i] = l[i], out[2 * i + 1] = r[i];
    out = fx::processedStereo(&patch.v[FX_FIRST], sr, beatS, std::move(out));
    return out;
}

// =================================================================================================
// LiveSynth: the synth in real time (synth/live_synth.h)
// =================================================================================================

struct LiveSynth::Impl {
    static constexpr int RETIRED = 32;    // patches waiting to be let go on the main thread
    static constexpr int MOD_ROOM = 512;  // routings an automated copy holds without allocating (more: not automated)
    std::vector<SynthVoice> pool;         // every voice, made at prepare
    int order[MAX_VOICES] = {};           // the sounding ones (indices into pool), in the order they started
    int active = 0;
    int sampleRate = 48000, maxBlock = 0, factor = 1;
    std::vector<float> mixL, mixR;        // the voices summed (at the working rate: factor x the block)
    effects::Filters down;                // (2x oversampled: the low-pass before every other frame is kept)
    fx::Chain chain;
    PatchPtr patch;                       // the patch playing (kept: never freed here)
    Patch automatedCopies[2];             // the patch with automation's values in, taking turns (a voice notices a new
    int automatedNow = -1, automatedLast = 0;  // address as a change); the one playing (-1: the patch), the one last made
    bool copiesFit = false;               // the patch's routings fit the copies (MOD_ROOM)
    std::array<PatchPtr, RETIRED> retired;
    std::atomic<int> retiredHead{0}, retiredTail{0};  // (written by the audio thread / the main thread)
    double live[5] = {0, 0, 0, 0, 0.5};   // the mod wheel, bend in semitones, bend -1…1, aftertouch, timbre
    // MPE (the patch's MPE on): the zones (member channels: the Lower Zone's from index 1 up, the Upper Zone's
    // from 14 down), the bend range RPN 0 set on a member channel (-1: the patch's MPE bend), each channel's
    // expression (kept between notes: the next note there starts from it) and the RPN each channel chose
    int lowerMembers = 15, upperMembers = 0, memberRange = -1;
    double channelBend[16] = {}, channelPressure[16] = {}, channelTimbre[16] = {};
    int rpnMsb[16] = {}, rpnLsb[16] = {};
    double bend = 0;                      // -1…1 as it came
    int held[128] = {};                   // keys held, in the order they were pressed (mono's newest last)
    int heldCount = 0;
    double keyPitch[128] = {}, keyGain[128] = {}, keyPan[128] = {};  // each held key's note (mono goes back to it)
    double lastPitch = -1;                // the note before (glides start there)
    int lastKey = -1;
    int mono = -1;                        // mono's voice (index into pool), -1: none
    int64_t clock = 0;                    // frames played (at the working rate): free-running LFOs' time
    uint64_t notes = 0;                   // notes started (each voice's seed)
    bool fxReady = false;

    // the copies given the newly adopted patch's routings, tables and sound (what they hold of the patch before is
    // still held by it, in the retired ring, so nothing is let go of here)
    void copyAdopted() {
        const Patch& from = *patch;
        copiesFit = from.mods.size() <= (size_t)MOD_ROOM;
        for (Patch& to : automatedCopies) {
            if (copiesFit) to.mods.assign(from.mods.begin(), from.mods.end());
            to.drawn = from.drawn, to.sample = from.sample, to.tuning = from.tuning;
            std::copy(std::begin(from.customTables), std::end(from.customTables), std::begin(to.customTables));
            std::copy(std::begin(from.lfoShapes), std::end(from.lfoShapes), std::begin(to.lfoShapes));
        }
        automatedNow = -1;  // (the next copy made is the other one: a change, whatever its values)
    }

    // the patch to play this block: the patch, or a copy with automation's controls in; the mod wheel, bend and
    // aftertouch automation sets taken as they come
    const Patch& automate(const Automated* list, int count) {
        int controls = 0;
        for (int k = 0; k < count; k++) {
            const double value = std::isfinite(list[k].value) ? std::clamp(list[k].value, 0.0, 1.0) : 0.0;
            switch (list[k].what) {
            case LANE_MODWHEEL: live[0] = value; break;
            case LANE_BEND: bend = value * 2 - 1; break;
            case LANE_PRESSURE: live[3] = value; break;
            case LANE_TIMBRE: live[4] = value; break;
            default: controls += list[k].what >= 0 && list[k].what < PARAMS; break;
            }
        }
        if (controls == 0 || !copiesFit) return *patch;
        const int next = 1 - automatedLast;
        Patch& made = automatedCopies[next];
        std::copy(std::begin(patch->v), std::end(patch->v), std::begin(made.v));
        for (int k = 0; k < count; k++)
            if (list[k].what >= 0 && list[k].what < PARAMS) made.v[list[k].what] = fromNorm(list[k].what, list[k].value);
        if (automatedNow >= 0 && std::equal(std::begin(made.v), std::end(made.v), std::begin(automatedCopies[automatedNow].v)))
            return automatedCopies[automatedNow];  // (unchanged: the voices go on as they are)
        automatedNow = automatedLast = next;
        return made;
    }

    // a patch it no longer plays: handed to the main thread to let go (false: no room yet, so it isn't let go of)
    bool retire(PatchPtr old) {
        int head = retiredHead.load(std::memory_order_relaxed);
        if (head - retiredTail.load(std::memory_order_acquire) >= RETIRED) return false;
        retired[(size_t)(head % RETIRED)] = std::move(old);
        retiredHead.store(head + 1, std::memory_order_release);
        return true;
    }

    // a free voice (a sounding one cut at once when every one is taken: a click, at MAX_VOICES notes)
    int freeVoice() {
        bool used[MAX_VOICES] = {};
        for (int k = 0; k < active; k++) used[order[k]] = true;
        for (int i = 0; i < MAX_VOICES; i++)
            if (!used[i]) return i;
        int oldest = order[0];
        for (int k = 1; k < active; k++) order[k - 1] = order[k];
        active--;
        if (mono == oldest) mono = -1;
        return oldest;
    }

    // over the patch's polyphony: a sounding voice cut to make room (one let go first, the earliest; else by Steal)
    void makeRoom(const Patch& P) {
        int limit = POLYPHONY_VOICES[std::clamp((int)P[POLYPHONY], 0, 10)];
        if (limit <= 0) return;
        int sounding = 0;
        for (int k = 0; k < active; k++) sounding += pool[(size_t)order[k]].v.cut < 0;
        const int steal = std::clamp((int)P[STEAL], 0, 2);
        while (sounding >= limit) {
            int pick = -1;
            for (int k = 0; k < active; k++) {
                const SynthVoice& a = pool[(size_t)order[k]];
                if (a.v.cut >= 0) continue;
                if (pick < 0) { pick = order[k]; continue; }
                const SynthVoice& b = pool[(size_t)pick];
                bool aLetGo = a.v.gate != NEVER, bLetGo = b.v.gate != NEVER;
                if (aLetGo != bLetGo) {
                    if (aLetGo) pick = order[k];
                    continue;
                }
                bool better = aLetGo ? a.v.gate < b.v.gate
                              : steal == STEAL_LOWEST ? a.v.parts.back().pitch < b.v.parts.back().pitch
                              : steal == STEAL_HIGHEST ? a.v.parts.back().pitch > b.v.parts.back().pitch
                                                       : false;  // (the oldest: the first found)
                if (better) pick = order[k];
            }
            if (pick < 0) break;
            pool[(size_t)pick].cutAt(pool[(size_t)pick].produced);
            sounding--;
        }
    }

    // a glide's time from `from` to `to` (Per octave: by the octaves it travels)
    double glideTime(const Patch& P, double seconds, double from, double to) const {
        return P[GLIDE_SCALE] >= 0.5 ? seconds * std::fabs(to - from) / 12 : seconds;
    }

    // a new voice playing `pitch`, gliding from `from` over glideS
    void startVoice(const Patch& P, int key, double pitch, double gain, double pan, double from, double glideS) {
        int index = freeVoice();
        SynthVoice& sv = pool[(size_t)index];
        Part first{0, pitch, gain, pan, glideS};
        Voice meta;  // (its notes apart: an empty list allocates nothing)
        meta.fromPitch = from, meta.startS = (double)clock / (sampleRate * factor);
        meta.seed = mix64(++notes * 0x9e3779b97f4a7c15ULL ^ (uint64_t)key), meta.gate = NEVER, meta.cut = -1;
        sv.start(P, meta, &first, 1, sampleRate * factor, beatS);
        sv.key = key, sv.channel = -1;
        order[active++] = index;
    }
    double beatS = 0.5;

    // a key pressed
    void noteOn(const Patch& P, const NoteEvent& e) {
        const int key = std::clamp(e.key, 0, 127);
        const double pitch = (P.tuning ? tunedPitch(*P.tuning, key) : key) + e.fine / 100, gain = std::clamp(e.velocity, 1.0, 127.0) / 127, pan = e.pan;
        if (std::isnan(pitch)) return;  // (a key the tuning's map leaves out: no note)
        const double glide = P[GLIDE];
        const bool legatoOnly = P[GLIDE_LEGATO] >= 0.5;
        const bool lastHeld = lastKey >= 0 && isHeld(lastKey);
        keyPitch[key] = pitch, keyGain[key] = gain, keyPan[key] = pan;
        SynthVoice* playing = nullptr;  // (the voice that plays it)
        if (P[MONO] >= 0.5) {
            SynthVoice* sv = mono >= 0 ? &pool[(size_t)mono] : nullptr;
            if (sv && heldCount > 0 && sv->v.gate == NEVER && sv->v.cut < 0) {  // legato: the voice glides on
                double g = glide > 0 || e.slide ? std::max(glide, e.slide ? note_props::GLIDE_S : 0.0) : 0.0;
                sv->addPart(pitch, gain, pan, glideTime(P, g, lastPitch, pitch));
                sv->key = key, playing = sv;
            } else {
                if (sv && !sv->finished()) sv->cutAt(sv->produced);
                bool glides = lastPitch >= 0 && ((glide > 0 && !legatoOnly) || e.slide);
                double g = glides ? std::max(glide, e.slide ? note_props::GLIDE_S : 0.0) : 0.0;
                startVoice(P, key, pitch, gain, pan, glides ? lastPitch : pitch, glideTime(P, g, lastPitch, pitch));
                mono = order[active - 1], playing = &pool[(size_t)mono];
            }
        } else {
            SynthVoice* takeOver = nullptr;
            if (e.slide)  // (a sliding note: the latest held voice glides to it)
                for (int k = active - 1; k >= 0 && !takeOver; k--) {
                    SynthVoice& sv = pool[(size_t)order[k]];
                    if (sv.v.gate == NEVER && sv.v.cut < 0) takeOver = &sv;
                }
            if (takeOver) {
                takeOver->addPart(pitch, gain, pan,
                                  glideTime(P, std::max(glide, note_props::GLIDE_S), takeOver->v.parts.back().pitch, pitch));
                takeOver->key = key, playing = takeOver;
            } else {
                makeRoom(P);
                bool glides = glide > 0 && lastPitch >= 0 && (!legatoOnly || lastHeld);
                startVoice(P, key, pitch, gain, pan, glides ? lastPitch : pitch,
                           glides ? glideTime(P, glide, lastPitch, pitch) : 0.0);
                playing = &pool[(size_t)order[active - 1]];
            }
        }
        if (playing && isMember(P, e.channel)) {  // (MPE: its channel's expression as it was left)
            const int ch = e.channel;
            playing->channel = ch;
            playing->note[0] = channelBend[ch] * memberBend(P), playing->note[1] = channelPressure[ch];
            playing->note[2] = channelTimbre[ch];
        } else if (playing) {
            playing->channel = -1, playing->note[0] = 0, playing->note[1] = 0, playing->note[2] = 0.5;
        }
        if (!isHeld(key) && heldCount < 128) held[heldCount++] = key;
        lastPitch = pitch, lastKey = key;
    }
    bool isHeld(int key) const {
        for (int k = 0; k < heldCount; k++)
            if (held[k] == key) return true;
        return false;
    }

    // a key let go (mono: back to the newest key still held, gliding; or the voice let go with the last one)
    void noteOff(const Patch& P, int key, int channel) {
        int at = -1;
        for (int k = 0; k < heldCount; k++)
            if (held[k] == key) at = k;
        if (at >= 0) {
            for (int k = at + 1; k < heldCount; k++) held[k - 1] = held[k];
            heldCount--;
        }
        if (P[MONO] >= 0.5 && mono >= 0) {
            SynthVoice& sv = pool[(size_t)mono];
            if (heldCount == 0) sv.release(P, sv.produced);
            else if (sv.key == key) {
                int back = held[heldCount - 1];
                double g = P[GLIDE];
                sv.addPart(keyPitch[back], keyGain[back], keyPan[back], glideTime(P, g, keyPitch[key], keyPitch[back]));
                sv.key = back;
                lastPitch = keyPitch[back];
            }
            return;
        }
        for (int k = 0; k < active; k++) {
            SynthVoice& sv = pool[(size_t)order[k]];
            if (sv.key == key && sv.v.gate == NEVER && (sv.channel < 0 || sv.channel == channel)) sv.release(P, sv.produced);
        }
    }

    // --- MPE ---
    // is the channel a member channel of a zone (the patch's MPE on)?
    bool isMember(const Patch& P, int ch) const {
        if (P[MPE] < 0.5 || ch < 0 || ch > 15) return false;
        return (ch >= 1 && ch <= lowerMembers) || (upperMembers > 0 && ch <= 14 && ch >= 15 - upperMembers);
    }
    // a member channel's full bend in semitones (RPN 0's, else the patch's MPE bend)
    double memberBend(const Patch& P) const { return memberRange >= 0 ? memberRange : P[MPE_BEND]; }
    // every channel's expression at rest, the bend range the patch's again
    void resetExpression() {
        std::fill(std::begin(channelBend), std::end(channelBend), 0.0);
        std::fill(std::begin(channelPressure), std::end(channelPressure), 0.0);
        std::fill(std::begin(channelTimbre), std::end(channelTimbre), 0.5);
        std::fill(std::begin(rpnMsb), std::end(rpnMsb), 127);
        std::fill(std::begin(rpnLsb), std::end(rpnLsb), 127);
        memberRange = -1;
    }
    // the held notes of a member channel given its new bend, pressure or timbre (`which`: 0, 1, 2)
    void express(int ch, int which, double value) {
        for (int k = 0; k < active; k++) {
            SynthVoice& sv = pool[(size_t)order[k]];
            if (sv.channel == ch && sv.v.gate == NEVER) sv.note[which] = value;
        }
    }
    // a bend, pressure, the mod wheel or a control: a member channel's to its notes (MPE), else to every note
    void expression(const Patch& P, const NoteEvent& e, double bendRange) {
        const double value = std::isfinite(e.value) ? e.value : 0.0;
        const int ch = std::clamp(e.channel, 0, 15);
        const bool member = isMember(P, ch);
        switch (e.kind) {
        case NoteEvent::Bend:
            if (member) channelBend[ch] = std::clamp(value, -1.0, 1.0), express(ch, 0, channelBend[ch] * memberBend(P));
            else bend = std::clamp(value, -1.0, 1.0), live[1] = bend * bendRange, live[2] = bend;
            break;
        case NoteEvent::Pressure:
            if (member) channelPressure[ch] = std::clamp(value, 0.0, 1.0), express(ch, 1, channelPressure[ch]);
            else live[3] = std::clamp(value, 0.0, 1.0);
            break;
        case NoteEvent::ModWheel: live[0] = std::clamp(value, 0.0, 1.0); break;
        case NoteEvent::Control:
            if (e.key == TIMBRE_CC) {
                if (member) channelTimbre[ch] = std::clamp(value / 127, 0.0, 1.0), express(ch, 2, channelTimbre[ch]);
                else live[4] = std::clamp(value / 127, 0.0, 1.0);
            } else if (P[MPE] >= 0.5) {
                registered(P, ch, e.key, (int)std::clamp(value, 0.0, 127.0));
            }
            break;
        default: break;
        }
    }
    // RPN 101 / 100 choose a parameter, data entry (6) sets it: 6 on a manager channel the zones (the MPE
    // Configuration Message), 0 on a member channel their bend range
    void registered(const Patch& P, int ch, int number, int value) {
        if (number == 101) rpnMsb[ch] = value;
        else if (number == 100) rpnLsb[ch] = value;
        else if (number == 6 && rpnMsb[ch] == 0 && rpnLsb[ch] == 6 && (ch == 0 || ch == 15)) {
            const int members = std::min(value, 15);
            int& zone = ch == 0 ? lowerMembers : upperMembers;
            int& other = ch == 0 ? upperMembers : lowerMembers;
            zone = members;
            if (members > 0) other = std::max(0, std::min(other, 14 - members));  // (the newer zone's channels win)
            releaseAll(&P);  // (the spec: notes stop, controls back to rest, whenever the zones change)
            resetExpression();
            bend = 0, live[1] = live[2] = live[3] = 0, live[4] = 0.5;
        } else if (number == 6 && rpnMsb[ch] == 0 && rpnLsb[ch] == 0 && isMember(P, ch)) {
            memberRange = std::min(value, 96);
        }
    }

    // every voice let go
    void releaseAll(const Patch* P) {
        for (int k = 0; k < active; k++) {
            SynthVoice& sv = pool[(size_t)order[k]];
            if (P) sv.release(*P, sv.produced);
            else sv.cutAt(sv.produced);
        }
        heldCount = 0;
    }

    // the sounding voices' next frames, from..to of the working-rate mix (voices over: dropped, order kept)
    void renderVoices(const Patch& P, int from, int to) {
        if (to <= from) return;
        int kept = 0;
        for (int k = 0; k < active; k++) {
            SynthVoice& sv = pool[(size_t)order[k]];
            sv.render(P, live, mixL.data() + from, mixR.data() + from, to - from, true);
            if (!sv.finished()) order[kept++] = order[k];
            else if (mono == order[k]) mono = -1;
        }
        active = kept;
    }
};

LiveSynth::LiveSynth() : impl_(std::make_unique<Impl>()) {}
LiveSynth::~LiveSynth() = default;

void LiveSynth::prepare(int sampleRate, int maxBlock) {
    Impl& s = *impl_;
    sampleRate_ = sampleRate > 0 ? sampleRate : 48000;
    s.sampleRate = sampleRate_, s.maxBlock = std::max(1, maxBlock);
    s.pool.resize(MAX_VOICES);
    for (SynthVoice& sv : s.pool) sv.reserve(2.0 * sampleRate_);
    for (Patch& copy : s.automatedCopies) copy.mods.reserve(Impl::MOD_ROOM);
    s.mixL.assign((size_t)s.maxBlock * 2, 0.0f), s.mixR.assign((size_t)s.maxBlock * 2, 0.0f);
    s.down.set(effects::OVERSAMPLING_SOS, 4);
    s.chain.prepareAll(sampleRate_, s.maxBlock);
    s.fxReady = true;
    s.active = 0, s.mono = -1, s.heldCount = 0;
    s.resetExpression();
    util::debugf("synth: live synth ready at %d Hz, blocks of %d, %d voices\n", sampleRate_, s.maxBlock, MAX_VOICES);
}

void LiveSynth::render(const PatchPtr& patch, const NoteEvent* events, int count, float* left, float* right, int frames,
                       double beatSeconds, double bendRange, const Automated* automated, int automatedCount) {
    Impl& s = *impl_;
    if (frames <= 0 || s.pool.empty()) return;
    frames = std::min(frames, s.maxBlock);  // (never past what it was prepared for)
    if (patch && patch.get() != s.patch.get() && (!s.patch || s.retire(s.patch))) {  // (adopted)
        s.patch = patch;
        s.copyAdopted();
    }
    if (!s.patch) return;
    const Patch& P = s.automate(automated, automatedCount);
    s.beatS = beatSeconds > 0 ? beatSeconds : 0.5;
    const int factor = P[QUALITY] >= 0.5 ? 2 : 1;
    if (factor != s.factor) {  // (Quality changed: the voices at the old rate stop; the new rate from here)
        s.active = 0, s.mono = -1;
        s.down.reset();
        s.factor = factor;
    }
    s.live[1] = s.bend * bendRange, s.live[2] = s.bend;
    std::fill(s.mixL.begin(), s.mixL.begin() + frames * factor, 0.0f);
    std::fill(s.mixR.begin(), s.mixR.begin() + frames * factor, 0.0f);
    int at = 0;
    for (int i = 0; i < count; i++) {
        const NoteEvent& e = events[i];
        int frame = std::clamp(e.frame, 0, frames) * factor;
        s.renderVoices(P, at, frame);
        at = std::max(at, frame);
        switch (e.kind) {
        case NoteEvent::On: s.noteOn(P, e); break;
        case NoteEvent::Off: s.noteOff(P, e.key, e.channel); break;
        case NoteEvent::AllOff: s.releaseAll(&P); break;
        default: s.expression(P, e, bendRange); break;
        }
    }
    s.renderVoices(P, at, frames * factor);
    if (factor == 2) {  // (brought down to the rate: low-passed, every other frame kept)
        float* rows[2] = {s.mixL.data(), s.mixR.data()};
        s.down.run(rows, rows, frames * 2);
        for (int k = 0; k < frames; k++) s.mixL[(size_t)k] = s.mixL[(size_t)(2 * k)], s.mixR[(size_t)k] = s.mixR[(size_t)(2 * k)];
    }
    s.chain.update(&P.v[FX_FIRST], s.beatS);
    s.chain.process(s.mixL.data(), s.mixR.data(), frames);
    for (int k = 0; k < frames; k++) left[k] += s.mixL[(size_t)k], right[k] += s.mixR[(size_t)k];
    s.clock += frames * factor;
}

void LiveSynth::allNotesOff(bool now) {
    Impl& s = *impl_;
    if (now) {
        s.active = 0, s.mono = -1, s.heldCount = 0;
        if (s.fxReady) s.chain.clear();
        s.down.reset();
        return;
    }
    s.releaseAll(s.patch.get());
}

bool LiveSynth::sounding() const { return impl_->active > 0 || (impl_->fxReady && impl_->chain.ringing()); }

void LiveSynth::idle() {
    Impl& s = *impl_;
    int tail = s.retiredTail.load(std::memory_order_relaxed);
    while (tail != s.retiredHead.load(std::memory_order_acquire)) {
        s.retired[(size_t)(tail % Impl::RETIRED)].reset();  // (let go here, on the main thread)
        s.retiredTail.store(++tail, std::memory_order_release);
    }
}

}  // namespace subsynth
