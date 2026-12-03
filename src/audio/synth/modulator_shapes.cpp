// The envelopes' and LFOs' shapes for the synth window's pictures (see modulator_shapes.h).
#include "audio/synth/modulator_shapes.h"

#include <algorithm>
#include <cmath>

#include "audio/synth/envelope.h"
#include "audio/synth/lfo.h"

namespace subsynth {

namespace {
// a value made safe: NaN or infinite gives `fallback`, the rest is clamped to lo…hi
double safeValue(double value, double lo, double hi, double fallback) {
    return std::isfinite(value) ? std::clamp(value, lo, hi) : fallback;
}

// a level made safe for drawing: within lo…hi, 0 if not finite
float drawable(double value, double lo, double hi) { return std::isfinite(value) ? (float)std::clamp(value, lo, hi) : 0.0f; }
}  // namespace

// the envelope from the key's press to the end of its release, fitted to `points`
std::vector<float> envelopeShape(const Patch& patch, int env, int points) {
    points = std::max(2, points);
    std::vector<float> shape((size_t)points, 0.0f);
    if (env < 0 || env >= ENVELOPES) return shape;
    const EnvParams& params = ENV[env];
    auto seconds = [&](int param) { return safeValue(patch[param], 0, 1e4, 0); };
    double delay = seconds(params.delay), attack = seconds(params.attack), hold = seconds(params.hold);
    double decay = seconds(params.decay), release = seconds(params.release);
    double total = std::max(1e-3, delay + attack + hold + decay + release) / (1 - SUSTAIN_SHARE);  // (with the sustain)
    // (about four frames to a point; a very long envelope at least one a second)
    int sampleRate = (int)std::clamp(std::ceil(4.0 * points / total), 1.0, 1e8);
    int64_t frames = std::max<int64_t>(points, (int64_t)std::ceil(total * sampleRate));
    int64_t letGoFrame = (int64_t)((total - release) * sampleRate);
    Envelope envelope;
    envelope.start(delay, attack, hold, decay, safeValue(patch[params.sustain], 0, 1, 1), release,
                   safeValue(patch[params.attackCurve], -1, 1, 0), safeValue(patch[params.curve], 1, 10, 5), sampleRate);
    int column = -1;
    for (int64_t frame = 0; frame < frames; frame++) {
        if (frame == letGoFrame) envelope.letGo();
        double level = envelope.next();
        int at = (int)(frame * points / frames);
        float drawn = drawable(level, 0, 1);  // (each point: the highest of its frames, so a peak is never missed)
        shape[(size_t)at] = at != column ? drawn : std::max(shape[(size_t)at], drawn);
        column = at;
    }
    shape[0] = 0.0f;  // (the key's press: from silence, whatever the attack reaches within the first point)
    return shape;
}

// two cycles of the LFO while the key is held
std::vector<float> lfoShape(const Patch& patch, int lfo, int points, double beatSeconds) {
    points = std::max(2, points);
    std::vector<float> shape((size_t)points, 0.0f);
    if (lfo < 0 || lfo >= LFOS) return shape;
    const LfoParams& params = LFO_PARAMS[lfo];
    // its rate as the voice works it out (synth_voice.cpp): synced, a beat division at the song's tempo, else Hz
    int sync = (int)safeValue(patch[params.sync], 0, 11, 0);
    double rate = sync > 0 ? 1.0 / (SYNC_BEATS[sync] * safeValue(beatSeconds, 1e-3, 60, 0.5)) : safeValue(patch[params.rate], 1e-6, 1e4, 1);
    LfoState state;
    state.start((int)safeValue(patch[params.shape], 0, LFO_SHAPES - 1, LFO_SINE), safeValue(patch[params.phase], 0, 1, 0),
                safeValue(patch[params.fade], 0, 1e4, 0), (int)safeValue(patch[params.mode], 0, LFO_MODES - 1, LFO_MODE_REPEAT), 1, 0, 0,
                safeValue(patch[params.loopPoint], 0, 1, 0.5), patch.lfoShapes[lfo].get());
    double step = 2.0 / points;  // (cycles a point; its seconds at the LFO's rate, for the fade-in and chaos)
    for (float& value : shape) value = drawable(state.advance(step, step / rate), -1, 1);
    return shape;
}

}  // namespace subsynth
