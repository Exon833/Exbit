// The sample oscillator's source: the clip's audio split into sides (one when both are the same) and its mipmaps,
// each level the one before low-passed by a half-band FIR (a Blackman-windowed sinc cut at a quarter of its rate:
// every other tap is zero, as in the standard half-band design, e.g. dspguide.com ch. 16 and the musicdsp.org
// half-band filters) keeping every other sample.
#include <algorithm>
#include <cmath>

#include "audio/synth/sample_oscillator.h"

namespace subsynth {

namespace {
constexpr int HALF_BAND_REACH = 31;  // taps each side of the centre (63 in all: about -74 dB past 0.3 of the rate)
constexpr int MAX_MIPMAPS = 12;      // (rates up to 2^11 have one alias-free)

// the half-band's nonzero side taps (for offsets 1, 3, 5 ... HALF_BAND_REACH), the centre being 0.5
const std::vector<double>& halfBandTaps() {
    static const std::vector<double> taps = [] {
        const double pi = 3.14159265358979323846;
        std::vector<double> odd;
        double sum = 0.5;
        for (int offset = 1; offset <= HALF_BAND_REACH; offset += 2) {
            double sinc = std::sin(pi * offset / 2) / (pi * offset);
            double place = (double)(offset + HALF_BAND_REACH + 1) / (2 * HALF_BAND_REACH + 2);  // (0..1 over the taps)
            double blackman = 0.42 - 0.5 * std::cos(2 * pi * place) + 0.08 * std::cos(4 * pi * place);
            odd.push_back(sinc * blackman);
            sum += 2 * sinc * blackman;
        }
        for (double& tap : odd) tap /= sum;  // (unity gain at DC)
        odd.push_back(0.5 / sum);            // (the centre tap kept last)
        return odd;
    }();
    return taps;
}

// half as many samples, low-passed under the new Nyquist (zero-phase: sample i sits where sample 2i was)
std::vector<float> halved(const std::vector<float>& samples) {
    const std::vector<double>& taps = halfBandTaps();
    long length = (long)samples.size();
    auto at = [&](long i) { return i >= 0 && i < length ? (double)samples[(size_t)i] : 0.0; };
    std::vector<float> out((size_t)(length + 1) / 2);
    for (long i = 0; i < (long)out.size(); i++) {
        long centre = 2 * i;
        double sum = taps.back() * at(centre);
        for (size_t t = 0; t + 1 < taps.size(); t++) {
            long offset = 2 * (long)t + 1;
            sum += taps[t] * (at(centre - offset) + at(centre + offset));
        }
        out[(size_t)i] = (float)sum;
    }
    return out;
}

// the level and its mipmaps after it, down to a few samples
void addMipmaps(std::vector<std::vector<float>>& levels) {
    while ((int)levels.size() < MAX_MIPMAPS && levels.back().size() >= 8) levels.push_back(halved(levels.back()));
}
}  // namespace

// the clip's source audio split into sides (mono when they are the same) with their mipmaps; null without audio
SampleSourcePtr makeSampleSource(const ClipPtr& clip) {
    if (!clip || !clip->source || clip->source->frames() < 1) return nullptr;
    const AudioBuffer& audio = *clip->source;
    auto source = std::make_shared<SampleSource>();
    source->clip = clip;
    source->sampleRate = clip->sourceSr > 0 ? clip->sourceSr : 44100;
    std::vector<float> left((size_t)audio.frames()), right((size_t)audio.frames());
    bool sameSides = true;
    for (int64_t i = 0; i < audio.frames(); i++) {
        float l = audio.frame(i)[0], r = audio.frame(i)[1];
        left[(size_t)i] = std::isfinite(l) ? l : 0.0f;
        right[(size_t)i] = std::isfinite(r) ? r : 0.0f;
        sameSides = sameSides && left[(size_t)i] == right[(size_t)i];
    }
    source->left.push_back(std::move(left));
    addMipmaps(source->left);
    if (!sameSides) {
        source->right.push_back(std::move(right));
        addMipmaps(source->right);
    }
    return source;
}

}  // namespace subsynth
