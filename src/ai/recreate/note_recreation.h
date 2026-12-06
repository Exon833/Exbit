// Recreating ONE synth note from a sound (Milestone 1 of docs/research/ai-recreation-plan.md):
//   1. LISTEN: the sound at the analysis rate, mono; where the note starts and ends (its level against its peak);
//      its pitch (YIN, audio/scope.h).
//   2. GUESS: the patch encoder (patch_encoder.h) hears its log-mel features and guesses the settings; each of the
//      four waves is tried with that guess.
//   3. REFINE: CMA-ES (cma_es.h) over the settings but the wave: each population rendered by the built-in synth on the
//      CPU's cores at the sound's own rate (the synth isn't quite the same at every rate) and brought to the analysis
//      rate as the sound was, brought to its level, scored against it on the GPU (similarity_batch.h; no GPU: the CPU).
//      First a search with each wave (a tenth of the budget at most each: a lowpassed pulse and a bright triangle are
//      different valleys), then one with one unison voice fewer and one more (a count as well), then restarts from the best (with steps of different sizes in turn); stopped at the budget,
//      at a near-perfect score, when three restarts in a row gain nothing, or when cancelled.
// The result: the best patch and note, its score (similarity.h's 0–100), the gain that matches the level (the new
// track's volume), and both sounds for listening. Runs on the caller's thread (a dialog's worker), never the audio
// thread; progress is reported as it goes.
#pragma once
#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "ai/data/note_patch_space.h"
#include "audio/dsp.h"

namespace ai {

constexpr double MAX_TARGET_SECONDS = 4.0;   // a longer sound: its first 4 s from the note's start
constexpr double LEAD_SECONDS = 0.005;       // the target starts this long before the note (its level's first rise)

struct RecreationProgress {
    double fraction = 0;       // 0…1 of the time budget
    double bestScore = 0;      // 0…100
    int evaluations = 0;
    std::string stage;         // "Listening", "Guessing", "Refining"
};

struct RecreationSettings {
    double secondsBudget = 30;
    bool useGpu = true;                         // false: the CPU even when there is a GPU
    const std::atomic<bool>* cancel = nullptr;  // set: stop soon, keeping the best so far
    std::function<void(const RecreationProgress&)> progress;
    uint32_t seed = 1;
};

struct RecreationResult {
    bool ok = false;
    std::string error;            // why not (a silent sound…)
    std::string device;           // what scored it: a GPU's name or "CPU"
    std::string notes;            // fallbacks taken ("No GPU: …", "no clear pitch: C4", "no encoder weights: …")
    SynthNote note;               // the recreation (its pitch fractional: a MIDI note and cents)
    std::vector<float> settings;  // its NOTE_DIMENSIONS values
    double score = 0, guessScore = 0;  // the result's, and the encoder's first guess's
    double gainDb = 0;            // the level matched: the new track's volume
    double onsetSeconds = 0;      // where the note starts in the sound (`target` starts LEAD_SECONDS before it)
    int evaluations = 0;
    double seconds = 0;
    std::vector<float> target, recreation;  // mono at ANALYSIS_RATE, from the onset (the recreation at gainDb)
};

// mono at `sampleRate` at ANALYSIS_RATE (a higher rate low-passed first, so little above the analysis rate's Nyquist
// folds down), and interleaved stereo the same way
std::vector<float> toAnalysisRate(const std::vector<float>& mono, int sampleRate);
std::vector<float> monoAtAnalysisRate(const AudioBuffer& audio, int sampleRate);
// recreate the note in interleaved stereo audio at `sampleRate`
RecreationResult recreateNote(const AudioBuffer& audio, int sampleRate, const RecreationSettings& settings);

}  // namespace ai
