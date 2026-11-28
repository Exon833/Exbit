// Digital and Analog: Simper's trapezoidal state-variable filter (cytomic.com "SvfLinearTrapOptimised2"), one stage
// for 12 dB, a second unresonant (Butterworth) stage for 24 dB so the resonance peak stays where it was.
#include <algorithm>
#include <cmath>

#include "audio/synth/filter_unit.h"

namespace subsynth::filter_parts {

namespace {
constexpr double PI = 3.14159265358979323846;
constexpr double BUTTERWORTH_DAMPING = 1.4142135623730951;  // k = 1/Q, Q = 1/√2
}  // namespace

// the coefficients for a cutoff (clamped to 20 Hz..0.45 of the rate) and a damping k (2 = no resonance)
SvfCoefficients svfCoefficients(double cutoffHz, double damping, double sampleRate) {
    double clampedCutoff = std::clamp(cutoffHz, 20.0, 0.45 * sampleRate);
    double g = std::tan(PI * clampedCutoff / sampleRate);
    SvfCoefficients c;
    c.k = damping;
    c.a1 = 1 / (1 + g * (g + damping)), c.a2 = g * c.a1, c.a3 = g * c.a2;
    return c;
}

// the voice's old filter formulas (Digital), or the same with a saturating band-pass state (Analog)
void StateVariableFilter::configure(const FilterSettings& settings) {
    double sampleRate = settings.sampleRate > 0 && std::isfinite(settings.sampleRate) ? settings.sampleRate : 48000;
    double cutoff = std::isfinite(settings.cutoffHz) ? settings.cutoffHz : 1000;
    double resonance = std::clamp(std::isfinite(settings.resonance) ? settings.resonance : 0.0, 0.0, 1.0);
    response = std::clamp(settings.response, 0, RESPONSES - 1);
    steep = settings.steep;
    saturate = settings.model == ANALOG;
    first = svfCoefficients(cutoff, 2 - 1.96 * resonance, sampleRate);  // (k 0.04 at full resonance: Q 25)
    second = svfCoefficients(cutoff, BUTTERWORTH_DAMPING, sampleRate);
    comp = response == RESPONSE_BANDPASS ? 1.0 : 1 / (1 + 1.5 * resonance);  // (the resonance's level kept in hand)
    // Analog: drive pushes the signal into the state's tanh, then is half taken back out
    double drive = std::clamp(std::isfinite(settings.drive) ? settings.drive : 0.0, 0.0, 1.0);
    inputGain = saturate ? 1 + 4 * drive : 1;
    outputGain = 1 / std::sqrt(inputGain);
}

// one sample: Digital at 12 dB is the voice's old arithmetic exactly (no extra multiplies on that path)
double StateVariableFilter::process(double x) {
    if (!saturate && !steep) return runSvfStage(firstStage, first, x, response, false) * comp;
    double y = runSvfStage(firstStage, first, x * inputGain, response, saturate);
    if (steep) y = runSvfStage(secondStage, second, y, response, saturate);
    return y * comp * outputGain;
}

}  // namespace subsynth::filter_parts
