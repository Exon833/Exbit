// How close a recreation sounds to its target: the AI recreation's yardstick (Phase 0 of
// docs/research/ai-recreation-plan.md), shown to the user as a 0–100 closeness score.
//
// MULTI-RESOLUTION STFT DISTANCE (as Parallel WaveGAN's loss, Yamamoto et al. 2020, arXiv 1910.11480, and
// kan-bayashi's stft_loss.py): Hann-windowed magnitude spectrograms at FFT sizes 512, 1024 and 2048 (hop a quarter of
// the size), each frame's bins pooled into SIMILARITY_BANDS mel-spaced bands up to 10 kHz (their energies added, as
// auraloss's mel-scaled STFT loss, Steinmetz & Reiss 2020) and averaged over 200 ms: the noise-like fine structure of a
// reverb's tail or of unison's beating differs from one rendering to the next (other phases, another sample rate)
// while the sound is the same; the smoothed bands keep its shape. At each size a quarter of the
// spectral convergence ‖S−Ŝ‖/‖S‖ and the mean |ln S − ln Ŝ| (magnitudes floored 60 dB under the target's loudest band,
// the mean over the bands above it in either), averaged over the sizes. LOUDNESS: the
// mean difference of the two sounds' level per 50 ms (dB, floored 60 dB under the target's peak; windows above it
// in either), over 20 dB.
// SCORE: 100·exp(−(distance / SCORE_SCALE)²): 100 the same sound, about 96 at a distance of 0.2 (a near copy: the same
// patch with other unison phases, or rendered at another rate, is 0.2–0.35), under 10 at 1.5 (another patch).
#pragma once
#include <vector>

namespace ai {

constexpr int SIMILARITY_FFT_SIZES[] = {512, 1024, 2048};
constexpr int SIMILARITY_RESOLUTIONS = 3;
constexpr int SIMILARITY_BANDS = 96;           // mel-spaced, 20 Hz to SIMILARITY_HIGHEST_HZ (a band with no bin: unused)
constexpr double SIMILARITY_HIGHEST_HZ = 10000; // (above it: left out, as a sound from a higher rate is low-passed there)
constexpr double SIMILARITY_SMOOTHING_SECONDS = 0.2;   // each band's energy averaged over this much time
constexpr double SPECTRAL_CONVERGENCE_WEIGHT = 0.25;   // (its linear energies follow unison's beating more than the log)
constexpr double SIMILARITY_FLOOR_DB = 60;     // under the target's loudest: counted as silence
constexpr double LOUDNESS_WINDOW_SECONDS = 0.05;
constexpr double SCORE_SCALE = 1.0;            // distance at which the score has fallen to 37

struct SimilarityParts {
    double spectralConvergence = 0, logMagnitude = 0, loudness = 0;
    double distance() const { return spectralConvergence + logMagnitude + loudness; }
    double score() const;  // 0…100
};

// the score of a distance: 100·exp(−(distance / SCORE_SCALE)²)
double scoreForDistance(double distance);
// frames × (fftSize/2 + 1) magnitudes, Hann window, hop fftSize/4; the sound padded with silence to fill a frame
std::vector<float> magnitudeSpectrogram(const std::vector<float>& mono, int fftSize, int& frameCount);
// the level per LOUDNESS_WINDOW_SECONDS, in dB (RMS)
std::vector<float> loudnessEnvelopeDb(const std::vector<float>& mono, int sampleRate);
// the distance's parts, the shorter sound padded with silence to the longer's length (CPU)
SimilarityParts compareSounds(const std::vector<float>& target, const std::vector<float>& candidate, int sampleRate);
// compareSounds(...).score()
double closenessScore(const std::vector<float>& target, const std::vector<float>& candidate, int sampleRate);

// the spectral half of compareSounds from two spectrograms (frames × (fftSize/2 + 1)), any device's: shared by the
// CPU and the GPU paths (similarity_batch.cpp) so both measure alike
void addSpectralDistance(const float* targetMagnitudes, const float* candidateMagnitudes, int frames, int fftSize,
                         int sampleRate, SimilarityParts& parts);
// the loudness half from the two envelopes (dB), the shorter's missing windows counted as silence
double loudnessDistance(const std::vector<float>& targetDb, const std::vector<float>& candidateDb);

}  // namespace ai
