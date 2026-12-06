// A population's closeness to the target, its spectrograms made on the GPU (similarity_batch.h).
#include "ai/recreate/similarity_batch.h"

#include <cmath>
#include <map>
#include <mutex>

#include "ai/nn/cpu_threads.h"
#include "ai/nn/tensor_ops.h"

namespace ai {

namespace {
// the Hann-windowed DFT as a matrix (fftSize × 2·bins: the cosines, then the negated sines), once per device and size
const nn::Tensor& dftBasis(gpu::Device* device, int fftSize) {
    static std::mutex mutex;
    static std::map<std::pair<gpu::Device*, int>, nn::Tensor> bases;
    std::lock_guard<std::mutex> lock(mutex);
    nn::Tensor& basis = bases[{device, fftSize}];
    if (basis.shape.empty()) {
        const int bins = fftSize / 2 + 1;
        std::vector<float> values((size_t)fftSize * 2 * bins);
        for (int n = 0; n < fftSize; n++) {
            const double window = 0.5 - 0.5 * std::cos(2 * M_PI * n / fftSize);
            for (int k = 0; k < bins; k++) {
                const double angle = 2 * M_PI * (double)((int64_t)n * k % fftSize) / fftSize;
                values[(size_t)n * 2 * bins + (size_t)k] = (float)(window * std::cos(angle));
                values[(size_t)n * 2 * bins + (size_t)(bins + k)] = (float)(-window * std::sin(angle));
            }
        }
        basis = nn::tensorFrom({fftSize, 2 * bins}, values, device);
    }
    return basis;
}
}  // namespace

std::vector<SimilarityParts> compareMany(const std::vector<float>& target, const std::vector<std::vector<float>>& candidates,
                                         int sampleRate, gpu::Device* device) {
    size_t length = target.size();
    for (const auto& c : candidates) length = std::max(length, c.size());
    std::vector<float> paddedTarget = target;
    paddedTarget.resize(length, 0.f);
    std::vector<SimilarityParts> parts(candidates.size());
    if (!device) {
        nn::parallelFor(candidates.size(), [&](size_t begin, size_t end) {
            for (size_t i = begin; i < end; i++) parts[i] = compareSounds(paddedTarget, candidates[i], sampleRate);
        }, 1);
        return parts;
    }
    const int count = (int)candidates.size();
    for (int fftSize : SIMILARITY_FFT_SIZES) {
        const int hop = fftSize / 4, bins = fftSize / 2 + 1;
        int frames = 0;
        std::vector<float> targetMagnitudes = magnitudeSpectrogram(paddedTarget, fftSize, frames);
        const int paddedLength = (frames - 1) * hop + fftSize;  // (silence after the end, as magnitudeSpectrogram has)
        std::vector<float> signals((size_t)count * paddedLength, 0.f);
        for (int c = 0; c < count; c++)
            std::copy(candidates[(size_t)c].begin(), candidates[(size_t)c].begin() + (long)std::min<size_t>(candidates[(size_t)c].size(), paddedLength),
                      signals.begin() + (long)c * paddedLength);
        nn::ConvolutionShape shape;
        shape.batch = count, shape.width = paddedLength, shape.kernelWidth = fftSize, shape.strideWidth = hop;
        nn::Tensor sound = nn::tensorFrom({count, paddedLength}, signals, device);
        nn::Tensor columns = nn::makeTensor({count * frames, fftSize}, device);
        nn::Tensor spectrum = nn::makeTensor({count * frames, 2 * bins}, device);
        nn::Tensor magnitudes = nn::makeTensor({count * frames, bins}, device);
        nn::imageToColumns(sound, columns, shape);
        nn::matmul(columns, dftBasis(device, fftSize), spectrum);
        nn::elementwise(ELEMENTWISE_PAIR_MAGNITUDE, spectrum, nullptr, magnitudes);
        std::vector<float> all = magnitudes.values();
        for (int c = 0; c < count; c++)
            addSpectralDistance(targetMagnitudes.data(), all.data() + (size_t)c * frames * bins, frames, fftSize, sampleRate,
                                parts[(size_t)c]);
    }
    const std::vector<float> targetLoudness = loudnessEnvelopeDb(paddedTarget, sampleRate);
    for (int c = 0; c < count; c++) {
        std::vector<float> padded = candidates[(size_t)c];
        padded.resize(length, 0.f);
        parts[(size_t)c].loudness = loudnessDistance(targetLoudness, loudnessEnvelopeDb(padded, sampleRate));
    }
    return parts;
}

}  // namespace ai
