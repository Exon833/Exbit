// The training data: log-mel features and random rendered notes (training_examples.h).
#include "ai/data/training_examples.h"

#include <algorithm>
#include <cmath>

#include "ai/data/note_patch_space.h"
#include "ai/nn/cpu_threads.h"
#include "audio/fft.h"
#include "core/util.h"

namespace ai {

namespace {
constexpr double MEL_LOWEST_HZ = 30, MEL_HIGHEST_HZ = ANALYSIS_RATE / 2.0;

double hzToMel(double hz) { return 2595 * std::log10(1 + hz / 700); }
double melToHz(double mel) { return 700 * (std::pow(10, mel / 2595) - 1); }

// FEATURE_MELS triangular filters over the FFT's bins, each row FEATURE_FFT/2+1 weights
const std::vector<float>& melFilters() {
    static const std::vector<float> filters = [] {
        const int bins = FEATURE_FFT / 2 + 1;
        std::vector<float> weights((size_t)FEATURE_MELS * bins, 0.f);
        std::vector<double> edges;  // FEATURE_MELS + 2 band edges, in Hz
        for (int i = 0; i < FEATURE_MELS + 2; i++)
            edges.push_back(melToHz(hzToMel(MEL_LOWEST_HZ) + (hzToMel(MEL_HIGHEST_HZ) - hzToMel(MEL_LOWEST_HZ)) * i / (FEATURE_MELS + 1)));
        for (int band = 0; band < FEATURE_MELS; band++)
            for (int k = 0; k < bins; k++) {
                double hz = k * (double)ANALYSIS_RATE / FEATURE_FFT, low = edges[(size_t)band], middle = edges[(size_t)band + 1],
                       high = edges[(size_t)band + 2];
                double rise = (hz - low) / (middle - low), fall = (high - hz) / (high - middle);
                weights[(size_t)band * bins + k] = (float)std::max(0.0, std::min(rise, fall));
            }
        return weights;
    }();
    return filters;
}
}  // namespace

// Hann-windowed FFT frames → mel energies → log10, mapped from about −9…3 to −1…1
std::vector<float> logMelFeatures(const std::vector<float>& mono) {
    const size_t length = (size_t)(FEATURE_SECONDS * ANALYSIS_RATE);
    double squares = 0;
    for (size_t i = 0; i < std::min(length, mono.size()); i++) squares += (double)mono[i] * mono[i];
    const double rms = std::sqrt(squares / (double)length), gain = rms > 1e-7 ? FEATURE_RMS / rms : 0;
    const int bins = FEATURE_FFT / 2 + 1, hop = (int)(length / FEATURE_FRAMES);
    static const fft::Plan plan(FEATURE_FFT);
    std::vector<fft::cd> buffer((size_t)FEATURE_FFT);
    std::vector<double> power((size_t)bins);
    std::vector<float> features((size_t)FEATURE_FRAMES * FEATURE_MELS);
    const std::vector<float>& filters = melFilters();
    for (int frame = 0; frame < FEATURE_FRAMES; frame++) {
        for (int i = 0; i < FEATURE_FFT; i++) {
            size_t at = (size_t)frame * hop + (size_t)i;
            double window = 0.5 - 0.5 * std::cos(2 * M_PI * i / FEATURE_FFT);
            buffer[(size_t)i] = at < mono.size() && at < length ? mono[at] * gain * window : 0.0;
        }
        plan.forward(buffer.data());
        for (int k = 0; k < bins; k++) power[(size_t)k] = std::norm(buffer[(size_t)k]);
        for (int band = 0; band < FEATURE_MELS; band++) {
            double energy = 0;
            for (int k = 0; k < bins; k++) energy += filters[(size_t)band * bins + k] * power[(size_t)k];
            features[(size_t)frame * FEATURE_MELS + band] = (float)((std::log10(energy + 1e-9) + 3) / 6);
        }
    }
    return features;
}

// each example from its own generator (seed + index), so the set doesn't depend on how the cores share the work
void makeTrainingExamples(int count, uint64_t seed, std::vector<float>& features, std::vector<float>& answers) {
    const size_t featureSize = (size_t)FEATURE_FRAMES * FEATURE_MELS;
    features.assign((size_t)count * featureSize, 0.f);
    answers.assign((size_t)count * NOTE_DIMENSIONS, 0.f);
    nn::parallelFor((size_t)count, [&](size_t begin, size_t end) {
        util::setThreadQuiet(true);  // (thousands of renders: not one log line each)
        for (size_t i = begin; i < end; i++) {
            std::mt19937 randomGenerator((uint32_t)(seed * 1000003u + i));
            std::vector<float> vector = randomNoteVector(randomGenerator);
            double pitch = std::uniform_real_distribution<double>(33, 86)(randomGenerator);
            std::vector<float> sound = renderSynthNoteMono(synthNoteFromVector(vector, pitch), ANALYSIS_RATE, FEATURE_SECONDS);
            std::vector<float> f = logMelFeatures(sound);
            std::copy(f.begin(), f.end(), features.begin() + (long)(i * featureSize));
            std::copy(vector.begin(), vector.end(), answers.begin() + (long)(i * NOTE_DIMENSIONS));
        }
        util::setThreadQuiet(false);
    }, 1);
}

}  // namespace ai
