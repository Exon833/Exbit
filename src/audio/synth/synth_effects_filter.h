// The synth effects chain's Filter FX (synth_effects.h): the synth's own filter (FilterUnit) over the chain's sound,
// one unit per side, set from the "fx_filter_*" controls and mixed with its input.
#pragma once
#include "audio/synth/filter_unit.h"

namespace subsynth::fx {

struct FilterStage {
    FilterSettings settings;
    double mix = 1;  // 0..1
    FilterUnit units[2];
    int framesUntilConfigure = 0;  // (the units are configured every 16 frames, counted across calls)
    // the settings from the controls, both units configured once (the comb's line allocated here, not in process)
    FilterStage(const double* fxValues, int sampleRate);
    // in place, any frame count
    void process(float* const* rows, int frames);
};

}  // namespace subsynth::fx
