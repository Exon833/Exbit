// The space the AI recreation searches for ONE synth note (Milestone 1, docs/research/ai-recreation-plan.md):
// a few of the built-in synth's controls (audio/synth_patch.h) plus the note's velocity and length, each as a
// number 0…1. The patch encoder (ai/recreate/patch_encoder.h) guesses these numbers from a sound and CMA-ES
// (ai/recreate/cma_es.h) refines them; the training data (ai/data/training_examples.h) draws them at random.
// Everything else of the patch stays at Init's value.
#pragma once
#include <cstdint>
#include <random>
#include <string>
#include <vector>

#include "audio/synth_patch.h"

namespace ai {

constexpr int ANALYSIS_RATE = 22050;  // every sound the AI hears or makes is at this rate (half the work of 44.1 kHz)

enum NoteDimension : int {
    WAVE, PULSE_WIDTH, CUTOFF, RESONANCE, FILTER_ENVELOPE_AMOUNT, FILTER_ENVELOPE_DECAY, ATTACK, DECAY, SUSTAIN,
    RELEASE, UNISON_VOICES, UNISON_SPREAD, DISTORTION_DRIVE, REVERB_MIX, VELOCITY, NOTE_LENGTH,
    NOTE_DIMENSIONS
};

// one dimension: the synth control it sets (-1: the note's velocity or length) and the range 0…1 covers
struct NoteDimensionInfo {
    const char* name;
    int synthParameter;
    double lowest, highest;
    bool logarithmic, wholeNumber;
};
const NoteDimensionInfo& noteDimensionInfo(int dimension);

// a synth note as Exbit plays it: its patch and the note
struct SynthNote {
    subsynth::Patch patch;
    double pitch = 60, velocity = 100, lengthSeconds = 0.5;
};

// the note a vector of NOTE_DIMENSIONS numbers (each 0…1, clamped) stands for, at `pitch` (MIDI, may be fractional)
SynthNote synthNoteFromVector(const std::vector<float>& normalisedValues, double pitch);
// a dimension's value as its control has it (seconds, Hz, voices…)
double dimensionValue(int dimension, float normalisedValue);
// a random vector (effects and unison off half of the time, as many real sounds have none)
std::vector<float> randomNoteVector(std::mt19937& randomGenerator);
// the vector as text for the debug log: "wave=Saw cutoff=1.20 kHz …"
std::string describeNoteVector(const std::vector<float>& normalisedValues);

// the note rendered by the built-in synth, mono, exactly `seconds` long (cut, or padded with silence)
std::vector<float> renderSynthNoteMono(const SynthNote& note, int sampleRate, double seconds);

// THE BENCHMARK: single notes of known patches (a pluck, a pad, a bass, a lead…) the tests and `exbit --train`
// recreate and score; made at run time, no audio stored
struct BenchmarkNote {
    const char* name;
    std::vector<float> normalisedValues;
    double pitch;
};
const std::vector<BenchmarkNote>& benchmarkNotes();

}  // namespace ai
