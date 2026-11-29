// The synth effects chain (synth_effects.h): Exbit's built-in effects made, set from the patch's controls and
// run one after another over the voices' sound, in their Order.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <string>
#include <utility>

#include "audio/synth/synth_effects.h"
#include "audio/synth/synth_effects_filter.h"
#include "core/util.h"
#include "effects/builtin.h"

namespace subsynth::fx {

namespace {
constexpr int BLOCK = 4096;  // frames the effects are given at once
constexpr double LONGEST_DRIVE_DB = 36;
constexpr int64_t LONG_AGO = INT64_MAX / 2;  // frames since sound came in, for a chain that has heard none
using Maker = std::unique_ptr<effects::Effect> (*)();
// the chain's effects in default order by their On controls: the distortion is two effects (picked by its type), the
// Filter FX none (the synth's own filter)
const std::pair<int, Maker> KINDS[] = {
    {FX_DISTORTION_ON, effects::makeSaturation}, {FX_DISTORTION_ON, effects::makeBitcrusher},
    {FX_COMPRESSOR_ON, effects::makeMultibandCompressor}, {FX_EQ_ON, effects::makeEq},
    {FX_CHORUS_ON, effects::makeChorus}, {FX_PHASER_ON, effects::makePhaserFlanger},
    {FX_FLANGER_ON, effects::makePhaserFlanger}, {FX_DELAY_ON, effects::makeDelay},
    {FX_REVERB_ON, effects::makeReverb}, {FX_FILTER_ON, nullptr}};

// the song's beat, seconds (not usable: 120 bpm's)
double saneBeat(double beatSeconds) { return std::isfinite(beatSeconds) && beatSeconds > 0 ? beatSeconds : 0.5; }
}  // namespace

// one effect of the chain (a built-in effect, or the Filter FX); wetMix 0…1 when the chain mixes it with its input
// (the phaser and flanger have no mix of their own), else -1; order: its Order control; on: running
struct Chain::Stage {
    int onParam = 0;
    Maker maker = nullptr;
    std::unique_ptr<effects::Effect> effect;
    std::unique_ptr<FilterStage> filter;
    double wetMix = -1;
    int order = 0;
    bool on = false;

