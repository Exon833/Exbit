// Ladder and Diode: a four-state network of trapezoidal integrators around one tanh-saturated feedback, solved
// without a delay in the loop: y = (I - g·A)⁻¹·(s + g·e1·u), then u from the feedback equation (Zavalishin, "The Art
// of VA Filter Design" 2.1, ch. 5: TPT integrators, the ladder's zero-delay feedback and its "cheap" nonlinearity).
#include <algorithm>
#include <cmath>

#include "audio/synth/filter_unit.h"

namespace subsynth::filter_parts {

namespace {
constexpr double PI = 3.14159265358979323846;
constexpr double FEEDBACK_OVERSHOOT = 1.04;  // past the loop's unity gain so full resonance rings on (tanh bounds it)

// inverts (I - g·A) by Gauss-Jordan elimination (diagonally dominant for g > 0, so no pivoting is needed)
void invertNetwork(const double network[4][4], double g, double inverse[4][4]) {
    double work[4][8];
    for (int row = 0; row < 4; row++)
        for (int column = 0; column < 4; column++) {
            work[row][column] = (row == column ? 1.0 : 0.0) - g * network[row][column];
            work[row][column + 4] = row == column ? 1.0 : 0.0;
        }
    for (int pivot = 0; pivot < 4; pivot++) {
        double scale = 1 / work[pivot][pivot];
        for (int column = 0; column < 8; column++) work[pivot][column] *= scale;
        for (int row = 0; row < 4; row++) {
            if (row == pivot) continue;
            double factor = work[row][pivot];
            for (int column = 0; column < 8; column++) work[row][column] -= factor * work[pivot][column];
        }
    }
    for (int row = 0; row < 4; row++)
        for (int column = 0; column < 4; column++) inverse[row][column] = work[row][column + 4];
}
}  // namespace

// solves the network for this cutoff and sets the feedback, drive and pass-band make-up gains
void FourPoleFilter::configure(const FilterSettings& settings) {
    double sampleRate = settings.sampleRate > 0 && std::isfinite(settings.sampleRate) ? settings.sampleRate : 48000;
    double cutoff = std::clamp(std::isfinite(settings.cutoffHz) ? settings.cutoffHz : 1000, 20.0, 0.45 * sampleRate);
    double resonance = std::clamp(std::isfinite(settings.resonance) ? settings.resonance : 0.0, 0.0, 1.0);
    double drive = std::clamp(std::isfinite(settings.drive) ? settings.drive : 0.0, 0.0, 1.0);
    diode = settings.model == DIODE;
    steep = settings.steep;
    response = std::clamp(settings.response, 0, RESPONSES - 1);
    const FourPoleShape& shape = diode ? diodeLadderShape() : transistorLadderShape();
    // prewarped so the loop's 180° point (where it resonates) lands exactly on the cutoff
    double g = std::tan(PI * cutoff / sampleRate) / shape.resonanceFrequency;
    invertNetwork(shape.network, g, solved);
    for (int row = 0; row < 4; row++) inputColumn[row] = g * solved[row][0];
    feedback = resonance * shape.selfOscillation * FEEDBACK_OVERSHOOT;
    lowpassGain = 1 + feedback;  // (the feedback's bass loss made up: low-pass keeps unity gain at DC)
    inputGain = 1 + 4 * drive;
    outputGain = 1 / std::sqrt(inputGain);  // (the drive half taken back out)
}

// one sample: the states' part of y4, the feedback solved for u, tanh, then the stages and their new states
double FourPoleFilter::process(double x) {
    double fromStates[4];
    for (int row = 0; row < 4; row++)
        fromStates[row] = solved[row][0] * state[0] + solved[row][1] * state[1] + solved[row][2] * state[2] +
                          solved[row][3] * state[3];
    double u = fastTanh((x * inputGain - feedback * fromStates[3]) / (1 + feedback * inputColumn[3]));
    double stages[4];
    for (int row = 0; row < 4; row++) {
        stages[row] = fromStates[row] + inputColumn[row] * u;
        state[row] = 2 * stages[row] - state[row];
    }
    double y = diode ? diodeLadderOutput(u, stages, response, steep, lowpassGain)
                     : transistorLadderOutput(u, stages, response, steep, lowpassGain);
    return y * outputGain;
}

}  // namespace subsynth::filter_parts
