// The patch encoder's training data (docs/research/ai-recreation-plan.md, "Data generator"): random single synth
// notes (note_patch_space.h) rendered by Exbit's own synth on the processor's cores, each with its exact answer (the
// vector that made it), and the features the network hears: a log-mel spectrogram. No downloaded audio or weights.
#pragma once
#include <cstdint>
#include <vector>

namespace ai {

constexpr double FEATURE_SECONDS = 2.0;   // the encoder hears a sound's first 2 s
constexpr int FEATURE_FRAMES = 64, FEATURE_MELS = 64;
constexpr int FEATURE_FFT = 1024;
constexpr double FEATURE_RMS = 0.05;      // every sound brought to this level first (the level is the track's volume)

// FEATURE_FRAMES × FEATURE_MELS log-mel values (frames FEATURE_SECONDS / FEATURE_FRAMES apart, mel bands 30 Hz to
// 11 kHz, HTK's mel scale), scaled to about −1…1, of a mono sound at ANALYSIS_RATE (its first FEATURE_SECONDS; the
// sound brought to FEATURE_RMS first)
std::vector<float> logMelFeatures(const std::vector<float>& mono);

// `count` examples drawn from the seed (the same seed, the same examples): features (count × FEATURE_FRAMES ×
// FEATURE_MELS) and answers (count × NOTE_DIMENSIONS), rendered in parallel on every core
void makeTrainingExamples(int count, uint64_t seed, std::vector<float>& features, std::vector<float>& answers);

}  // namespace ai
