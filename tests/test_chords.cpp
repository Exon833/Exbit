// model/chords: chord names (root position, inversions as slash chords, sevenths, symmetric chords named from their
// lowest note, nothing for a single pitch or an unknown set), progressions (seeded, from I, every degree reachable
// when adventurous), chords on a degree (in the scale, from the octave asked), and voice leading (the inversion
// that moves least).
#include <cstdlib>
#include <set>
#include <vector>

#include "audio/midi_effects.h"
#include "check.h"
#include "model/chords.h"

// the total movement from one chord to the next (lowest to lowest)
static int movement(const std::vector<int>& a, const std::vector<int>& b) {
    int total = 0;
    for (size_t k = 0; k < a.size() && k < b.size(); ++k) total += std::abs(a[k] - b[k]);
    return total;
}

static void testNames() {
    CHECK(chords::name({60, 64, 67}) == "C");
    CHECK(chords::name({57, 60, 64}) == "Am");
    CHECK(chords::name({64, 67, 72}) == "C/E");
    CHECK(chords::name({55, 59, 62, 65}) == "G7");
    CHECK(chords::name({60, 64, 67, 71}) == "Cmaj7");
    CHECK(chords::name({59, 62, 65}) == "Bdim");
    CHECK(chords::name({62, 67, 69}) == "Dsus4");
    CHECK(chords::name({60, 64, 67, 69}) == "C6");    // (the same notes as Am7: the bass decides)
    CHECK(chords::name({57, 60, 64, 67}) == "Am7");
    CHECK(chords::name({60, 64, 68}) == "Caug");      // (symmetric: named from the lowest note)
    CHECK(chords::name({48, 60, 64, 67, 72}) == "C");  // (doublings and octaves don't matter)
    CHECK(chords::name({60}) == "" && chords::name({60, 72}) == "" && chords::name({}) == "");
    CHECK(chords::name({60, 61, 62}) == "");  // (no chord)
}

static void testProgressions() {
    std::vector<int> a = chords::progression(7, 8, 0.3), b = chords::progression(7, 8, 0.3);
    CHECK(a == b && a.size() == 8 && a[0] == 0);
    for (size_t k = 1; k < a.size(); ++k) CHECK(a[k] != a[k - 1] && a[k] >= 0 && a[k] < 7);
    std::set<std::vector<int>> seen;
    for (uint32_t s = 0; s < 20; ++s) seen.insert(chords::progression(s, 4, 0.3));
    CHECK(seen.size() > 5);  // (seeds give different progressions)
    std::set<int> reached;
    for (uint32_t s = 0; s < 50; ++s)
        for (int d : chords::progression(s, 8, 1.0)) reached.insert(d);
    CHECK(reached.size() == 7);
    CHECK(chords::progression(1, 0, 0.5).empty());
}

static void testDegreesAndVoiceLeading() {
    std::set<int> cMajor = midi_effects::scaleSteps(0, "Major");
    CHECK((chords::onDegree(0, 0, cMajor, 48) == std::vector<int>{48, 52, 55}));       // C
    CHECK((chords::onDegree(5, 0, cMajor, 48) == std::vector<int>{57, 60, 64}));       // Am
    CHECK((chords::onDegree(4, 0, cMajor, 48, 4) == std::vector<int>{55, 59, 62, 65}));  // G7
    CHECK((chords::onDegree(0, 0, {}, 60) == std::vector<int>{60, 64, 67}));  // (no scale: major)
    std::set<int> aMinor = midi_effects::scaleSteps(9, "Minor");
    CHECK(chords::name(chords::onDegree(0, 9, aMinor, 48)) == "Am");
    CHECK(chords::name(chords::onDegree(3, 9, aMinor, 48)) == "Dm");
    // C to F: F/C, the least movement (0 + 1 + 2)
    std::vector<int> f = chords::voiceLead({60, 64, 67}, {65, 69, 72});
    CHECK((f == std::vector<int>{60, 65, 69}));
    CHECK(movement({60, 64, 67}, f) == 3);
    CHECK(chords::name(f) == "F/C");
    // nothing before it: the chord as it is (sorted); never outside 0 … 127
    CHECK((chords::voiceLead({}, {67, 60, 64}) == std::vector<int>{60, 64, 67}));
    for (int p : chords::voiceLead({120, 124, 127}, {0, 4, 7})) CHECK(p >= 0 && p <= 127);
    // a progression voice-led: each chord within a few semitones of the last
    std::vector<int> last;
    for (int d : chords::progression(3, 16, 0.5)) {
        std::vector<int> next = chords::voiceLead(last, chords::onDegree(d, 0, cMajor, 48));
        if (!last.empty()) CHECK(movement(last, next) <= 9);
        last = next;
    }
}

int main() {
    testNames();
    testProgressions();
    testDegreesAndVoiceLeading();
    TEST_MAIN_END();
}
