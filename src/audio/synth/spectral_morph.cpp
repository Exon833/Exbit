// Spectral morphs: changes made to a wavetable frame's harmonics before it is turned into a cycle (the idea of
// Vital's spectral warps, done here our own way). Every morph leaves the spectrum untouched at amount 0.
#include <algorithm>
#include <cstdint>

#include "audio/synth/wavetable.h"

namespace subsynth::wavetable {

namespace {
constexpr double PI = 3.14159265358979323846;

// a working copy of the spectrum (one per thread, so morphing allocates nothing once warmed up)
Spectrum& scratchSpectrum(size_t size) {
    thread_local Spectrum scratch;
    scratch.assign(size, {0.0f, 0.0f});
    return scratch;
}

// a harmonic's content added at a fractional bin position, split between the two bins around it
void addAtPosition(Spectrum& moved, double position, std::complex<float> value) {
    size_t lower = (size_t)position;
    float fraction = (float)(position - (double)lower);
    if (lower < moved.size()) moved[lower] += value * (1 - fraction);
    if (lower + 1 < moved.size() && fraction > 0) moved[lower + 1] += value * fraction;
}

// every harmonic k moved to position(k) (dropped past the top), with linear splitting between bins
template <typename Position>
void moveHarmonics(Spectrum& spectrum, Position position) {
    Spectrum& moved = scratchSpectrum(spectrum.size());
    for (size_t k = 1; k < spectrum.size(); k++) {
        double target = position((double)k);
        if (target < moved.size()) addAtPosition(moved, target, spectrum[k]);
    }
    std::copy(moved.begin(), moved.end(), spectrum.begin());
}

// each harmonic's gain from a soft-edged cutoff: 1 on the kept side, a linear edge a quarter of the cutoff wide
void cutoffFilter(Spectrum& spectrum, double cutoffHarmonic, bool keepAbove) {
    double edgeWidth = cutoffHarmonic * 0.25 + 1;
    for (size_t k = 1; k < spectrum.size(); k++) {
        double distancePastCutoff = keepAbove ? cutoffHarmonic - (double)k : (double)k - cutoffHarmonic;
        spectrum[k] *= (float)std::clamp(1 - distancePastCutoff / edgeWidth, 0.0, 1.0);
    }
}

// a level blurred upwards: a one-pole smoother running over the harmonic numbers, the phases kept
void smearLevels(Spectrum& spectrum, double amount) {
    double smoothing = 0.95 * amount, smoothedLevel = 0;
    for (size_t k = 1; k < spectrum.size(); k++) {
        float level = std::sqrt(std::norm(spectrum[k]));  // (std::abs's overflow-safe hypot is slow)
        smoothedLevel = (1 - smoothing) * level + smoothing * smoothedLevel;
        std::complex<float> direction = level > 1e-12f ? spectrum[k] / level : std::complex<float>(0, -1);
        spectrum[k] = direction * (float)smoothedLevel;
    }
}

// a fixed random number 0..1 for a harmonic (the splitmix64 finaliser, Vigna: deterministic, well mixed)
double harmonicRandom(uint64_t harmonic) {
    uint64_t mixed = (harmonic + 0x5EED) * 0x9E3779B97F4A7C15ull;
    mixed = (mixed ^ (mixed >> 30)) * 0xBF58476D1CE4E5B9ull;
    mixed = (mixed ^ (mixed >> 27)) * 0x94D049BB133111EBull;
    return (double)((mixed ^ (mixed >> 31)) >> 11) * 0x1.0p-53;
}

// a phase of amount * k^2 * pi / 64 added to harmonic k: a group delay growing with frequency (a chirp), so the
// levels stay while the shape disperses; the rotation is stepped by multiplications instead of a sine per bin
void dispersePhases(Spectrum& spectrum, double amount) {
    double turnPerSquare = amount * PI / 64;
    std::complex<double> rotation = 1.0, step = std::polar(1.0, turnPerSquare);
    const std::complex<double> stepGrowth = std::polar(1.0, 2 * turnPerSquare);  // (k^2 - (k-1)^2 = 2k - 1)
    for (size_t k = 1; k < spectrum.size(); k++) {
        rotation *= step;
        step *= stepGrowth;
        spectrum[k] *= std::complex<float>(rotation);
    }
}

// the spectral envelope read `factor` times lower in harmonic number, so it moves up while the pitch stays
void shiftFormant(Spectrum& spectrum, double factor) {
    Spectrum& original = scratchSpectrum(spectrum.size());
    std::copy(spectrum.begin(), spectrum.end(), original.begin());
    original[0] = 0;  // (DC is not part of the envelope)
    for (size_t k = 1; k < spectrum.size(); k++) {
        double source = (double)k / factor;
        size_t lower = (size_t)source;
        float fraction = (float)(source - (double)lower);
        std::complex<float> upper = lower + 1 < original.size() ? original[lower + 1] : std::complex<float>(0, 0);
        spectrum[k] = original[lower] + (upper - original[lower]) * fraction;
    }
}
}  // namespace

// the morph's name ("Low Pass"); an unknown index gives "None"
const char* morphName(int morph) {
    static const char* const names[MORPHS] = {"None",  "Low Pass",          "High Pass",      "Harmonic Stretch",
                                              "Inharmonic Stretch", "Smear", "Random Amplitudes", "Phase Disperse",
                                              "Formant Shift"};
    return names[morph >= 0 && morph < MORPHS ? morph : MORPH_NONE];
}

// the spectrum morphed in place; amount 0..1, anything not above 0 (or not a number) leaving it as it is
void morphSpectrum(int morph, double amount, Spectrum& spectrum) {
    if (!std::isfinite(amount) || amount <= 0 || spectrum.size() < 2) return;
    amount = std::min(amount, 1.0);
    switch (morph) {
    case MORPH_LOW_PASS: cutoffFilter(spectrum, std::pow((double)HARMONICS, 1 - amount), false); break;
    case MORPH_HIGH_PASS: cutoffFilter(spectrum, std::pow((double)HARMONICS, amount), true); break;
    case MORPH_HARMONIC_STRETCH: {
        double spacing = 1 + 3 * amount;
        moveHarmonics(spectrum, [spacing](double k) { return 1 + (k - 1) * spacing; });
        break;
    }
    case MORPH_INHARMONIC_STRETCH: {  // (a stiff string's partials: Fletcher 1964, f_k = k f0 sqrt(1 + B k^2))
        double stiffness = 0.002 * amount * amount;
        moveHarmonics(spectrum, [stiffness](double k) { return k * std::sqrt(1 + stiffness * k * k); });
        break;
    }
    case MORPH_SMEAR: smearLevels(spectrum, amount); break;
    case MORPH_RANDOM_AMPLITUDES:
        for (size_t k = 1; k < spectrum.size(); k++) spectrum[k] *= (float)(1 + amount * (2 * harmonicRandom(k) - 1));
        break;
    case MORPH_PHASE_DISPERSE: dispersePhases(spectrum, amount); break;
    case MORPH_FORMANT_SHIFT: shiftFormant(spectrum, std::pow(2.0, 2 * amount)); break;
    default: break;  // none (and any unknown morph)
    }
}

}  // namespace subsynth::wavetable
