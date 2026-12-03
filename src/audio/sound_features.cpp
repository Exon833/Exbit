#include "audio/sound_features.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>

#include "audio/fft.h"
#include "audio/file_io.h"
#include "core/util.h"

namespace sound_features {

namespace {
constexpr int FRAME = 1024, HOP = 512, MEL_BANDS = 26, COEFFICIENTS = 12, SHAPE_PARTS = 8;
constexpr double FLOOR_DB = -60;

double melOf(double hz) { return 2595 * std::log10(1 + hz / 700); }
double hzOfMel(double mel) { return 700 * (std::pow(10, mel / 2595) - 1); }

// the mean and the standard deviation of `values`
std::pair<float, float> meanAndSpread(const std::vector<double>& values) {
    if (values.empty()) return {0, 0};
    double sum = 0, squares = 0;
    for (double v : values) sum += v;
    double mean = sum / values.size();
    for (double v : values) squares += (v - mean) * (v - mean);
    return {(float)mean, (float)std::sqrt(squares / values.size())};
}
}  // namespace

std::vector<float> of(const AudioBuffer& audio, int sr) {
    if (sr <= 0) return {};
    int64_t described = std::min<int64_t>(audio.frames(), (int64_t)(SECONDS * sr));
    std::vector<double> mono((size_t)std::max<int64_t>(described, FRAME), 0.0);
    double peak = 0;
    for (int64_t i = 0; i < described; ++i) {
        mono[(size_t)i] = 0.5 * (audio.frame(i)[0] + audio.frame(i)[1]);
        peak = std::max(peak, std::fabs(mono[(size_t)i]));
    }
    if (peak < 1e-6) return {};

    // the mel filter bank's edges, as FFT bins
    double topHz = std::min(sr / 2.0, 16000.0);
    std::vector<double> edges(MEL_BANDS + 2);
    for (int b = 0; b < MEL_BANDS + 2; ++b)
        edges[(size_t)b] = hzOfMel(melOf(30) + (melOf(topHz) - melOf(30)) * b / (MEL_BANDS + 1)) * FRAME / sr;
    fft::Plan plan(FRAME);
    std::vector<fft::cd> spectrum(FRAME);
    std::vector<double> frameDb, centroids;
    std::vector<std::vector<double>> cepstra(COEFFICIENTS);
    std::vector<std::vector<double>> frames;  // (each frame's coefficients, kept until the loudest is known)
    for (size_t start = 0; start + FRAME <= mono.size(); start += HOP) {
        double energy = 0;
        for (int i = 0; i < FRAME; ++i) {
            double hann = 0.5 - 0.5 * std::cos(2 * M_PI * i / (FRAME - 1));
            spectrum[(size_t)i] = fft::cd(mono[start + (size_t)i] * hann, 0);
            energy += mono[start + (size_t)i] * mono[start + (size_t)i];
        }
        plan.forward(spectrum.data());
        std::vector<double> power(FRAME / 2 + 1);
        double weighted = 0, total = 0;
        for (int k = 0; k <= FRAME / 2; ++k) {
            power[(size_t)k] = std::norm(spectrum[(size_t)k]);
            weighted += power[(size_t)k] * k * sr / FRAME;
            total += power[(size_t)k];
        }
        std::vector<double> logMel(MEL_BANDS);
        for (int b = 0; b < MEL_BANDS; ++b) {
            double sum = 0;
            for (int k = (int)std::floor(edges[(size_t)b]); k <= (int)std::ceil(edges[(size_t)b + 2]) && k <= FRAME / 2; ++k) {
                double rise = (k - edges[(size_t)b]) / std::max(1e-9, edges[(size_t)b + 1] - edges[(size_t)b]);
                double fall = (edges[(size_t)b + 2] - k) / std::max(1e-9, edges[(size_t)b + 2] - edges[(size_t)b + 1]);
                double weight = std::max(0.0, std::min(rise, fall));
                if (k >= 0) sum += weight * power[(size_t)k];
            }
            logMel[(size_t)b] = std::log(sum + 1e-10);
        }
        std::vector<double> coefficients(COEFFICIENTS);
        for (int c = 1; c <= COEFFICIENTS; ++c) {  // (DCT-II; c0, the loudness, left out)
            double sum = 0;
            for (int b = 0; b < MEL_BANDS; ++b) sum += logMel[(size_t)b] * std::cos(M_PI * c * (b + 0.5) / MEL_BANDS);
            coefficients[(size_t)c - 1] = sum;
        }
        frames.push_back(coefficients);
        frameDb.push_back(10 * std::log10(energy / FRAME + 1e-12));
        centroids.push_back(std::log2(std::max(1.0, total > 0 ? weighted / total : 1.0)));
    }
    double loudest = *std::max_element(frameDb.begin(), frameDb.end());
    std::vector<double> soundingCentroids;
    for (size_t f = 0; f < frames.size(); ++f) {
        if (frameDb[f] < loudest + FLOOR_DB) continue;
        for (int c = 0; c < COEFFICIENTS; ++c) cepstra[(size_t)c].push_back(frames[f][(size_t)c]);
        soundingCentroids.push_back(centroids[f]);
    }
    std::vector<float> features;
    std::vector<float> spreads;
    for (auto& coefficient : cepstra) {
        auto [mean, spread] = meanAndSpread(coefficient);
        features.push_back(mean);
        spreads.push_back(spread);
    }
    features.insert(features.end(), spreads.begin(), spreads.end());
    auto [centroidMean, centroidSpread] = meanAndSpread(soundingCentroids);
    features.push_back(centroidMean);
    features.push_back(centroidSpread);
    // the loudness of each part of the SECONDS, below the peak
    int64_t partFrames = (int64_t)(SECONDS * sr / SHAPE_PARTS);
    for (int part = 0; part < SHAPE_PARTS; ++part) {
        double sum = 0;
        for (int64_t i = part * partFrames; i < (part + 1) * partFrames && i < described; ++i) sum += mono[(size_t)i] * mono[(size_t)i];
        double db = 10 * std::log10(sum / std::max<int64_t>(1, partFrames) + 1e-12) - 20 * std::log10(peak);
        features.push_back((float)std::max(FLOOR_DB, db));
    }
    return features;
}

std::vector<float> ofFile(const std::string& path) {
    static std::mutex keptLock;
    static std::map<std::string, std::pair<int64_t, std::vector<float>>> kept;  // path → its size, its numbers
    int64_t bytes = util::fileSize(path);
    {
        std::lock_guard<std::mutex> hold(keptLock);
        auto found = kept.find(path);
        if (found != kept.end() && found->second.first == bytes) return found->second.second;
    }
    std::vector<float> features;
    AudioPtr audio;
    int sr = 0;
    std::string error;
    if (bytes > 0 && bytes <= MAX_FILE_BYTES && !file_io::isMidi(path) && file_io::loadAudio(path, audio, sr, error) && audio)
        features = of(*audio, sr);
    std::lock_guard<std::mutex> hold(keptLock);
    kept[path] = {bytes, features};
    return features;
}

std::vector<size_t> nearest(const std::vector<float>& target, const std::vector<std::vector<float>>& all, size_t count) {
    size_t dims = target.size();
    if (!dims) return {};
    std::vector<double> mean(dims, 0), spread(dims, 0);
    size_t used = 1;
    for (size_t d = 0; d < dims; ++d) mean[d] = target[d];
    for (auto& v : all)
        if (v.size() == dims) {
            ++used;
            for (size_t d = 0; d < dims; ++d) mean[d] += v[d];
        }
    for (double& m : mean) m /= used;
    auto addSpread = [&](const std::vector<float>& v) {
        for (size_t d = 0; d < dims; ++d) spread[d] += (v[d] - mean[d]) * (v[d] - mean[d]);
    };
    addSpread(target);
    for (auto& v : all)
        if (v.size() == dims) addSpread(v);
    for (double& s : spread) s = std::sqrt(s / used) + 1e-9;
    std::vector<std::pair<double, size_t>> ranked;
    for (size_t i = 0; i < all.size(); ++i) {
        if (all[i].size() != dims) continue;
        double distance = 0;
        for (size_t d = 0; d < dims; ++d) {
            double gap = (all[i][d] - target[d]) / spread[d];
            distance += gap * gap;
        }
        ranked.push_back({distance, i});
    }
    std::sort(ranked.begin(), ranked.end());
    std::vector<size_t> order;
    for (size_t i = 0; i < ranked.size() && i < count; ++i) order.push_back(ranked[i].second);
    return order;
}

}  // namespace sound_features
