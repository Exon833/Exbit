// The synth effects chain's Filter FX (synth_effects_filter.h).
#include "audio/synth/synth_effects_filter.h"

#include "audio/synth/synth_effects.h"

namespace subsynth::fx {

namespace {
constexpr int CONTROL_RATE_FRAMES = 16;  // as the voice configures its filters (filter_unit.h)
}  // namespace

// the settings from the controls, both units configured once (the comb's line allocated here, not in process)
FilterStage::FilterStage(const double* fxValues, int sampleRate) {
    auto value = [&](int fxParam) { return fxValue(fxValues, fxParam); };
    settings.model = (int)value(FX_FILTER_MODEL);
    settings.response = (int)value(FX_FILTER_TYPE);
    settings.cutoffHz = value(FX_FILTER_CUTOFF);
    settings.resonance = value(FX_FILTER_RESONANCE) / 100;
    settings.drive = value(FX_FILTER_DRIVE) / 100;
    settings.morph = value(FX_FILTER_MORPH) / 100;
    settings.sampleRate = sampleRate;
    mix = value(FX_FILTER_MIX) / 100;
    for (FilterUnit& unit : units) unit.configure(settings);
    framesUntilConfigure = CONTROL_RATE_FRAMES;
}

// in place, any frame count
void FilterStage::process(float* const* rows, int frames) {
    for (int frame = 0; frame < frames; frame++) {
        if (framesUntilConfigure-- == 0) {
            for (FilterUnit& unit : units) unit.configure(settings);
            framesUntilConfigure = CONTROL_RATE_FRAMES - 1;
        }
        for (int channel = 0; channel < 2; channel++) {
            double dry = rows[channel][frame], wet = units[channel].process(dry);
            rows[channel][frame] = (float)(dry + (wet - dry) * mix);  // (mix 0: the dry sample exactly)
        }
    }
}

}  // namespace subsynth::fx
