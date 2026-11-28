// How long the synth effects chain (synth_effects.h) rings after its input stops.
#include <algorithm>
#include <cmath>

#include "audio/synth/synth_effects.h"
#include "effects/builtin.h"

namespace subsynth::fx {

namespace {
constexpr double LONGEST_TAIL_S = 30, LONGEST_ECHO_S = 4;  // (the delay effect holds 4 s, effects/time.cpp)
constexpr double OTHER_EFFECTS_TAIL_S = 0.2;               // the chorus', phaser's, flanger's, compressor's ring
// the reverb's longest comb (frames at 44.1 kHz, its right side's) and its feedback for a size: Freeverb's, as
// effects/time.cpp's reverb has them
constexpr double LONGEST_COMB_S = (1617 + 23) / 44100.0;
double combFeedback(double sizePercent) { return sizePercent / 100 * 0.28 + 0.7; }
}  // namespace

// how long the chain rings after its input stops (delay echoes to -60 dB, reverb decay), at most 30 s; 0: all Off
double fxTailSeconds(const double* fxValues, double beatSeconds) {
    auto value = [&](int fxParam) { return fxValue(fxValues, fxParam); };
    double beat = std::isfinite(beatSeconds) && beatSeconds > 0 ? beatSeconds : 0.5, tail = 0;
    if (value(FX_DELAY_ON) >= 0.5) {
        int time = (int)value(FX_DELAY_SYNC);
        double echo = time == DELAY_FREE ? value(FX_DELAY_TIME) / 1000 : effects::DELAY_BEATS[time] * beat;
        double feedback = value(FX_DELAY_FEEDBACK) / 100;  // (echoes to -60 dB: feedback^n = 10^-3)
        double repeats = feedback > 1e-3 ? 3 / -std::log10(feedback) : 0;
        tail += std::min(echo, LONGEST_ECHO_S) * (1 + repeats);
    }
    if (value(FX_REVERB_ON) >= 0.5)  // (T60 of its longest comb, damping left out: never too short)
        tail += LONGEST_COMB_S * 3 / -std::log10(combFeedback(value(FX_REVERB_SIZE))) + value(FX_REVERB_PREDELAY) / 1000;
    for (int onParam : {FX_DISTORTION_ON, FX_COMPRESSOR_ON, FX_EQ_ON, FX_CHORUS_ON, FX_PHASER_ON, FX_FLANGER_ON})
        if (value(onParam) >= 0.5) {
            tail += OTHER_EFFECTS_TAIL_S;
            break;
        }
    return std::min(tail, LONGEST_TAIL_S);
}

}  // namespace subsynth::fx
