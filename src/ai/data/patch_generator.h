// Random synth sounds for the AI to learn from (plan v2, phase A): seeded patches over the whole patch space
// (patch_space.h) drawn three ways, each played as one note at ANALYSIS_RATE and checked (finite, not silent, not
// clipping, of bounded length); a patch failing the checks is drawn again, a few times, then a known-good one (Init)
// takes its place. A curriculum level limits the sections in play, from one oscillator, filter and envelope to all.
// The same seed and settings always give the same sound.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "ai/data/note_patch_space.h"
#include "ai/data/patch_space.h"

namespace workers {
class Pool;
}

namespace ai {

enum class GeneratorMode {
    PresetPrior,      // each control and routing drawn as the shipped presets have them (read at run time), a little
                      // smoothed, sometimes from its whole range instead, so every value stays reachable
    PerturbedPreset,  // a shipped preset with some controls and routings nudged
    FullyRandom       // every control and routing anywhere in its range (the synth's own scale)
};

constexpr int CURRICULUM_LEVELS = 6;  // 1: Osc 1, Filter 1, Env 1 … 6: every section

struct GeneratorSettings {
    GeneratorMode mode = GeneratorMode::PresetPrior;
    int curriculumLevel = CURRICULUM_LEVELS;
    int maximumTries = 32;          // draws before the fallback (one too long is refused before it is rendered)
    double maximumSeconds = 12.0;   // the note, its release and its effects' tail together at most (Env 1's longest
                                    // release, 10 s, stays reachable)
};

// a sound drawn by the generator: its note (patch, pitch, velocity, length) and that note at ANALYSIS_RATE, mono
struct GeneratedSound {
    SynthNote note;
    std::vector<float> mono;
    int tries = 0;          // draws it took
    bool fallback = false;  // every draw failed: Init's patch instead
};

// the first curriculum level a section ("Osc 2", "LFO 3", "Reverb"… or a source's name: "Velocity") plays at
int curriculumLevelOf(const char* section);
// the shipped presets as representations (data/presets/synth/**, loaded once; none: an empty list)
const std::vector<PatchRepresentation>& shippedPresetRepresentations();
// one draw of a note from the seed, not yet rendered or checked
SynthNote drawSynthNote(uint64_t seed, const GeneratorSettings& settings);
// why a stereo render (interleaved) fails the checks, "" when it passes
std::string renderProblem(const std::vector<float>& interleavedStereo);
// a checked sound from the seed (drawn again with the next tries' seeds until it passes)
GeneratedSound generateSound(uint64_t seed, const GeneratorSettings& settings);
// `count` sounds, seeds firstSeed… in order, rendered on the pool's threads (no log line per render)
std::vector<GeneratedSound> generateSounds(uint64_t firstSeed, int count, const GeneratorSettings& settings,
                                           workers::Pool& pool);

}  // namespace ai
