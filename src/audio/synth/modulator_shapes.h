// The envelopes' and LFOs' shapes for the synth window's pictures (ui/synth_dialog.h, and its terminal rows), worked
// out by running the voice's own Envelope (envelope.h) and LfoState (lfo.h) at a rate the picture needs: what is
// drawn is what plays.
#pragma once
#include <vector>

#include "audio/synth_patch.h"

namespace subsynth {

// SUSTAIN_SHARE of the picture: the envelope held at its sustain level (the key held), before its release
constexpr double SUSTAIN_SHARE = 0.2;

// `points` (at least 2) levels 0…1 of envelope `env` (0…ENVELOPES-1) from the key's press to the end of its
// release, fitted to the picture whatever its times (delay, attack, hold, decay, then the sustain held for
// SUSTAIN_SHARE of the picture, then the release). Fail-safe: a bad envelope or value gives a flat (0) line
std::vector<float> envelopeShape(const Patch& patch, int env, int points);

// `points` (at least 2) values -1…1 of two cycles of LFO `lfo` (0…LFOS-1) while the key is held: its shape (a drawn
// one too), phase offset, fade-in (its seconds as cycles at its rate; synced: at `beatSeconds` a beat, the song's)
// and mode (one shot holds its end; sustain and loop hold stop at the loop point; loop point repeats from it).
// Fail-safe: as above
std::vector<float> lfoShape(const Patch& patch, int lfo, int points, double beatSeconds = 0.5);

}  // namespace subsynth
