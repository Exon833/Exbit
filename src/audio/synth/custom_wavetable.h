// The built-in synth's own wavetables (an idea from Vital's wavetable import, written from scratch): single cycles
// taken from a sound (its pitch found with YIN; an unpitched sound cut into fixed slices instead) or morphed between
// two drawn cycles, kept as up to MAX_CUSTOM_FRAMES frames of CUSTOM_FRAME_POINTS points plus each frame's spectrum
// for the spectral oscillator (wavetable.h). Built off the audio thread; read-only (shared) once finished.
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "audio/synth/wavetable.h"
#include "core/json.h"

namespace subsynth {

constexpr int CUSTOM_FRAME_POINTS = 256;  // points in one frame (one cycle): harmonics 1..127 kept
constexpr int MAX_CUSTOM_FRAMES = 64;
constexpr int UNPITCHED_SLICE = 2048;     // samples in one frame of an unpitched sound (Vital's "TTWT" idea)

struct CustomTable {
    std::string name;
    std::vector<std::vector<float>> frames;    // each CUSTOM_FRAME_POINTS values -1..1, one cycle
    std::vector<wavetable::Spectrum> spectra;  // each frame's spectrum, peak-normalised (finishCustomTable fills it)
};
using CustomTablePtr = std::shared_ptr<const CustomTable>;

// frames sanitised (1..MAX_CUSTOM_FRAMES of them, CUSTOM_FRAME_POINTS each, finite, -1..1) and spectra computed
void finishCustomTable(CustomTable& table);
// the spectrum at `position` 0..1 across the frames, interpolated between neighbouring frames (as tableSpectrum)
void customSpectrum(const CustomTable& table, double position, wavetable::Spectrum& out);
// a table of `frameCount` single cycles evenly through a sound, phase-aligned so they morph smoothly; a sound with no
// clear pitch: UNPITCHED_SLICE-sample slices instead. False (and why in `error`) for no sound or a bad sample rate
bool customTableFromSound(const std::vector<float>& mono, int sampleRate, int frameCount, CustomTable& out,
                          std::string& error);
// `frameCount` frames morphing (straight mixes) from the first drawn cycle to the last
CustomTable customTableBetween(const std::vector<float>& first, const std::vector<float>& last, int frameCount);
// {"name", "frames": [[256 numbers to 4 decimals] ...]}
Json customTableToJson(const CustomTable& table);
// a saved table, finished; a damaged one: null (and why in the debug log)
CustomTablePtr customTableFromJson(const Json& json);
// a sound's period in samples (YIN, with parabolic interpolation), 0 when it has no clear pitch (30 Hz..2 kHz)
double soundPeriod(const std::vector<float>& mono, int sampleRate);

namespace detail {
// one frame's spectrum (harmonics 1..CUSTOM_FRAME_POINTS/2 - 1), not normalised
void frameSpectrum(const std::vector<float>& frame, wavetable::Spectrum& out);
// CUSTOM_FRAME_POINTS points of one cycle from a spectrum's harmonics 1..CUSTOM_FRAME_POINTS/2 - 1
std::vector<float> frameFromSpectrum(const wavetable::Spectrum& spectrum);
}  // namespace detail

}  // namespace subsynth