    // (main thread) its effect made and prepared (its keys tried once: a missing one throws here), or its filter;
    // false: it failed and is left out
    bool make(int sampleRate);
    // its effect On in these values (the distortion's two: the one of its type)
    bool wanted(const double* fxValues) const;
    // its effect's controls, its mix, Order and the song's beat from these values (no allocation)
    void set(const double* fxValues, double beat);
    // what it holds cleared, worked out again from its controls (no allocation)
    void restart() { filter ? filter->restart() : effect->reset(); }
};

Chain::Chain() = default;
Chain::~Chain() = default;
Chain::Chain(Chain&&) noexcept = default;
Chain& Chain::operator=(Chain&&) noexcept = default;

// a built-in effect's parameter set in its own units (an unknown key throws)
static void setInUnits(effects::Effect& effect, const char* key, double valueInUnits) {
    int index = effect.key(key);
    effect.setParam((uint32_t)index, effect.params()[index].toNormal(valueInUnits));
}

// an effect's Order control: the first control named "Order" after its On (none: the last control, the filter's)
static int orderParamOf(int onParam) {
    int param = onParam + 1;
    while (param < FX_PARAMS - 1 && std::strcmp(fxInfo(param).name, "Order") != 0) param++;
    return param;
}

// every value not finite made silence (one effect's fault must not poison the rest of the chain)
static void keepFinite(float* const* rows, int frames) {
    for (int channel = 0; channel < 2; channel++)
        for (int frame = 0; frame < frames; frame++)
            if (!std::isfinite(rows[channel][frame])) rows[channel][frame] = 0.0f;
}

// any value louder than an effect's silence (effects::SILENT)
static bool anySound(float* const* rows, int frames) {
    for (int channel = 0; channel < 2; channel++)
        for (int frame = 0; frame < frames; frame++)
            if (std::fabs(rows[channel][frame]) > effects::SILENT) return true;
    return false;
}

// its effect made and prepared (its keys tried once: a missing one throws here), or its filter; false: left out
bool Chain::Stage::make(int sampleRate) {
    try {
        if (!maker) {
            filter = std::make_unique<FilterStage>(sampleRate);
            return true;
        }
        effect = maker();
        effect->prepare(sampleRate, BLOCK);
        set(nullptr, 0.5);
        return true;
    } catch (const std::exception& error) {
        util::debugf("synth effects: %s skipped: %s\n", fxInfo(onParam).section, error.what());
        return false;
    }
}

// its effect On in these values (the distortion's two: the one of its type)
bool Chain::Stage::wanted(const double* fxValues) const {
    if (fxValue(fxValues, onParam) < 0.5) return false;
    return onParam != FX_DISTORTION_ON ||
           (maker == effects::makeSaturation) == (fxValue(fxValues, FX_DISTORTION_TYPE) <= FOLD);
}

// its effect's controls, its mix, Order and the song's beat from these values (no allocation)
void Chain::Stage::set(const double* fxValues, double beat) {
    auto value = [&](int fxParam) { return fxValue(fxValues, fxParam); };
    order = (int)value(orderParamOf(onParam));
    if (filter) return filter->set(fxValues);
    effects::Effect& fx = *effect;
    fx.setTransport(60.0 / beat, 4, 4, false, 0);
    switch (onParam) {
        case FX_DISTORTION_ON: {
            setInUnits(fx, "mix", value(FX_DISTORTION_MIX));
            int distortionType = (int)value(FX_DISTORTION_TYPE);
            double drive = value(FX_DISTORTION_DRIVE), driveFraction = drive / LONGEST_DRIVE_DB;
            if (maker == effects::makeSaturation) {
                setInUnits(fx, "drive", drive);
                setInUnits(fx, "shape", distortionType);
                break;
            }
            // (drive: 12 bits down to 1, or held 1 to 64 frames; its default 12 dB: the bit-crusher's 8 bits, 4×)
            bool crush = distortionType == BIT_CRUSH;
            setInUnits(fx, "bits", crush ? std::nearbyint(12 - 11 * driveFraction) : 16);
            setInUnits(fx, "downsample", crush ? 1 : std::nearbyint(std::exp2(6 * driveFraction)));
            break;
        }
        case FX_COMPRESSOR_ON: {
            double amount = value(FX_COMPRESSOR_AMOUNT) / 100;  // (OTT-like: all three bands squeezed, made up)
            static const char* const BANDS[3][3] = {{"low_threshold", "low_ratio", "low_gain"},
                                                    {"mid_threshold", "mid_ratio", "mid_gain"},
                                                    {"high_threshold", "high_ratio", "high_gain"}};
            for (const auto& band : BANDS) {
                setInUnits(fx, band[0], -36 * amount);
                setInUnits(fx, band[1], 1 + 7 * amount);
                setInUnits(fx, band[2], 12 * amount);
            }
            setInUnits(fx, "attack", value(FX_COMPRESSOR_ATTACK));
            setInUnits(fx, "release", value(FX_COMPRESSOR_RELEASE));
            setInUnits(fx, "output", value(FX_COMPRESSOR_GAIN));
            break;
        }
        case FX_EQ_ON:
            setInUnits(fx, "low_gain", value(FX_EQ_LOW_GAIN));
            setInUnits(fx, "mid_freq", value(FX_EQ_MID_FREQ));
            setInUnits(fx, "mid_gain", value(FX_EQ_MID_GAIN));
            setInUnits(fx, "high_gain", value(FX_EQ_HIGH_GAIN));
            break;
        case FX_CHORUS_ON:
            setInUnits(fx, "rate", value(FX_CHORUS_RATE));
            setInUnits(fx, "depth", value(FX_CHORUS_DEPTH));
            setInUnits(fx, "voices", value(FX_CHORUS_VOICES));
            setInUnits(fx, "mix", value(FX_CHORUS_MIX));
            break;
        case FX_PHASER_ON:  // (the phaser and the flanger: one built-in effect in its two modes, controls in order)
        case FX_FLANGER_ON:
            wetMix = value(onParam + 4) / 100;
            setInUnits(fx, "mode", onParam == FX_FLANGER_ON);
            setInUnits(fx, "lfo_rate", value(onParam + 1));
            setInUnits(fx, "depth", value(onParam + 2));
            setInUnits(fx, "feedback", value(onParam + 3));
            break;
        case FX_DELAY_ON: {
            int time = (int)value(FX_DELAY_SYNC);
            bool synced = time != DELAY_FREE;
            setInUnits(fx, "sync", synced);
            static const char* const SIDES[2][2] = {{"left", "left_beats"}, {"right", "right_beats"}};
            for (const auto& side : SIDES) {
                setInUnits(fx, side[0], value(FX_DELAY_TIME));
                if (synced) setInUnits(fx, side[1], time);
            }
            setInUnits(fx, "feedback", value(FX_DELAY_FEEDBACK));
            setInUnits(fx, "pingpong", value(FX_DELAY_PINGPONG));
            setInUnits(fx, "mix", value(FX_DELAY_MIX));
            break;
        }
        default:  // (the reverb)
            setInUnits(fx, "size", value(FX_REVERB_SIZE));
            setInUnits(fx, "damping", value(FX_REVERB_DAMPING));
            setInUnits(fx, "predelay", value(FX_REVERB_PREDELAY));
            setInUnits(fx, "mix", value(FX_REVERB_MIX));
    }
}

// makes and sets the effects that are On (nothing allocated for those Off); values indexed by FxParam
void Chain::prepare(const double* fxValues, int sampleRate, double beatSeconds) {
    stages.clear();
    running.clear();
    framesSinceSound = LONG_AGO, tailFrames = 0, this->sampleRate = 0;
    if (sampleRate <= 0) {
        util::debugf("synth effects: no sample rate (%d), the chain is off\n", sampleRate);
        return;
    }
    double beat = saneBeat(beatSeconds);
    for (const auto& [onParam, maker] : KINDS) {
        Stage stage{onParam, maker};
        if (!stage.wanted(fxValues) || !stage.make(sampleRate)) continue;
        stage.set(fxValues, beat);
        stage.restart();
        stage.on = true;
        stages.push_back(std::move(stage));
    }
    this->sampleRate = sampleRate;
    running.reserve(stages.size());
    orderRunning();
    tailFrames = (int64_t)(fxTailSeconds(fxValues, beat) * sampleRate);
    dryLeft.assign(BLOCK, 0.0f);
    dryRight.assign(BLOCK, 0.0f);
}

// every effect made and allocated for this rate, all Off until update()
void Chain::prepareAll(int sampleRate, int maxBlock) {
    stages.clear();
    running.clear();
    framesSinceSound = LONG_AGO, tailFrames = 0, this->sampleRate = 0;
    fxInfo(0);  // (its tables built here, not on the audio thread)
    if (sampleRate <= 0) {
        util::debugf("synth effects: no sample rate (%d), the chain is off\n", sampleRate);
        return;
    }
    for (const auto& [onParam, maker] : KINDS) {
        Stage stage{onParam, maker};
        if (stage.make(sampleRate)) stages.push_back(std::move(stage));
    }
    this->sampleRate = sampleRate;
    running.reserve(stages.size());
    dryLeft.assign(BLOCK, 0.0f);
    dryRight.assign(BLOCK, 0.0f);
}

// the effects On in these values switched on (from silence) and set, the rest off, all in their Order
void Chain::update(const double* fxValues, double beatSeconds) {
    double beat = saneBeat(beatSeconds);
    for (Stage& stage : stages) {
        bool on = stage.wanted(fxValues);
        if (on) stage.set(fxValues, beat);
        if (on && !stage.on) stage.restart();  // (switched Off, it keeps what it held until switched On again)
        stage.on = on;
    }
    orderRunning();
    tailFrames = (int64_t)(fxTailSeconds(fxValues, beat) * sampleRate);
}

// `running`: the stages On, in their Order (ties: the default order, as a stable sort); room for all reserved
void Chain::orderRunning() {
    running.clear();
    for (Stage& stage : stages) {
        if (!stage.on) continue;
        running.push_back(&stage);
        for (size_t at = running.size() - 1; at > 0 && running[at - 1]->order > stage.order; at--)
            std::swap(running[at - 1], running[at]);
    }
}

// what every effect holds cleared: delay lines, reverb tails
void Chain::clear() {
    for (Stage& stage : stages) stage.restart();
    framesSinceSound = LONG_AGO;
}

// anything may still be coming out: an effect On, and the last sound came in less than fxTailSeconds ago
bool Chain::ringing() const { return !running.empty() && framesSinceSound < tailFrames; }

// any effect On
bool Chain::active() const { return !running.empty(); }

// in place, any frame count (in blocks the effects accept)
void Chain::process(float* left, float* right, int frames) {
    if (running.empty() || !left || !right) return;
    for (int done = 0; done < frames; done += BLOCK) {
        int count = std::min(BLOCK, frames - done);
        float* rows[2] = {left + done, right + done};
        keepFinite(rows, count);
        framesSinceSound = anySound(rows, count) ? 0 : framesSinceSound + count;
        for (Stage* runningStage : running) {
            Stage& stage = *runningStage;
            if (stage.filter) {
                stage.filter->process(rows, count);
                keepFinite(rows, count);
                continue;
            }
            if (stage.wetMix >= 0) {
                std::copy(rows[0], rows[0] + count, dryLeft.begin());
                std::copy(rows[1], rows[1] + count, dryRight.begin());
            }
            stage.effect->process(rows, nullptr, rows, count);
            if (stage.wetMix >= 0) {
                float wet = (float)stage.wetMix, dry = 1 - wet;
                for (int frame = 0; frame < count; frame++) {
                    rows[0][frame] = dry * dryLeft[frame] + wet * rows[0][frame];
                    rows[1][frame] = dry * dryRight[frame] + wet * rows[1][frame];
                }
            }
            keepFinite(rows, count);
        }
    }
}

}  // namespace subsynth::fx
