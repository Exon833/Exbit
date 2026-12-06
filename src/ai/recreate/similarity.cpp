// The closeness of two sounds on the CPU (similarity.h).
#include "ai/recreate/similarity.h"

#include <algorithm>
#include <cmath>

#include "audio/fft.h"

namespace ai {

// 100·exp(−(distance / SCORE_SCALE)²)
double SimilarityParts::score() const {
    const double scaled = std::max(0.0, distance()) / SCORE_SCALE;
    return 100.0 * std::exp(-scaled * scaled);
}

// Hann-windowed frames, hop fftSize/4, through fft::Plan
std::vector<float> magnitudeSpectrogram(const std::vector<float>& mono, int fftSize, int& frameCount) {
    const int hop = fftSize / 4, bins = fftSize / 2 + 1;
    frameCount = 1 + (int)std::max<int64_t>(0, ((int64_t)mono.size() - fftSize + hop - 1) / hop);
    std::vector<float> magnitudes((size_t)frameCount * bins);
    std::vector<double> window((size_t)fftSize);
    for (int i = 0; i < fftSize; i++) window[(size_t)i] = 0.5 - 0.5 * std::cos(2 * M_PI * i / fftSize);
    fft::Plan plan(fftSize);
    std::vector<fft::cd> buffer((size_t)fftSize);
    for (int frame = 0; frame < frameCount; frame++) {
        for (int i = 0; i < fftSize; i++) {
            size_t at = (size_t)frame * hop + (size_t)i;
            buffer[(size_t)i] = at < mono.size() ? mono[at] * window[(size_t)i] : 0.0;
        }
        plan.forward(buffer.data());
        for (int k = 0; k < bins; k++) magnitudes[(size_t)frame * bins + (size_t)k] = (float)std::abs(buffer[(size_t)k]);
    }
    return magnitudes;
}

// RMS per window, in dB (silence: -120)
std::vector<float> loudnessEnvelopeDb(const std::vector<float>& mono, int sampleRate) {
    const size_t window = std::max<size_t>(1, (size_t)(LOUDNESS_WINDOW_SECONDS * sampleRate));
    std::vector<float> levels;
    for (size_t start = 0; start < mono.size(); start += window) {
        double sum = 0;
        size_t end = std::min(mono.size(), start + window);
        for (size_t i = start; i < end; i++) sum += (double)mono[i] * mono[i];
        levels.push_back((float)(10 * std::log10(std::max(sum / window, 1e-12))));
    }
    return levels;
}

// spectral convergence and log-magnitude distance of one resolution, added in (averaged over the resolutions)
void addSpectralDistance(const float* targetMagnitudes, const float* candidateMagnitudes, size_t values,
                         SimilarityParts& parts) {
    float loudest = 0;
    for (size_t i = 0; i < values; i++) loudest = std::max(loudest, targetMagnitudes[i]);
    const double floor = std::max(1e-9, loudest * std::pow(10.0, -SIMILARITY_FLOOR_DB / 20));
    double differenceSquared = 0, targetSquared = 0, logDifference = 0;
    size_t heard = 0;  // (bins over the floor in either: the silent ones would only water the mean down)
    for (size_t i = 0; i < values; i++) {
        double t = targetMagnitudes[i], c = candidateMagnitudes[i];
        differenceSquared += (t - c) * (t - c);
        targetSquared += t * t;
        if (std::max(t, c) <= floor) continue;
        logDifference += std::fabs(std::log(std::max(t, floor)) - std::log(std::max(c, floor)));
        heard++;
    }
    // (a silent target: anything heard counts fully)
    parts.spectralConvergence += (targetSquared > 0 ? std::sqrt(differenceSquared / targetSquared) : (differenceSquared > 0 ? 1.0 : 0.0)) /
                                 SIMILARITY_RESOLUTIONS;
    parts.logMagnitude += (heard ? logDifference / heard : 0) / SIMILARITY_RESOLUTIONS;
}

// mean |dB difference| over 20 dB, each floored SIMILARITY_FLOOR_DB under the target's peak
double loudnessDistance(const std::vector<float>& targetDb, const std::vector<float>& candidateDb) {
    const size_t windows = std::max(targetDb.size(), candidateDb.size());
    if (!windows) return 0;
    float peak = -120;
    for (float level : targetDb) peak = std::max(peak, level);
    const double floor = peak - SIMILARITY_FLOOR_DB;
    double sum = 0;
    size_t heard = 0;  // (windows over the floor in either)
    for (size_t i = 0; i < windows; i++) {
        double t = i < targetDb.size() ? targetDb[i] : -120, c = i < candidateDb.size() ? candidateDb[i] : -120;
        if (std::max(t, c) <= floor) continue;
        sum += std::fabs(std::max(t, floor) - std::max(c, floor));
        heard++;
    }
    return heard ? sum / heard / 20 : 0;
}

// both sounds the longer's length, then every resolution and the loudness
SimilarityParts compareSounds(const std::vector<float>& target, const std::vector<float>& candidate, int sampleRate) {
    const size_t length = std::max(target.size(), candidate.size());
    std::vector<float> paddedTarget = target, paddedCandidate = candidate;
    paddedTarget.resize(length, 0.f), paddedCandidate.resize(length, 0.f);
    SimilarityParts parts;
    for (int fftSize : SIMILARITY_FFT_SIZES) {
        int frames = 0;
        std::vector<float> targetMagnitudes = magnitudeSpectrogram(paddedTarget, fftSize, frames);
        std::vector<float> candidateMagnitudes = magnitudeSpectrogram(paddedCandidate, fftSize, frames);
        addSpectralDistance(targetMagnitudes.data(), candidateMagnitudes.data(), targetMagnitudes.size(), parts);
    }
    parts.loudness = loudnessDistance(loudnessEnvelopeDb(paddedTarget, sampleRate), loudnessEnvelopeDb(paddedCandidate, sampleRate));
    return parts;
}

// the score of compareSounds
double closenessScore(const std::vector<float>& target, const std::vector<float>& candidate, int sampleRate) {
    return compareSounds(target, candidate, sampleRate).score();
}

}  // namespace ai
