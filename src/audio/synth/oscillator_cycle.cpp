// One cycle of an oscillator as the voice plays it (see oscillator_cycle.h).
#include "audio/synth/oscillator_cycle.h"

#include <algorithm>
#include <cmath>

#include "audio/synth/custom_wavetable.h"

namespace subsynth {

namespace {
// a value made safe: NaN or infinite gives `fallback`, the rest is clamped to lo…hi
double safeValue(double value, double lo, double hi, double fallback) {
    return std::isfinite(value) ? std::clamp(value, lo, hi) : fallback;
}
}  // namespace

// the spectrum the oscillator plays for this wave and frame, morphed (shared by the voice and the pictures)
void oscillatorSpectrum(const Patch& patch, int osc, int wave, double frame, double width, double morphAmount,
                        wavetable::Spectrum& out) {
    const OscParams& params = OSC[osc];
    if (wave == customWave() && patch.customTables[osc]) customSpectrum(*patch.customTables[osc], frame, out);
    else if (wave == customWave()) wavetable::classicSpectrum(SAW, width, out);  // (no table: a saw)
    else if (wave >= TABLE_WAVES) wavetable::tableSpectrum(wave - TABLE_WAVES, frame, out);
    else wavetable::classicSpectrum(wave, width, out);
    wavetable::morphSpectrum(std::clamp((int)patch[params.morph], 0, wavetable::MORPHS - 1), morphAmount, out);
}

// one cycle of the oscillator, as the window draws it
std::vector<float> oscillatorCycle(const Patch& patch, int osc, int points) {
    points = std::max(2, points);
    std::vector<float> cycle((size_t)points, 0.0f);
    if (osc < 0 || osc >= OSCILLATORS) return cycle;
    if (osc == 0 && patch.drawn && patch.drawn->size() >= 2) {  // (a Drawn synth: its drawing, read as one cycle)
        const std::vector<float>& drawn = *patch.drawn;
        for (int i = 0; i < points; i++) {
            double at = (double)i * drawn.size() / points;
            size_t k = (size_t)at, next = (k + 1) % drawn.size();
            cycle[(size_t)i] = (float)(drawn[k] + (drawn[next] - drawn[k]) * (at - (double)k));
        }
        return cycle;
    }
    const OscParams& params = OSC[osc];
    int wave = std::clamp((int)safeValue(patch[params.wave], 0, customWave(), SAW), 0, customWave());
    wavetable::Spectrum spectrum;
    oscillatorSpectrum(patch, osc, wave, safeValue(patch[params.frame], 0, 1, 0), safeValue(patch[params.width], 0.05, 0.95, 0.5),
                       safeValue(patch[params.morphAmount], 0, 1, 0), spectrum);
    std::vector<float> table;
    // (no harmonic finer than the picture's points can show)
    wavetable::bandLimitedCycle(spectrum, std::clamp(points / 2, 1, wavetable::HARMONICS), table);
    // shortcut: an FM / RM warp draws the oscillator's own cycle, its modulator left out (that moves with both pitches)
    int warp = (int)safeValue(patch[params.warp], 0, wavetable::PHASE_WARPS, 0);
    if (warp >= wavetable::PHASE_WARPS) warp = wavetable::WARP_NONE;
    double warpAmount = safeValue(patch[params.warpAmount], 0, 1, 0);
    for (int i = 0; i < points; i++) {
        double phase = (double)i / points, gain = 1;
        if (warp != wavetable::WARP_NONE) phase = wavetable::warpPhase(warp, warpAmount, phase, gain);
        float value = (float)(wavetable::readCycle(table.data(), phase) * gain);
        cycle[(size_t)i] = std::isfinite(value) ? value : 0.0f;
    }
    return cycle;
}

}  // namespace subsynth
