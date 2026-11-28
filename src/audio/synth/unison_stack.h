// The built-in synth's unison voices stacked into intervals (Unison ▸ Stack: an octave, a fifth, a chord, the
// harmonic series…), as Vital stacks its unison: each voice's pitch raised by its place in the stack, on top of its
// detune. The voices take the stack's notes in turn from the lowest, so every note gets voices whatever the count.
#pragma once

namespace subsynth {

// how many semitones `voice` (0…voices-1) of a unison stacked in `style` (synth_patch.cpp's STACKS) is raised
double unisonStackSemitones(int style, int voice, int voices);

}  // namespace subsynth
