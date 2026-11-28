// The built-in synth's spectral wavetable oscillator core (a Vital-style idea, written from scratch): tables kept
// as harmonic spectra, morphed in the spectrum, band-limited per note by dropping harmonics before one inverse FFT,
// and read with a warped phase. Shared read-only by the worker threads; nothing here locks or allocates per sample.
#pragma once
#include <cmath>
#include <complex>
#include <utility>
#include <vector>

#include "audio/fft.h"

namespace subsynth::wavetable {

constexpr int CYCLE = 2048;           // samples in one band-limited cycle
constexpr int HARMONICS = CYCLE / 2;  // bins 0..HARMONICS (bin 0: DC)
// bin k = harmonic k: the cycle is sum over k of Re(bin[k] * e^(i 2 pi k phase)) (so -i is a sine of level 1)
using Spectrum = std::vector<std::complex<float>>;

enum Table : int {
    BASIC_SHAPES,     // sine, saturated sine, triangle, square, narrow pulse, saw
    HARMONIC_SERIES,  // a sine adding harmonics one octave band after another up to a saw
    PULSE_WIDTH,      // a square narrowing to a thin pulse
    SAW_SYNC,         // a saw hard-synced from 1x to 8x
    VOWELS,           // a buzz through the formants of A, E, I, O, U
    ORGAN_DRAWBARS,   // tonewheel registrations, soft flute to full organ
    FM_BELL,          // two-operator FM (2:7) with the index rising: bright, bell-like
    STEPPED_SINE,     // a sine quantised into fewer and fewer steps: lo-fi digital
    TABLES
};
// the table's name ("Basic Shapes"); an unknown index gives the first table's
const char* tableName(int table);
// how many frames the table has (an unknown index: the first table's)
int frameCount(int table);
// the spectrum at `position` 0..1 across the table's frames, smoothly interpolated between neighbouring frames
void tableSpectrum(int table, double position, Spectrum& out);
// the classic waves' spectra (wave: 0 sine, 1 triangle, 2 saw, 3 pulse with `width` 0.05..0.95), at the levels and
// phases of the voice's own naive shapes (synth_voice.cpp oscillate())
void classicSpectrum(int wave, double width, Spectrum& out);

enum Morph : int {
    MORPH_NONE,
    MORPH_LOW_PASS,            // harmonics above a cutoff removed (soft edge), the cutoff falling exponentially
    MORPH_HIGH_PASS,           // harmonics below a cutoff removed, the cutoff rising exponentially
    MORPH_HARMONIC_STRETCH,    // the gaps between harmonics widened (1, 1+s, 1+2s...): saw towards square and beyond
    MORPH_INHARMONIC_STRETCH,  // harmonics pushed up like a stiff string's (k * sqrt(1 + B k^2))
    MORPH_SMEAR,               // each harmonic's level blurred upwards into the next ones
    MORPH_RANDOM_AMPLITUDES,   // each harmonic's level scaled by a fixed (seeded) random amount
    MORPH_PHASE_DISPERSE,      // a phase rising with the square of the harmonic number: a chirp, same levels
    MORPH_FORMANT_SHIFT,       // the spectral envelope moved up to two octaves, the pitch kept
    MORPHS
};
const char* morphName(int morph);
// the spectrum morphed in place; amount 0..1 (0 leaves it as it is)
void morphSpectrum(int morph, double amount, Spectrum& spectrum);

enum Warp : int {
    WARP_NONE,
    WARP_SYNC,           // the cycle read 1..16 times per note period (hard sync)
    WARP_FORMANT,        // sync under a window over the note period: a formant without the sync's click
    WARP_BEND,           // the phase bent by a power curve: slow at the start, fast at the end
    WARP_SQUEEZE,        // the cycle squeezed towards its middle: slow through the middle, fast at the edges
    WARP_QUANTIZE,       // the phase held in 256 down to 2 steps
    WARP_MIRROR,         // the cycle read forwards then backwards
    WARP_PULSE,          // the whole cycle squeezed into the first part of the period, then held at its start
    WARP_PHASE_DISTORT,  // Casio CZ style: the first half of the cycle read faster, the second slower
    PHASE_WARPS
};
const char* warpName(int warp);
// the warped phase (0..1) for `phase` 0..1 at `amount` 0..1; `gain` gets the window/level to multiply the sample by
double warpPhase(int warp, double amount, double phase, double& gain);
// how much faster than the note the warp reads the cycle at most (sync: its ratio), for band-limiting
double warpSpeed(int warp, double amount);

// one cycle for playback: DC and harmonics above maxHarmonic removed, inverse FFT; `out` gets CYCLE + 3 samples
// (out[CYCLE], out[CYCLE+1], out[CYCLE+2] = out[0], out[1], out[2], for cubic reading across the wrap)
void bandLimitedCycle(const Spectrum& spectrum, int maxHarmonic, std::vector<float>& out);

// a cycle read at phase 0..1 with cubic (Catmull-Rom) interpolation (inline: it runs per sample)
// (Catmull-Rom: the cubic Hermite with tangents (next - previous) / 2, as in Paul Bourke's interpolation notes)
inline float readCycle(const float* cycle, double phase) {
    double wrapped = std::isfinite(phase) ? phase - std::floor(phase) : 0.0;
    double position = wrapped * CYCLE;
    int index = (int)position;
    if (index >= CYCLE || index < 0) index = 0;  // (a phase a hair under 1 rounding up to 1)
    float fraction = (float)(position - index);
    int previous = index > 0 ? index - 1 : CYCLE - 1;  // index + 1 .. + 2 then reach the copies after the end
    float before = cycle[previous], here = cycle[previous + 1], next = cycle[previous + 2], after = cycle[previous + 3];
    float slope = 0.5f * (next - before), curve = before - 2.5f * here + 2.0f * next - 0.5f * after;
    float cubic = 0.5f * (after - before) + 1.5f * (here - next);
    return here + fraction * (slope + fraction * (curve + fraction * cubic));
}

namespace detail {
// a corner of a straight-line cycle: (phase 0..1, level); two corners at one phase make a jump
using Corner = std::pair<double, double>;
// the exact spectrum of a cycle drawn as straight lines between `corners` (from phase 0 to phase 1), DC left out
void polylineSpectrum(const std::vector<Corner>& corners, Spectrum& out);
// the spectrum of CYCLE samples of one cycle (for smooth shapes whose harmonics die out well below HARMONICS)
void sampledSpectrum(const std::vector<double>& samples, Spectrum& out);
// the one shared FFT plan of CYCLE points
const fft::Plan& cyclePlan();
}  // namespace detail

}  // namespace subsynth::wavetable
