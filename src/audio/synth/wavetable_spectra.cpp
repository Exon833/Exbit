// Exact harmonic spectra of shapes: straight-line cycles (saw, triangle, pulse, steps...) worked out in closed form,
// smooth shapes by one FFT of their samples, and the classic waves at the voice's own levels and phases.
#include <algorithm>

#include "audio/synth/wavetable.h"

namespace subsynth::wavetable {

namespace {
constexpr double PI = 3.14159265358979323846;
}

// the exact spectrum of a cycle drawn as straight lines between corners, DC left out
// (each line's Fourier integral done by parts: the standard closed form for piecewise-linear signals)
void detail::polylineSpectrum(const std::vector<Corner>& corners, Spectrum& out) {
    out.assign((size_t)HARMONICS + 1, {0.0f, 0.0f});
    for (size_t corner = 1; corner < corners.size(); corner++) {
        double startPhase = corners[corner - 1].first, endPhase = corners[corner].first;
        double startLevel = corners[corner - 1].second, endLevel = corners[corner].second;
        double lineLength = endPhase - startPhase;
        if (!(lineLength > 1e-12) || !std::isfinite(startLevel) || !std::isfinite(endLevel)) continue;  // a jump
        double slope = (endLevel - startLevel) / lineLength;
        // e^(-i 2 pi k phase) for k = 1, 2...: stepped by one turn each harmonic instead of a sine and cosine each
        const std::complex<double> startStep = std::polar(1.0, -2 * PI * startPhase);
        const std::complex<double> endStep = std::polar(1.0, -2 * PI * endPhase);
        std::complex<double> startTurn = 1.0, endTurn = 1.0;
        for (int k = 1; k <= HARMONICS; k++) {
            startTurn *= startStep;
            endTurn *= endStep;
            double angularFrequency = 2 * PI * k;
            std::complex<double> integral = std::complex<double>(0, 1 / angularFrequency) *
                                                (endLevel * endTurn - startLevel * startTurn) +
                                            slope / (angularFrequency * angularFrequency) * (endTurn - startTurn);
            out[(size_t)k] += std::complex<float>(2.0 * integral);  // (2: both the +k and the -k half)
        }
    }
}

// the spectrum of CYCLE samples of one cycle, DC left out
void detail::sampledSpectrum(const std::vector<double>& samples, Spectrum& out) {
    std::vector<fft::cd> bins((size_t)CYCLE, fft::cd(0, 0));
    for (size_t i = 0; i < bins.size() && i < samples.size(); i++)
        bins[i] = std::isfinite(samples[i]) ? samples[i] : 0.0;
    cyclePlan().forward(bins.data());
    out.assign((size_t)HARMONICS + 1, {0.0f, 0.0f});
    for (int k = 1; k <= HARMONICS; k++) out[(size_t)k] = std::complex<float>(bins[(size_t)k] * (2.0 / CYCLE));
}

// the classic waves' spectra, matching synth_voice.cpp's naive sine, triangle, saw and DC-free pulse
void classicSpectrum(int wave, double width, Spectrum& out) {
    double pulseWidth = std::isfinite(width) ? std::clamp(width, 0.05, 0.95) : 0.5;
    switch (wave) {
    case 1: detail::polylineSpectrum({{0, -1}, {0.5, 1}, {1, -1}}, out); break;
    case 2: detail::polylineSpectrum({{0, -1}, {1, 1}}, out); break;
    case 3: detail::polylineSpectrum({{0, 1}, {pulseWidth, 1}, {pulseWidth, -1}, {1, -1}}, out); break;
    default:  // sine (and any unknown wave)
        out.assign((size_t)HARMONICS + 1, {0.0f, 0.0f});
        out[1] = {0.0f, -1.0f};
        break;
    }
}

}  // namespace subsynth::wavetable
