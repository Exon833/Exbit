// The note tools' generators (model/note_tools.h): Rhythm, Euclidean, Seed, Shape, Stacks and Riff write new notes
// across [fromS, toS), a step every stepS, on the scale (none: C major). Seeded with std::mt19937 and drawn with
// our own arithmetic (std's distributions differ between platforms), so a seed makes the same notes everywhere.
#include <algorithm>
#include <cmath>
#include <random>

#include "model/chords.h"
#include "model/note_tools.h"

namespace note_tools {

namespace {

// a number 0 … 1 from the generator
double unit(std::mt19937& rng) { return (double)rng() / 4294967296.0; }

// a note from `start`, `length` long (never past `toS`), of `pitch`
void put(std::vector<Note>& out, const Params& p, double start, double length, int pitch, double velocity) {
    if ((int)out.size() >= MAX_MADE) return;
    Note n;
    n.start = start;
    n.end = std::min(p.toS, start + std::max(MIN_LEN, length));
    if (n.end - n.start < MIN_LEN - 1e-9) return;  // (cut off by the span's end)
    n.pitch = std::clamp(pitch, 0, 127);
    n.velocity = std::clamp(std::round(velocity), 1.0, 127.0);
    out.push_back(n);
}

// the scale's pitch classes (none given: C major)
std::set<int> scaleOf(const Params& p) { return p.scale.empty() ? std::set<int>{0, 2, 4, 5, 7, 9, 11} : p.scale; }

// the scale's pitches from p.pitch to p.pitch + p.range (none: p.pitch alone)
std::vector<int> pitchesIn(const Params& p) {
    std::set<int> scale = scaleOf(p);
    std::vector<int> out;
    for (int q = std::max(0, p.pitch); q <= std::min(127, p.pitch + std::max(0, p.range)); ++q)
        if (scale.count(q % 12)) out.push_back(q);
    if (out.empty()) out.push_back(std::clamp(p.pitch, 0, 127));
    return out;
}

// the one of `pitches` (ascending) nearest `target` (the lower of two as near)
int nearestOf(const std::vector<int>& pitches, double target) {
    int best = pitches.front();
    for (int q : pitches)
        if (std::fabs(q - target) < std::fabs(best - target) - 1e-9) best = q;
    return best;
}

// how many steps fit in the span (MAX_MADE at most; 0 for a bad span or step)
int stepCount(const Params& p) {
    if (!(p.stepS >= MIN_LEN) || !(p.toS - p.fromS >= MIN_LEN)) return 0;
    return (int)std::min<double>(MAX_MADE, std::floor((p.toS - p.fromS) / p.stepS + 1e-9));
}

// Rhythm and Euclidean: a pattern of p.steps steps with p.pulses hits, repeated, on p.pitch; Euclidean spreads
// the hits as evenly as they go (Bresenham's line, the same rhythms as Bjorklund's algorithm), Rhythm puts them
// where the seed says
void pattern(const Params& p, std::vector<Note>& out) {
    int length = std::clamp(p.steps, 1, 64), pulses = std::clamp(p.pulses, 0, length);
    std::vector<char> hit(length, 0);
    if (p.tool == Tool::Euclidean) {
        for (int i = 0; i < length; ++i) {
            int shifted = ((i + p.rotation) % length + length) % length;
            hit[i] = (shifted * pulses) % length < pulses;
        }
    } else {
        std::vector<int> order(length);  // (the steps shuffled by the seed: the first `pulses` are hits)
        for (int i = 0; i < length; ++i) order[i] = i;
        std::mt19937 rng(p.seed);
        for (int i = length - 1; i > 0; --i) std::swap(order[i], order[rng() % (uint32_t)(i + 1)]);
        for (int i = 0; i < pulses; ++i) hit[order[i]] = 1;
    }
    for (int s = 0, n = stepCount(p); s < n; ++s)
        if (hit[s % length]) put(out, p, p.fromS + s * p.stepS, p.stepS * p.gate, p.pitch, p.velocity);
}

// Seed: notes on a share (density) of the steps, at random pitches of the scale in the range, 1 to 2 steps long,
// their velocities within ±20 of p.velocity
void seeded(const Params& p, std::vector<Note>& out) {
    std::vector<int> pitches = pitchesIn(p);
    std::mt19937 rng(p.seed);
    for (int s = 0, n = stepCount(p); s < n; ++s) {
        double chance = unit(rng), which = unit(rng), length = unit(rng), loudness = unit(rng);
        if (chance >= p.density) continue;
        put(out, p, p.fromS + s * p.stepS, p.stepS * (length < 0.75 ? 1 : 2) * p.gate,
            pitches[(size_t)(which * (double)pitches.size())], p.velocity + (loudness * 2 - 1) * 20);
    }
}

// Shape: a note every step, its pitch following the contour across the range, on the scale
void shaped(const Params& p, std::vector<Note>& out) {
    std::vector<int> pitches = pitchesIn(p);
    std::mt19937 rng(p.seed);
    int n = stepCount(p);
    double walk = 0.5;
    for (int s = 0; s < n; ++s) {
        double frac = n > 1 ? (double)s / (n - 1) : 0.0, height = frac;
        switch (p.contour) {
        case Contour::Rise: break;
        case Contour::Fall: height = 1 - frac; break;
        case Contour::Arch: height = std::sin(frac * M_PI); break;
        case Contour::Valley: height = 1 - std::sin(frac * M_PI); break;
        case Contour::Wave: height = 0.5 + 0.5 * std::sin(frac * 4 * M_PI); break;
        case Contour::Walk: height = walk = std::clamp(walk + (unit(rng) - 0.5) * 0.4, 0.0, 1.0); break;
        }
        put(out, p, p.fromS + s * p.stepS, p.stepS * p.gate, nearestOf(pitches, p.pitch + height * p.range),
            p.velocity);
    }
}

// the progression's chords (pitches, voice-led one to the next), one a bar across the span
std::vector<std::vector<int>> barChords(const Params& p, int bars, int notes) {
    std::vector<std::vector<int>> out;
    std::vector<int> last;
    for (int degree : chords::progression(p.seed, bars, p.adventure)) {
        last = chords::voiceLead(last, chords::onDegree(degree, p.key, scaleOf(p), p.pitch, notes));
        out.push_back(last);
    }
    return out;
}

// how long a bar is, and how many (begun) bars the span holds
double barS(const Params& p) { return std::max(MIN_LEN, p.beatS * std::max(1, p.beatsPerBar)); }
int barCount(const Params& p) {
    if (!(p.toS - p.fromS >= MIN_LEN)) return 0;
    return (int)std::min<double>(MAX_MADE, std::ceil((p.toS - p.fromS) / barS(p) - 1e-9));
}

// Stacks: a chord a bar, held for the bar
void stacks(const Params& p, std::vector<Note>& out) {
    double bar = barS(p);
    std::vector<std::vector<int>> chordsMade = barChords(p, barCount(p), std::clamp(p.chordNotes, 2, 5));
    for (size_t b = 0; b < chordsMade.size(); ++b)
        for (int q : chordsMade[b]) put(out, p, p.fromS + (double)b * bar, bar, q, p.velocity);
}

// Riff (FL's Riff Machine): the progression's chords broken into a line: on a share (density) of the steps (always
// a bar's first) one of the bar's chord notes, picked by a pattern the seed makes, folded into the range
void riff(const Params& p, std::vector<Note>& out) {
    double bar = barS(p);
    std::vector<std::vector<int>> chordsMade = barChords(p, barCount(p), 3);
    if (chordsMade.empty()) return;
    std::vector<int> pitches = pitchesIn(p);
    std::mt19937 rng(p.seed ^ 0x9e3779b9u);
    int motif[8];  // (which chord note each of 8 steps plays, repeated: a riff, not noise)
    bool rest[8];
    for (int k = 0; k < 8; ++k) motif[k] = (int)(rng() % 4), rest[k] = unit(rng) >= p.density;
    for (int s = 0, n = stepCount(p); s < n; ++s) {
        double t = p.fromS + s * p.stepS;
        size_t b = std::min(chordsMade.size() - 1, (size_t)std::max(0.0, std::floor((t - p.fromS) / bar + 1e-9)));
        bool barStart = std::fabs(std::fmod(t - p.fromS + 1e-9, bar)) < p.stepS * 0.5;
        if (rest[s % 8] && !barStart) continue;
        const std::vector<int>& chord = chordsMade[b];
        int q = chord[(size_t)motif[s % 8] % chord.size()] + (motif[s % 8] == 3 ? 12 : 0);  // (4th: an octave up)
        while (q > p.pitch + p.range && q - 12 >= 0) q -= 12;
        while (q < p.pitch && q + 12 <= 127) q += 12;
        put(out, p, t, p.stepS * p.gate, nearestOf(pitches, q), p.velocity - (barStart ? 0 : 12));
    }
}

}  // namespace

std::vector<Note> generate(const Params& p) {
    std::vector<Note> out;
    switch (p.tool) {
    case Tool::Rhythm: case Tool::Euclidean: pattern(p, out); break;
    case Tool::Seed: seeded(p, out); break;
    case Tool::Shape: shaped(p, out); break;
    case Tool::Stacks: stacks(p, out); break;
    case Tool::Riff: riff(p, out); break;
    default: break;
    }
    return out;
}

}  // namespace note_tools
