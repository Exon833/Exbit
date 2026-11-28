// Formant: three band-passes at a vowel's first three formants, morphing A → E → I → O → U (average adult male
// formants from Peterson & Barney, "Control Methods Used in a Study of the Vowels", JASA 1952).
#include <algorithm>
#include <cmath>

#include "audio/synth/filter_unit.h"

namespace subsynth::filter_parts {

namespace {
constexpr int VOWELS = 5;
// F1, F2, F3 in Hz for /ɑ/ (A), /ɛ/ (E), /i/ (I), /ɔ/ (O), /u/ (U)
constexpr double VOWEL_FORMANTS_HZ[VOWELS][FORMANTS] = {
    {730, 1090, 2440}, {530, 1840, 2480}, {270, 2290, 3010}, {570, 840, 2410}, {300, 870, 2240}};
constexpr double FORMANT_LEVELS[FORMANTS] = {1.0, 0.6, 0.35};  // (higher formants are quieter in speech)
}  // namespace

// the bands for a morph position between two vowels, shifted by cutoff / 1000 and sharpened by the resonance
void FormantFilter::configure(const FilterSettings& settings) {
    double sampleRate = settings.sampleRate > 0 && std::isfinite(settings.sampleRate) ? settings.sampleRate : 48000;
    double cutoff = std::isfinite(settings.cutoffHz) ? settings.cutoffHz : 1000;
    double shift = std::clamp(cutoff / 1000, 0.25, 4.0);
    double resonance = std::clamp(std::isfinite(settings.resonance) ? settings.resonance : 0.0, 0.0, 1.0);
    double position = std::clamp(std::isfinite(settings.morph) ? settings.morph : 0.0, 0.0, 1.0) * (VOWELS - 1);
    int vowel = std::min(VOWELS - 2, (int)position);
    double between = position - vowel;
    double quality = 3 + 22 * resonance;
    for (int band = 0; band < FORMANTS; band++) {
        double hz = VOWEL_FORMANTS_HZ[vowel][band] *
                    std::pow(VOWEL_FORMANTS_HZ[vowel + 1][band] / VOWEL_FORMANTS_HZ[vowel][band], between);
        bands[band] = svfCoefficients(hz * shift, 1 / quality, sampleRate);
    }
}

// one sample: the bands' (unity-peak) band-pass outputs, weighted and summed
double FormantFilter::process(double x) {
    double sum = 0;
    for (int band = 0; band < FORMANTS; band++)
        sum += FORMANT_LEVELS[band] * runSvfStage(stages[band], bands[band], x, RESPONSE_BANDPASS, false);
    return sum;
}

}  // namespace subsynth::filter_parts
