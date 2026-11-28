// Ladder: Moog's transistor ladder, four equal one-pole low-passes in a row (Stilson & Smith, "Analyzing the Moog VCF
// with Considerations for Digital Implementation", 1996); high-, band-pass and notch from mixes of the stage outputs,
// as in Oberheim's multimode ladders (Zavalishin, "The Art of VA Filter Design" 2.1, §5.5).
#include "audio/synth/filter_unit.h"

namespace subsynth::filter_parts {

// four cascaded one-poles: ẏ1 = u - y1, ẏn = y(n-1) - yn; each turns 45° at ω = 1, so the loop's gain there is 1/4
const FourPoleShape& transistorLadderShape() {
    static const FourPoleShape shape = {{{-1, 0, 0, 0}, {1, -1, 0, 0}, {0, 1, -1, 0}, {0, 0, 1, -1}}, 1.0, 4.0};
    return shape;
}

// the response from binomial mixes of the input u and the stages (with G = 1/(1+s): yn = Gⁿ·u, 1 - G = s·G)
double transistorLadderOutput(double u, const double stages[4], int response, bool steep, double lowpassGain) {
    double y1 = stages[0], y2 = stages[1], y3 = stages[2], y4 = stages[3];
    double lowpass = (steep ? y4 : y2) * lowpassGain;
    double highpass = steep ? u - 4 * y1 + 6 * y2 - 4 * y3 + y4 : u - 2 * y1 + y2;  // sⁿ·Gⁿ
    switch (response) {
        case RESPONSE_LOWPASS: return lowpass;
        case RESPONSE_HIGHPASS: return highpass;
        case RESPONSE_BANDPASS: return steep ? 4 * (y2 - 2 * y3 + y4) : 2 * (y1 - y2);  // (peak 1 at the cutoff)
        default: return lowpass + highpass + (steep ? 2 * (y2 - 2 * y3 + y4) : 0);  // (1 + s²)ⁿ·Gⁿ⁽²⁾
    }
}

}  // namespace subsynth::filter_parts
