// Phaser: identical first-order allpasses (a + z⁻¹)/(1 + a·z⁻¹) at the cutoff (a = (g-1)/(g+1), the bilinear
// transform's, the same as a trapezoidal 2·LP - x), fed back around the chain and mixed half and half with the input so
// they cancel at each 180° turn (J. O. Smith, "Physical Audio Signal Processing", the phasing chapter).
#include <algorithm>
#include <cmath>

#include "audio/synth/filter_unit.h"

namespace subsynth::filter_parts {

namespace {
constexpr double PI = 3.14159265358979323846;
constexpr double MAX_FEEDBACK = 0.9;
}  // namespace

// the stages' coefficient, their number (2 to 12 by morph), the feedback's sign and level
void PhaserFilter::configure(const FilterSettings& settings) {
    double sampleRate = settings.sampleRate > 0 && std::isfinite(settings.sampleRate) ? settings.sampleRate : 48000;
    double cutoff = std::clamp(std::isfinite(settings.cutoffHz) ? settings.cutoffHz : 1000, 20.0, 0.45 * sampleRate);
    double resonance = std::clamp(std::isfinite(settings.resonance) ? settings.resonance : 0.0, 0.0, 1.0);
    double morph = std::clamp(std::isfinite(settings.morph) ? settings.morph : 0.0, 0.0, 1.0);
    double g = std::tan(PI * cutoff / sampleRate);
    allpassGain = (g - 1) / (g + 1);
    stages = 2 + (int)std::lround(morph * (PHASER_MAX_STAGES - 2));
    feedback = (settings.response == RESPONSE_HIGHPASS ? -1 : 1) * MAX_FEEDBACK * resonance;
    inputScale = std::sqrt(1 - std::fabs(feedback));  // (the feedback's peaks kept in hand)
    mixSign = settings.response == RESPONSE_BANDPASS ? -1 : 1;  // (band-pass: peaks where the others notch)
}

// one sample: input plus the last output fed back, through the chain, mixed with the input
double PhaserFilter::process(double x) {
    double v = x * inputScale + feedback * last;
    for (int stage = 0; stage < stages; stage++) {  // (transposed direct form II: one multiply-add on the chain)
        double out = allpassGain * v + state[stage];
        state[stage] = v - allpassGain * out;
        v = out;
    }
    last = v;
    return 0.5 * (x + mixSign * v);
}

}  // namespace subsynth::filter_parts
