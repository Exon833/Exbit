// One cycle of an oscillator as the voice plays it: the spectrum the spectral oscillator builds (synth_voice.cpp,
// each SPECTRAL_BLOCK) and, for the synth window's wave pictures (ui/synth_dialog.h, and its terminal rows), that
// cycle read through the oscillator's phase warp. Both from the same code, so the picture can't drift from the sound.
#pragma once
#include <vector>

#include "audio/synth/wavetable.h"
#include "audio/synth_patch.h"

namespace subsynth {

// the spectrum oscillator `osc` plays for `wave` (a classic Wave, a table from TABLE_WAVES on, or customWave(): the
// oscillator's own table, a saw without one) at this frame (0…1), pulse width and morph amount (the patch's morph)
void oscillatorSpectrum(const Patch& patch, int osc, int wave, double frame, double width, double morphAmount,
                        wavetable::Spectrum& out);

// `points` (at least 2) samples of one cycle of oscillator `osc` as the patch sets it, unmodulated: its wave or frame,
// morphed, band-limited to what `points` can show, read through its phase warp (an FM / RM warp: the oscillator's
// own cycle; a Drawn synth's Osc 1: the drawing). Fail-safe: a bad oscillator or value gives a flat (0) line
std::vector<float> oscillatorCycle(const Patch& patch, int osc, int points);

}  // namespace subsynth
