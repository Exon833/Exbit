// The filter unit: picks the model, applies the shared drive and keeps every sample finite (see filter_unit.h).
#include "audio/synth/filter_unit.h"

#include <algorithm>
#include <cmath>

namespace subsynth {

// a model's shown name; out of range gives the first's
const char* filterModelName(int model) {
    static const char* const NAMES[FILTER_MODELS] = {"Digital", "Analog", "Ladder", "Diode", "Comb", "Formant",
                                                     "Phaser"};
    return NAMES[model >= 0 && model < FILTER_MODELS ? model : DIGITAL];
}

// every model's buffers allocated for rates up to this one (only the comb has any)
void FilterUnit::reserve(double maxSampleRate) { comb.reserve(maxSampleRate); }

// takes a model's settings for the next 16 frames; a new model starts from silence
void FilterUnit::configure(const FilterSettings& settings) {
    int nextModel = settings.model >= 0 && settings.model < FILTER_MODELS ? settings.model : DIGITAL;
    if (nextModel != model) {
        model = nextModel;
        reset();
    }
    // the drive the voice had: tanh of up to 10× the signal, normalized so ±1 stays ±1, mixed in over drive 0..0.25
    double drive = std::clamp(std::isfinite(settings.drive) ? settings.drive : 0.0, 0.0, 1.0);
    driveGain = 1 + 9 * drive, driveNorm = 1 / std::tanh(driveGain), driveMix = std::min(1.0, drive * 4);
    shapeInput = drive > 0 && model != ANALOG && model != LADDER && model != DIODE;  // (those drive their own tanh)
    switch (model) {
        case DIGITAL: case ANALOG: stateVariable.configure(settings); break;
        case LADDER: case DIODE: fourPole.configure(settings); break;
        case COMB: comb.configure(settings); break;
        case FORMANT: formant.configure(settings); break;
        default: phaser.configure(settings); break;
    }
}

// one sample through the drive and the model; a non-finite result resets the model and gives silence
double FilterUnit::process(double input) {
    double x = std::isfinite(input) ? input : 0.0;
    if (shapeInput) x += (std::tanh(driveGain * x) * driveNorm - x) * driveMix;
    double y;
    switch (model) {
        case DIGITAL: case ANALOG: y = stateVariable.process(x); break;
        case LADDER: case DIODE: y = fourPole.process(x); break;
        case COMB: y = comb.process(x); break;
        case FORMANT: y = formant.process(x); break;
        default: y = phaser.process(x); break;
    }
    if (std::isfinite(y)) return y;
    reset();
    return 0;
}

// silences the current model's state (its settings stay)
void FilterUnit::reset() {
    stateVariable.reset();
    fourPole.reset();
    comb.reset();
    formant.reset();
    phaser.reset();
}

}  // namespace subsynth
