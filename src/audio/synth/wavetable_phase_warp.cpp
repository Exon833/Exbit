// Phase warps: distortions done on the phase a cycle is read at (Vital's phase-distortion modes and Casio's CZ
// phase distortion as ideas, written our own way). Every warp is the identity at amount 0.
#include <algorithm>

#include "audio/synth/wavetable.h"

namespace subsynth::wavetable {

namespace {
constexpr double PI = 3.14159265358979323846;

// how many times sync and formant read the cycle per note period: 1 to 16
double syncRatio(double amount) { return 1 + 15 * amount; }
// the exponent of bend and squeeze: 1 to 4
double curveExponent(double amount) { return 1 + 3 * amount; }
// the part of the period pulse squeezes the whole cycle into: 1 down to 0.05
double pulseWidth(double amount) { return 1 - 0.95 * amount; }
// where phase distortion reaches the cycle's middle: 0.5 down to 0.05
double distortKnee(double amount) { return 0.5 - 0.45 * amount; }
// an amount made safe: not a number counts as 0, the rest clamped to 0..1
double safeAmount(double amount) { return std::isfinite(amount) ? std::clamp(amount, 0.0, 1.0) : 0.0; }
// a phase wrapped into 0..1 (1 itself and anything not a number becoming 0)
double wrapPhase(double phase) {
    double wrapped = std::isfinite(phase) ? phase - std::floor(phase) : 0.0;
    return wrapped < 1 ? wrapped : 0.0;
}
}  // namespace

// the warp's name ("Sync"); an unknown index gives "None"
const char* warpName(int warp) {
    static const char* const names[PHASE_WARPS] = {"None",     "Sync",   "Formant", "Bend",          "Squeeze",
                                                   "Quantize", "Mirror", "Pulse",   "Phase Distort"};
    return names[warp >= 0 && warp < PHASE_WARPS ? warp : WARP_NONE];
}

// the warped phase (0..1) for `phase` at `amount`; `gain` gets the level to multiply the sample by (1 but formant's)
double warpPhase(int warp, double amount, double phase, double& gain) {
    gain = 1;
    phase = wrapPhase(phase);
    amount = safeAmount(amount);
    if (amount <= 0) return phase;
    double warped = phase;
    switch (warp) {
    case WARP_SYNC: warped = phase * syncRatio(amount); break;
    case WARP_FORMANT:  // a raised-cosine window over the period fades the sync's restart out (fully by 0.25)
        warped = phase * syncRatio(amount);
        gain = 1 - std::min(1.0, 4 * amount) * (0.5 + 0.5 * std::cos(2 * PI * phase));
        break;
    case WARP_BEND: warped = std::pow(phase, curveExponent(amount)); break;
    case WARP_SQUEEZE: {
        double fromMiddle = 2 * phase - 1;
        warped = 0.5 + 0.5 * std::copysign(std::pow(std::fabs(fromMiddle), curveExponent(amount)), fromMiddle);
        break;
    }
    case WARP_QUANTIZE: {
        double steps = std::max(2.0, std::round(std::pow(2.0, 8 * (1 - amount))));
        warped = std::floor(phase * steps) / steps;
        break;
    }
    case WARP_MIRROR: {
        double forwardsThenBack = phase < 0.5 ? 2 * phase : 2 - 2 * phase;
        warped = phase + amount * (forwardsThenBack - phase);
        break;
    }
    case WARP_PULSE: warped = std::min(1.0, phase / pulseWidth(amount)); break;
    case WARP_PHASE_DISTORT: {
        double knee = distortKnee(amount);
        warped = phase < knee ? 0.5 * phase / knee : 0.5 + 0.5 * (phase - knee) / (1 - knee);
        break;
    }
    default: break;  // none (and any unknown warp)
    }
    return wrapPhase(warped);
}

// the warp's steepest phase speed against the note, for band-limiting (maxHarmonic = nyquist / (f0 * speed))
double warpSpeed(int warp, double amount) {
    amount = safeAmount(amount);
    if (amount <= 0) return 1;
    switch (warp) {
    case WARP_SYNC:
    case WARP_FORMANT: return syncRatio(amount);
    case WARP_BEND:
    case WARP_SQUEEZE: return curveExponent(amount);
    case WARP_MIRROR: return 1 + amount;  // (the steeper of the 1 + a forwards and 1 - 3a backwards slopes)
    case WARP_PULSE: return 1 / pulseWidth(amount);
    case WARP_PHASE_DISTORT: return 0.5 / distortKnee(amount);
    // shortcut: quantize's steps are jumps (aliasing like a naive saw's), not speed; a stepped cycle would need
    // its own band-limited table per step count to be clean
    default: return 1;
    }
}

}  // namespace subsynth::wavetable
