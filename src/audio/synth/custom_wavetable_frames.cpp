// Custom wavetable frames: their spectra (one small FFT each, peak-normalised as the built-in tables are), the way
// back to points, sanitising, and reading the table at a position between frames.
#include <algorithm>

#include "audio/synth/custom_wavetable.h"

namespace subsynth {

namespace {
constexpr int FRAME_HARMONICS = CUSTOM_FRAME_POINTS / 2 - 1;  // (the Nyquist bin left out: it has no phase)

// the shared FFT plan of CUSTOM_FRAME_POINTS points
const fft::Plan& framePlan() {
    static const fft::Plan plan(CUSTOM_FRAME_POINTS);
    return plan;
}

// the spectrum scaled so its full-band cycle peaks at 1 (a silent one stays silent)
void peakNormalise(wavetable::Spectrum& spectrum) {
    std::vector<float> cycle;
    wavetable::bandLimitedCycle(spectrum, wavetable::HARMONICS - 1, cycle);
    float peak = 0;
    for (int i = 0; i < wavetable::CYCLE; i++) peak = std::max(peak, std::fabs(cycle[(size_t)i]));
    float scale = peak > 1e-9f ? 1.0f / peak : 0.0f;
    for (auto& bin : spectrum) bin *= scale;
}
}  // namespace

// one frame's spectrum: bin k = harmonic k (wavetable.h's convention: the cycle is the sum of Re(bin e^(i 2 pi k t)))
void detail::frameSpectrum(const std::vector<float>& frame, wavetable::Spectrum& out) {
    std::vector<fft::cd> bins((size_t)CUSTOM_FRAME_POINTS, fft::cd(0, 0));
    for (size_t i = 0; i < bins.size() && i < frame.size(); i++) bins[i] = std::isfinite(frame[i]) ? frame[i] : 0.0f;
    framePlan().forward(bins.data());
    out.assign((size_t)wavetable::HARMONICS + 1, {0.0f, 0.0f});
    for (int k = 1; k <= FRAME_HARMONICS; k++)
        out[(size_t)k] = std::complex<float>(bins[(size_t)k] * (2.0 / CUSTOM_FRAME_POINTS));
}

// CUSTOM_FRAME_POINTS points of one cycle from the spectrum's harmonics a frame can hold
std::vector<float> detail::frameFromSpectrum(const wavetable::Spectrum& spectrum) {
    std::vector<fft::cd> bins((size_t)CUSTOM_FRAME_POINTS, fft::cd(0, 0));
    for (int k = 1; k <= FRAME_HARMONICS && k < (int)spectrum.size(); k++) {
        const std::complex<float>& bin = spectrum[(size_t)k];
        if (std::isfinite(bin.real()) && std::isfinite(bin.imag())) bins[(size_t)k] = fft::cd(bin.real(), bin.imag());
    }
    framePlan().inverse(bins.data());  // (positive bins only: the real part is the cycle, as bandLimitedCycle)
    std::vector<float> frame((size_t)CUSTOM_FRAME_POINTS);
    for (size_t i = 0; i < frame.size(); i++) frame[i] = std::isfinite(bins[i].real()) ? (float)bins[i].real() : 0.0f;
    return frame;
}

// frames sanitised (count 1..MAX_CUSTOM_FRAMES, picked evenly from too many; each CUSTOM_FRAME_POINTS finite values
// clamped to -1..1) and each frame's peak-normalised spectrum computed
void finishCustomTable(CustomTable& table) {
    if (table.frames.empty()) table.frames.emplace_back();
    if (table.frames.size() > (size_t)MAX_CUSTOM_FRAMES) {
        std::vector<std::vector<float>> picked;
        for (int f = 0; f < MAX_CUSTOM_FRAMES; f++)
            picked.push_back(table.frames[(size_t)std::lround((double)f * (table.frames.size() - 1) / (MAX_CUSTOM_FRAMES - 1))]);
        table.frames = std::move(picked);
    }
    table.spectra.resize(table.frames.size());
    for (size_t f = 0; f < table.frames.size(); f++) {
        std::vector<float>& frame = table.frames[f];
        frame.resize((size_t)CUSTOM_FRAME_POINTS, 0.0f);
        for (float& value : frame) value = std::isfinite(value) ? std::clamp(value, -1.0f, 1.0f) : 0.0f;
        detail::frameSpectrum(frame, table.spectra[f]);
        peakNormalise(table.spectra[f]);
    }
}

// the spectrum at `position` 0..1, linearly interpolated between the two neighbouring frames (no frames: silence)
void customSpectrum(const CustomTable& table, double position, wavetable::Spectrum& out) {
    const auto& spectra = table.spectra;
    if (spectra.empty()) {
        out.assign((size_t)wavetable::HARMONICS + 1, {0.0f, 0.0f});
        return;
    }
    double clamped = std::isfinite(position) ? std::clamp(position, 0.0, 1.0) : 0.0;
    double framePosition = clamped * (spectra.size() - 1);
    size_t lower = std::min((size_t)framePosition, spectra.size() > 1 ? spectra.size() - 2 : 0);
    size_t upper = std::min(lower + 1, spectra.size() - 1);
    float fraction = (float)(framePosition - lower);
    out.resize((size_t)wavetable::HARMONICS + 1);
    for (size_t k = 0; k < out.size(); k++) {
        std::complex<float> below = k < spectra[lower].size() ? spectra[lower][k] : 0.0f;
        std::complex<float> above = k < spectra[upper].size() ? spectra[upper][k] : 0.0f;
        out[k] = below + (above - below) * fraction;
    }
}

// `frameCount` frames of straight mixes from the first drawn cycle to the last (each resized to a frame first)
CustomTable customTableBetween(const std::vector<float>& first, const std::vector<float>& last, int frameCount) {
    CustomTable table;
    table.name = "Drawn";
    int frames = std::clamp(frameCount, 1, MAX_CUSTOM_FRAMES);
    std::vector<float> start = first, end = last;
    start.resize((size_t)CUSTOM_FRAME_POINTS, 0.0f);
    end.resize((size_t)CUSTOM_FRAME_POINTS, 0.0f);
    for (int f = 0; f < frames; f++) {
        float mix = frames > 1 ? (float)f / (frames - 1) : 0.0f;
        std::vector<float> frame((size_t)CUSTOM_FRAME_POINTS);
        for (size_t i = 0; i < frame.size(); i++) frame[i] = f == frames - 1 && f > 0 ? end[i] : start[i] + (end[i] - start[i]) * mix;
        table.frames.push_back(std::move(frame));
    }
    finishCustomTable(table);
    return table;
}

}  // namespace subsynth
