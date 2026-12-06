// The AI recreation's yardstick (ai/recreate/similarity.h) and its single-note space (ai/data/note_patch_space.h):
// a sound scores 100 against itself, a little less against a near copy, far less against another patch or silence;
// the score falls as a control moves away; the benchmark notes render, sound, and differ from one another.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "ai/data/note_patch_space.h"
#include "ai/recreate/similarity.h"
#include "check.h"

using namespace ai;

namespace {
// the benchmark note `index` rendered for 2 s at the analysis rate, a dimension changed by `change` (none: -1)
std::vector<float> benchmarkSound(size_t index, int dimension = -1, float change = 0) {
    std::vector<float> values = benchmarkNotes()[index].normalisedValues;
    if (dimension >= 0) values[(size_t)dimension] = std::clamp(values[(size_t)dimension] + change, 0.f, 1.f);
    return renderSynthNoteMono(synthNoteFromVector(values, benchmarkNotes()[index].pitch), ANALYSIS_RATE, 2.0);
}
}  // namespace

int main() {
    // every benchmark note sounds, scores 100 against itself, and far less against the others
    std::vector<std::vector<float>> sounds;
    for (size_t i = 0; i < benchmarkNotes().size(); i++) {
        sounds.push_back(benchmarkSound(i));
        double peak = 0;
        for (float v : sounds.back()) peak = std::max(peak, (double)std::fabs(v));
        printf("%-20s peak %.3f  %s\n", benchmarkNotes()[i].name, peak,
               describeNoteVector(benchmarkNotes()[i].normalisedValues).c_str());
        CHECK(peak > 0.01 && peak < 4);
        CHECK_NEAR(closenessScore(sounds.back(), sounds.back(), ANALYSIS_RATE), 100, 1e-9);
    }
    double highestOther = 0;
    for (size_t a = 0; a < sounds.size(); a++)
        for (size_t b = 0; b < sounds.size(); b++)
            if (a != b) highestOther = std::max(highestOther, closenessScore(sounds[a], sounds[b], ANALYSIS_RATE));
    printf("highest score between two different benchmark notes: %.1f\n", highestOther);
    CHECK(highestOther < 30);

    // silence against a note, and a note against silence: nowhere near
    std::vector<float> silence(sounds[0].size(), 0.f);
    printf("silence: %.1f / %.1f\n", closenessScore(sounds[0], silence, ANALYSIS_RATE),
           closenessScore(silence, sounds[0], ANALYSIS_RATE));
    CHECK(closenessScore(sounds[0], silence, ANALYSIS_RATE) < 10);
    CHECK(closenessScore(silence, sounds[0], ANALYSIS_RATE) < 10);
    CHECK_NEAR(closenessScore(silence, silence, ANALYSIS_RATE), 100, 1e-9);

    // the score falls steadily (the square bass) as the cutoff, the decay or the release moves away; a tiny change still scores high
    for (int dimension : {(int)CUTOFF, (int)DECAY, (int)RELEASE}) {
        double previous = 100;
        printf("%-10s", noteDimensionInfo(dimension).name);
        for (float change : {0.01f, 0.05f, 0.15f, 0.3f}) {
            double score = closenessScore(sounds[1], benchmarkSound(1, dimension, change), ANALYSIS_RATE);
            printf("  %+.2f: %5.1f", change, score);
            CHECK(score < previous + 0.5);
            if (change == 0.01f) CHECK(score > 95);
            previous = score;
        }
        printf("\n");
        if (dimension == CUTOFF) CHECK(previous < 50);  // (the decay and the release: less heard in a held bass)
    }
    // a different length (padded with silence) is compared, not refused
    std::vector<float> shorter(sounds[1].begin(), sounds[1].begin() + (long)sounds[1].size() / 6);
    CHECK(closenessScore(sounds[1], shorter, ANALYSIS_RATE) < 100);

    // the vector maps onto the controls as described
    SynthNote note = synthNoteFromVector(std::vector<float>(NOTE_DIMENSIONS, 0.f), 60);
    CHECK(note.patch[subsynth::O1_WAVE] == subsynth::SINE);
    CHECK_NEAR(note.patch[subsynth::CUTOFF], 80, 1e-9);
    CHECK(note.patch[subsynth::FX_FIRST + subsynth::fx::FX_REVERB_ON] == 0);
    note = synthNoteFromVector(std::vector<float>(NOTE_DIMENSIONS, 1.f), 60);
    CHECK(note.patch[subsynth::O1_WAVE] == subsynth::PULSE);
    CHECK(note.patch[subsynth::UNISON] == 7);
    CHECK(note.patch[subsynth::FX_FIRST + subsynth::fx::FX_REVERB_ON] == 1);
    CHECK_NEAR(note.velocity, NOTE_VELOCITY, 1e-9);
    TEST_MAIN_END();
}
