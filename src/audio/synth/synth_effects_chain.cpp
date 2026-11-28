// The synth effects chain (synth_effects.h): Exbit's built-in effects made, set from the patch's controls and
// run one after another over the voices' sound, in their Order.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <string>

#include "audio/synth/synth_effects.h"
#include "audio/synth/synth_effects_filter.h"
#include "core/util.h"
#include "effects/builtin.h"

namespace subsynth::fx {

namespace {
constexpr int BLOCK = 4096;  // frames the effects are given at once
constexpr double LONGEST_DRIVE_DB = 36;
}  // namespace

// one effect of the chain (a built-in effect, or the Filter FX); wetMix 0…1 when the chain mixes it with its input
// (the phaser and flanger have no mix of their own), else -1; order: its Order control
struct Chain::Stage {
    std::unique_ptr<effects::Effect> effect;
    double wetMix = -1;
    int order = 0;
    std::unique_ptr<FilterStage> filter;
};

Chain::Chain() = default;
Chain::~Chain() = default;
Chain::Chain(Chain&&) noexcept = default;
Chain& Chain::operator=(Chain&&) noexcept = default;

// a built-in effect's parameter set in its own units (an unknown key throws: the effect is skipped)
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

// makes and sets the effects that are On (nothing allocated for those Off); values indexed by FxParam
void Chain::prepare(const double* fxValues, int sampleRate, double beatSeconds) {
    stages.clear();
    if (sampleRate <= 0) {
        util::debugf("synth effects: no sample rate (%d), the chain is off\n", sampleRate);
        return;
    }
    double beat = std::isfinite(beatSeconds) && beatSeconds > 0 ? beatSeconds : 0.5;
    auto value = [&](int fxParam) { return fxValue(fxValues, fxParam); };
    // an effect made by `make`, `setControls` setting it from the patch, prepared and added (failing: skipped)
    auto add = [&](int onParam, std::unique_ptr<effects::Effect> (*make)(), double wetMix, auto setControls) {
        if (value(onParam) < 0.5) return;
        try {
            Stage stage{make(), wetMix, (int)value(orderParamOf(onParam))};
            setControls(*stage.effect);
            stage.effect->setTransport(60.0 / beat, 4, 4, false, 0);
            stage.effect->prepare(sampleRate, BLOCK);
            stages.push_back(std::move(stage));
        } catch (const std::exception& error) {
            util::debugf("synth effects: %s skipped: %s\n", fxInfo(onParam).section, error.what());
        }
    };
    int distortionType = (int)value(FX_DISTORTION_TYPE);
    double drive = value(FX_DISTORTION_DRIVE), driveFraction = drive / LONGEST_DRIVE_DB;
    add(FX_DISTORTION_ON, distortionType <= FOLD ? effects::makeSaturation : effects::makeBitcrusher, -1,
        [&](effects::Effect& effect) {
            setInUnits(effect, "mix", value(FX_DISTORTION_MIX));
            if (distortionType <= FOLD) {
                setInUnits(effect, "drive", drive);
                setInUnits(effect, "shape", distortionType);
                return;
            }
            // (drive: 12 bits down to 1, or held 1 to 64 frames; its default 12 dB: the bit-crusher's 8 bits, 4×)
            bool crush = distortionType == BIT_CRUSH;
            setInUnits(effect, "bits", crush ? std::nearbyint(12 - 11 * driveFraction) : 16);
            setInUnits(effect, "downsample", crush ? 1 : std::nearbyint(std::exp2(6 * driveFraction)));
        });
    add(FX_COMPRESSOR_ON, effects::makeMultibandCompressor, -1, [&](effects::Effect& effect) {
        double amount = value(FX_COMPRESSOR_AMOUNT) / 100;  // (OTT-like: all three bands squeezed, made up)
        for (const char* band : {"low", "mid", "high"}) {
            std::string prefix = band;
            setInUnits(effect, (prefix + "_threshold").c_str(), -36 * amount);
            setInUnits(effect, (prefix + "_ratio").c_str(), 1 + 7 * amount);
            setInUnits(effect, (prefix + "_gain").c_str(), 12 * amount);
        }
        setInUnits(effect, "attack", value(FX_COMPRESSOR_ATTACK));
        setInUnits(effect, "release", value(FX_COMPRESSOR_RELEASE));
        setInUnits(effect, "output", value(FX_COMPRESSOR_GAIN));
    });
    add(FX_EQ_ON, effects::makeEq, -1, [&](effects::Effect& effect) {
        setInUnits(effect, "low_gain", value(FX_EQ_LOW_GAIN));
        setInUnits(effect, "mid_freq", value(FX_EQ_MID_FREQ));
        setInUnits(effect, "mid_gain", value(FX_EQ_MID_GAIN));
        setInUnits(effect, "high_gain", value(FX_EQ_HIGH_GAIN));
    });
    add(FX_CHORUS_ON, effects::makeChorus, -1, [&](effects::Effect& effect) {
        setInUnits(effect, "rate", value(FX_CHORUS_RATE));
        setInUnits(effect, "depth", value(FX_CHORUS_DEPTH));
        setInUnits(effect, "voices", value(FX_CHORUS_VOICES));
        setInUnits(effect, "mix", value(FX_CHORUS_MIX));
    });
    // the phaser and the flanger: one built-in effect in its two modes, controls in the same order
    for (int onParam : {FX_PHASER_ON, FX_FLANGER_ON})
        add(onParam, effects::makePhaserFlanger, value(onParam + 4) / 100, [&](effects::Effect& effect) {
            setInUnits(effect, "mode", onParam == FX_FLANGER_ON);
            setInUnits(effect, "lfo_rate", value(onParam + 1));
            setInUnits(effect, "depth", value(onParam + 2));
            setInUnits(effect, "feedback", value(onParam + 3));
        });
    add(FX_DELAY_ON, effects::makeDelay, -1, [&](effects::Effect& effect) {
        int time = (int)value(FX_DELAY_SYNC);
        bool synced = time != DELAY_FREE;
        setInUnits(effect, "sync", synced);
        for (const char* side : {"left", "right"}) {
            setInUnits(effect, side, value(FX_DELAY_TIME));
            if (synced) setInUnits(effect, (std::string(side) + "_beats").c_str(), time);
        }
        setInUnits(effect, "feedback", value(FX_DELAY_FEEDBACK));
        setInUnits(effect, "pingpong", value(FX_DELAY_PINGPONG));
        setInUnits(effect, "mix", value(FX_DELAY_MIX));
    });
    add(FX_REVERB_ON, effects::makeReverb, -1, [&](effects::Effect& effect) {
        setInUnits(effect, "size", value(FX_REVERB_SIZE));
        setInUnits(effect, "damping", value(FX_REVERB_DAMPING));
        setInUnits(effect, "predelay", value(FX_REVERB_PREDELAY));
        setInUnits(effect, "mix", value(FX_REVERB_MIX));
    });
    if (value(FX_FILTER_ON) >= 0.5) {
        Stage stage;
        stage.order = (int)value(FX_FILTER_ORDER);
        stage.filter = std::make_unique<FilterStage>(fxValues, sampleRate);
        stages.push_back(std::move(stage));
    }
    // (added in the default order above, so a stable sort breaks ties by it: default orders change nothing)
    std::stable_sort(stages.begin(), stages.end(), [](const Stage& a, const Stage& b) { return a.order < b.order; });
    dryLeft.assign(BLOCK, 0.0f);
    dryRight.assign(BLOCK, 0.0f);
}

// any effect On
bool Chain::active() const { return !stages.empty(); }

// in place, any frame count (in blocks the effects accept)
void Chain::process(float* left, float* right, int frames) {
    if (stages.empty() || !left || !right) return;
    for (int done = 0; done < frames; done += BLOCK) {
        int count = std::min(BLOCK, frames - done);
        float* rows[2] = {left + done, right + done};
        keepFinite(rows, count);
        for (Stage& stage : stages) {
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
