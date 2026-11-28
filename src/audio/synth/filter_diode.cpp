// Diode: the TB-303's diode ladder, whose four capacitors share currents with their neighbours, so the linear part
// is an RC ladder with denominator s⁴ + 7s³ + 15s² + 10s + 1 (Stinchcombe, "Analysis of the Moog Transistor Ladder
// and Derivative Filters", 2008; the diode ladder as in Zavalishin, "The Art of VA Filter Design" 2.1, §5.10).
#include "audio/synth/filter_unit.h"

namespace subsynth::filter_parts {

// ẏ1 = u - 2y1 + y2, ẏ2 = y1 - 2y2 + y3, ẏ3 = y2 - 2y3 + y4, ẏ4 = y3 - y4: the loop turns 180° at ω² = 10/7,
// where |H| = 49/901, so the loop's gain reaches 1 at k = 901/49
const FourPoleShape& diodeLadderShape() {
    static const FourPoleShape shape = {
        {{-2, 1, 0, 0}, {1, -2, 1, 0}, {0, 1, -2, 1}, {0, 0, 1, -1}}, 1.1952286093343936, 901.0 / 49.0};
    return shape;
}

// low-pass from the last stage (24 dB) or the second (12 dB); high-pass from mixes that cancel the denominator's low
// terms (the stages are y1 = (s³+5s²+6s+1)·y4, y2 = (s²+3s+1)·y4, y3 = (s+1)·y4): s⁴/D for 24 dB, s²(s²+7s+15)/D for
// 12; band-pass and notch fall back to low-pass (the diode ladder is a low-pass circuit)
double diodeLadderOutput(double u, const double stages[4], int response, bool steep, double lowpassGain) {
    double y1 = stages[0], y2 = stages[1], y3 = stages[2], y4 = stages[3];
    if (response != RESPONSE_HIGHPASS) return (steep ? y4 : y2) * lowpassGain;
    return steep ? u - 7 * y1 + 20 * y2 - 28 * y3 + 14 * y4 : u - 10 * y3 + 9 * y4;
}

}  // namespace subsynth::filter_parts
