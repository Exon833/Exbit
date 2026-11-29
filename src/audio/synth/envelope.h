// The built-in synth's envelope, frame by frame: DAHDSR. A delay at 0, an attack to 1 (linear, or bowed by its
// curve), a hold at 1, an exponential decay to the sustain level and an exponential release that ends at exactly
// 0 at its time. With no delay, no hold, a linear attack and decay curve 5 it is the old ADSR (synth_voice.cpp's
// Env) bit for bit.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace subsynth {

// the stages in order; an envelope is over once stage == ENVELOPE_DONE (finished())
enum EnvelopeStage : int {
    ENVELOPE_DELAY, ENVELOPE_ATTACK, ENVELOPE_HOLD, ENVELOPE_DECAY, ENVELOPE_RELEASE, ENVELOPE_DONE
};

struct Envelope {
    int stage = ENVELOPE_DONE;
    double level = 0;

    // sets the times (seconds), sustain (0…1), attack curve (-1…1, 0 linear, >0 a faster start, <0 a slower one)
    // and decay curve (1…10: how steep the decay and release fall, e^-curve left at their time) and starts it
    void start(double delaySeconds, double attackSeconds, double holdSeconds, double decaySeconds,
               double sustainLevel, double releaseSeconds, double attackCurve, double decayCurve, int sampleRate);
    // the same settings as start's for the rest of it, its stage and level kept (a knob turned while it sounds)
    void retime(double delaySeconds, double attackSeconds, double holdSeconds, double decaySeconds,
                double sustainLevel, double releaseSeconds, double attackCurve, double decayCurve, int sampleRate);
    // the note is let go: release from wherever the level is now (in any stage before the release)
    void letGo();
    // true once the release has reached 0
    bool finished() const { return stage == ENVELOPE_DONE; }

    // the level for the next frame
    inline double next() {
        switch (stage) {
        case ENVELOPE_DELAY:
            level = 0;
            if (++stageFrame >= delayFrames) stage = ENVELOPE_ATTACK;
            break;
        case ENVELOPE_ATTACK:
            attackPosition += 1.0 / attackFrames;
            level = attackCurveExponent == 1 ? attackPosition : curvedAttack(attackPosition);
            if (level >= 1) level = 1, stageFrame = 0, stage = holdFrames > 0 ? ENVELOPE_HOLD : ENVELOPE_DECAY;
            break;
        case ENVELOPE_HOLD:
            level = 1;
            if (++stageFrame >= holdFrames) stage = ENVELOPE_DECAY;
            break;
        case ENVELOPE_DECAY: level = sustainLevel + (level - sustainLevel) * decayFactor; break;
        case ENVELOPE_RELEASE:
            releaseCurve *= releaseFactor;
            level = releaseFrom * std::max(0.0, (releaseCurve - releaseFloor) / (1 - releaseFloor));
            if (++stageFrame >= (int64_t)releaseFrames) level = 0, stage = ENVELOPE_DONE;
            break;
        default: level = 0;
        }
        return level;
    }

private:
    double attackFrames = 1, releaseFrames = 1, sustainLevel = 1;
    double attackCurveExponent = 1;  // 1: linear
    bool attackBowsUp = false;       // the curve's direction: a faster start (1 - (1-p)^e) or a slower one (p^e)
    double decayFactor = 0, releaseFactor = 0, releaseFloor = 0;
    double attackPosition = 0, releaseCurve = 1, releaseFrom = 0;
    int64_t delayFrames = 0, holdFrames = 0, stageFrame = 0;

    // the attack's level at position 0…1 along it, bowed by the curve
    double curvedAttack(double position) const {
        if (position >= 1) return 1;
        return attackBowsUp ? 1 - std::pow(1 - position, attackCurveExponent) : std::pow(position, attackCurveExponent);
    }
};

}  // namespace subsynth
