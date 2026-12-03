#include "model/chords.h"

#include <algorithm>
#include <cstdlib>
#include <random>

#include "audio/midi_effects.h"

namespace chords {

namespace {

struct Template {
    const char* suffix;
    std::vector<int> intervals;  // from the root, ascending
};

// the chords named, most usual first (it decides between two names of the same notes)
const std::vector<Template>& templates() {
    static const std::vector<Template> all = {
        {"", {0, 4, 7}},         {"m", {0, 3, 7}},           {"7", {0, 4, 7, 10}},     {"maj7", {0, 4, 7, 11}},
        {"m7", {0, 3, 7, 10}},   {"dim", {0, 3, 6}},         {"m7b5", {0, 3, 6, 10}},  {"dim7", {0, 3, 6, 9}},
        {"aug", {0, 4, 8}},      {"sus4", {0, 5, 7}},        {"sus2", {0, 2, 7}},      {"6", {0, 4, 7, 9}},
        {"m6", {0, 3, 7, 9}},    {"add9", {0, 2, 4, 7}},     {"madd9", {0, 2, 3, 7}},  {"mMaj7", {0, 3, 7, 11}},
        {"9", {0, 2, 4, 7, 10}}, {"maj9", {0, 2, 4, 7, 11}}, {"m9", {0, 2, 3, 7, 10}}, {"7sus4", {0, 5, 7, 10}},
        {"7", {0, 4, 10}},       {"maj7", {0, 4, 11}},       {"m7", {0, 3, 10}},       {"5", {0, 7}},
    };
    return all;
}

// a number 0 … 1 from the generator (the same on every platform, unlike std's distributions)
double unit(std::mt19937& rng) { return (double)rng() / 4294967296.0; }

}  // namespace

std::string name(const std::vector<int>& pitches) {
    if (pitches.empty()) return "";
    std::set<int> classes;
    for (int p : pitches) classes.insert(((p % 12) + 12) % 12);
    if (classes.size() < 2) return "";
    int bass = ((*std::min_element(pitches.begin(), pitches.end()) % 12) + 12) % 12;
    for (bool rootInBass : {true, false})
        for (const Template& t : templates())
            for (int root : classes) {
                if (rootInBass != (root == bass) || t.intervals.size() != classes.size()) continue;
                std::vector<int> intervals;
                for (int c : classes) intervals.push_back((c - root + 12) % 12);
                std::sort(intervals.begin(), intervals.end());
                if (intervals != t.intervals) continue;
                std::string out = std::string(midi_effects::KEYS[root]) + t.suffix;
                return root == bass ? out : out + "/" + midi_effects::KEYS[bass];
            }
    return "";
}

std::vector<int> progression(uint32_t seed, int count, double adventure) {
    // how likely each degree follows each (I ii iii IV V vi vii): the usual moves of pop and classical harmony
    static const double MOVES[7][7] = {
        {0, 2, 1, 4, 4, 3, 0.5}, {1, 0, 1, 1, 5, 1, 1},     {1, 1, 0, 2, 1, 4, 0.5}, {3, 2, 1, 0, 4, 1, 1},
        {5, 1, 1, 1, 0, 3, 0.5}, {1, 3, 1, 4, 2, 0, 0.5}, {4, 0.5, 1, 0.5, 1, 1, 0},
    };
    double a = std::clamp(adventure, 0.0, 1.0);
    std::mt19937 rng(seed);
    std::vector<int> out;
    int degree = 0;
    for (int k = 0; k < count; ++k) {
        out.push_back(degree);
        double weights[7], total = 0;
        for (int next = 0; next < 7; ++next)
            total += weights[next] = next == degree ? 0.0 : MOVES[degree][next] * (1 - a) + 2.0 * a;
        double pick = unit(rng) * total;
        int next = 0;
        while (next < 6 && (pick -= weights[next]) >= 0) ++next;
        if (weights[next] == 0) next = (degree + 4) % 7;  // (fell off the end on rounding: to the fifth)
        degree = next;
    }
    return out;
}

std::vector<int> onDegree(int degree, int key, const std::set<int>& scale, int low, int notes) {
    std::set<int> steps = scale.empty() ? midi_effects::scaleSteps(((key % 12) + 12) % 12, "Major") : scale;
    std::vector<int> fromKey;  // the scale's pitch classes from its root up
    for (int i = 0; i < 12; ++i)
        if (steps.count((key + i) % 12)) fromKey.push_back((key + i) % 12);
    if (fromKey.empty()) return {};
    int pc = fromKey[(size_t)(((degree % (int)fromKey.size()) + (int)fromKey.size()) % (int)fromKey.size())];
    int root = std::clamp(low, 0, 127);
    while (root < 127 && root % 12 != pc) ++root;
    return midi_effects::inScaleChord(root, steps, notes);
}

std::vector<int> voiceLead(const std::vector<int>& previous, std::vector<int> chord) {
    std::sort(chord.begin(), chord.end());
    if (previous.empty() || chord.empty()) return chord;
    std::vector<int> before = previous;
    std::sort(before.begin(), before.end());
    std::vector<int> best = chord;
    long bestCost = -1;
    for (size_t inversion = 0; inversion < chord.size(); ++inversion) {
        std::vector<int> inverted = chord;
        for (size_t k = 0; k < inversion; ++k) inverted[k] += 12;
        std::sort(inverted.begin(), inverted.end());
        for (int octave = -3; octave <= 3; ++octave) {
            long cost = 0;
            bool fits = true;
            for (size_t k = 0; k < inverted.size(); ++k) {
                int p = inverted[k] + 12 * octave;
                fits = fits && p >= 0 && p <= 127;
                cost += std::abs(p - before[std::min(k * before.size() / inverted.size(), before.size() - 1)]);
            }
            if (!fits || (bestCost >= 0 && cost >= bestCost)) continue;
            bestCost = cost;
            best = inverted;
            for (int& p : best) p += 12 * octave;
        }
    }
    return best;
}

}  // namespace chords
