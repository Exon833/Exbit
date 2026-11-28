// One playback cycle from a spectrum: harmonics above the note's limit dropped, then one inverse FFT (the usual way
// to band-limit a wavetable per note, as in the JUCE forum's "wavetable aliasing" thread and Earlevel's series).
#include <algorithm>

#include "audio/synth/wavetable.h"

namespace subsynth::wavetable {

// the one shared FFT plan of CYCLE points (built once, read-only after)
const fft::Plan& detail::cyclePlan() {
    static const fft::Plan plan(CYCLE);
    return plan;
}

// one cycle for playback: DC and harmonics above maxHarmonic removed, inverse FFT, three wrap samples after the end
void bandLimitedCycle(const Spectrum& spectrum, int maxHarmonic, std::vector<float>& out) {
    thread_local std::vector<fft::cd> bins((size_t)CYCLE);  // (one per thread: no allocation per call)
    int highestHarmonic = std::min({maxHarmonic, HARMONICS - 1, (int)spectrum.size() - 1});
    std::fill(bins.begin(), bins.end(), fft::cd(0, 0));
    for (int k = 1; k <= highestHarmonic; k++) {
        const std::complex<float>& bin = spectrum[(size_t)k];
        if (std::isfinite(bin.real()) && std::isfinite(bin.imag())) bins[(size_t)k] = fft::cd(bin.real(), bin.imag());
    }
    detail::cyclePlan().inverse(bins.data());  // (only positive bins: the real part is sum of Re(bin e^(i...)))
    out.resize((size_t)CYCLE + 3);
    for (int i = 0; i < CYCLE; i++) {
        double sample = bins[(size_t)i].real();
        out[(size_t)i] = std::isfinite(sample) ? (float)sample : 0.0f;
    }
    for (int i = 0; i < 3; i++) out[(size_t)(CYCLE + i)] = out[(size_t)i];
}

}  // namespace subsynth::wavetable
