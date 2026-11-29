// The envelope's settings and its let-go (the frame-by-frame next() is inline in envelope.h).
// Idea for per-stage curves from thi.ng/dsp's ADSR and the power-curve attack shaping common in synths
// (e.g. github.com/thi-ng/umbrella packages/dsp/src/adsr.ts); exponential segments as the old Env.
#include "audio/synth/envelope.h"

#include <algorithm>

#include "audio/synth/safe_number.h"

namespace subsynth {

namespace {
constexpr double LONGEST_STAGE_SECONDS = 3600;  // keeps frame counts finite and in range of int64_t
constexpr double STEEPEST_ATTACK_EXPONENT_ADDED = 4;  // curve ±1: (1 - p)^5 or p^5
}  // namespace

// sets every setting (fail-safe: nonsense becomes a default) and starts at the delay, or the attack if none
void Envelope::start(double delaySeconds, double attackSeconds, double holdSeconds, double decaySeconds,
                     double sustain, double releaseSeconds, double attackCurve, double decayCurve, int sampleRate) {
    const double frameRate = sampleRate > 0 ? sampleRate : 48000;
    auto seconds = [](double value) { return finiteInRange(value, 0, LONGEST_STAGE_SECONDS, 0); };
    attackFrames = std::max(1.0, seconds(attackSeconds) * frameRate);
    const double decayFrames = std::max(1.0, seconds(decaySeconds) * frameRate);
    releaseFrames = std::max(1.0, seconds(releaseSeconds) * frameRate);
    delayFrames = std::llround(seconds(delaySeconds) * frameRate);
    holdFrames = std::llround(seconds(holdSeconds) * frameRate);
    sustainLevel = finiteInRange(sustain, 0, 1, 1);
    attackCurve = finiteInRange(attackCurve, -1, 1, 0);
    attackCurveExponent = 1 + STEEPEST_ATTACK_EXPONENT_ADDED * std::fabs(attackCurve);
    attackBowsUp = attackCurve > 0;
    decayCurve = finiteInRange(decayCurve, 1, 10, 5);
    decayFactor = std::exp(-decayCurve / decayFrames), releaseFactor = std::exp(-decayCurve / releaseFrames);
    releaseFloor = std::exp(-decayCurve);
    level = 0, attackPosition = 0, releaseCurve = 1, releaseFrom = 0, stageFrame = 0;
    stage = delayFrames > 0 ? ENVELOPE_DELAY : ENVELOPE_ATTACK;
}

// new settings for the rest of the envelope (a knob turned while the note sounds): its stage and level kept, the
// stage it is in going on at the new rate (a release keeps its own length: it ends at 0 as it was set to)
void Envelope::retime(double delaySeconds, double attackSeconds, double holdSeconds, double decaySeconds,
                      double sustain, double releaseSeconds, double attackCurve, double decayCurve, int sampleRate) {
    const int keptStage = stage;
    const double keptLevel = level, keptAttack = attackPosition, keptCurve = releaseCurve, keptFrom = releaseFrom;
    const double keptReleaseFrames = releaseFrames, keptReleaseFactor = releaseFactor, keptFloor = releaseFloor;
    const int64_t keptFrame = stageFrame;
    start(delaySeconds, attackSeconds, holdSeconds, decaySeconds, sustain, releaseSeconds, attackCurve, decayCurve,
          sampleRate);
    stage = keptStage, level = keptLevel, attackPosition = keptAttack, releaseCurve = keptCurve, releaseFrom = keptFrom;
    stageFrame = keptFrame;
    if (stage == ENVELOPE_RELEASE)  // (a release under way: as it began, so it still ends at exactly 0)
        releaseFrames = keptReleaseFrames, releaseFactor = keptReleaseFactor, releaseFloor = keptFloor;
}

// starts the release from the current level, unless it is already releasing or done
void Envelope::letGo() {
    if (stage >= ENVELOPE_RELEASE) return;
    stage = ENVELOPE_RELEASE, releaseFrom = level, releaseCurve = 1, stageFrame = 0;
}

}  // namespace subsynth
