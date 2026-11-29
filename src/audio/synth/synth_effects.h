// The built-in synth's effects chain, after its voices: Distortion → Compressor → EQ → Chorus → Phaser →
// Flanger → Delay → Reverb → Filter FX by default, each one of Exbit's own built-in effects (effects/builtin.h,
// the filter: the synth's own FilterUnit) set from a few of the patch's controls (fxInfo). Each effect's Order
// (1..9) moves it in the chain (ties: the order above). Every effect is Off by default, so an old patch sounds
// exactly as before.
// Offline (a render): prepare() makes and sets the effects that are On, process() never allocates.
// Real time (LiveSynth): prepareAll() (main thread) makes and allocates every effect; then, on the audio thread, each
// block's update() switches them On and Off, orders and sets them, process() runs them, clear() silences them —
// none of these allocates, locks or frees. An effect switched Off keeps its memory; one switched On starts silent.
// The same values give the same sound, bit for bit, both ways.
#pragma once
#include <cstdint>
#include <memory>
#include <vector>

#include "audio/synth/param_info.h"

namespace effects {
class Effect;
}

namespace subsynth::fx {

// the chain's controls, in default chain order (keys "fx_<effect>_<control>"; each block: On first, Order last)
enum FxParam : int {
    FX_DISTORTION_ON, FX_DISTORTION_TYPE, FX_DISTORTION_DRIVE, FX_DISTORTION_MIX, FX_DISTORTION_ORDER,
    FX_COMPRESSOR_ON, FX_COMPRESSOR_AMOUNT, FX_COMPRESSOR_ATTACK, FX_COMPRESSOR_RELEASE, FX_COMPRESSOR_GAIN,
    FX_COMPRESSOR_ORDER,
    FX_EQ_ON, FX_EQ_LOW_GAIN, FX_EQ_MID_FREQ, FX_EQ_MID_GAIN, FX_EQ_HIGH_GAIN, FX_EQ_ORDER,
    FX_CHORUS_ON, FX_CHORUS_RATE, FX_CHORUS_DEPTH, FX_CHORUS_VOICES, FX_CHORUS_MIX, FX_CHORUS_ORDER,
    FX_PHASER_ON, FX_PHASER_RATE, FX_PHASER_DEPTH, FX_PHASER_FEEDBACK, FX_PHASER_MIX, FX_PHASER_ORDER,
    FX_FLANGER_ON, FX_FLANGER_RATE, FX_FLANGER_DEPTH, FX_FLANGER_FEEDBACK, FX_FLANGER_MIX, FX_FLANGER_ORDER,
    FX_DELAY_ON, FX_DELAY_SYNC, FX_DELAY_TIME, FX_DELAY_FEEDBACK, FX_DELAY_PINGPONG, FX_DELAY_MIX, FX_DELAY_ORDER,
    FX_REVERB_ON, FX_REVERB_SIZE, FX_REVERB_DAMPING, FX_REVERB_PREDELAY, FX_REVERB_MIX, FX_REVERB_ORDER,
    FX_FILTER_ON, FX_FILTER_MODEL, FX_FILTER_TYPE, FX_FILTER_CUTOFF, FX_FILTER_RESONANCE, FX_FILTER_DRIVE,
    FX_FILTER_MORPH, FX_FILTER_MIX, FX_FILTER_ORDER,
    FX_PARAMS
};

// the distortion's types: the saturation's four curves, then the bit-crusher's two
enum DistortionType : int { SOFT_CLIP, HARD_CLIP, TUBE, FOLD, BIT_CRUSH, DOWNSAMPLE };
// the delay's time choices: the delay effect's eight synced lengths, then Free (its time in ms)
constexpr int DELAY_FREE = 8;

// a control's description (out of range: the first one's)
const ParamInfo& fxInfo(int fxParam);
// a control's value from the values given, clamped to its range (null or not finite: its default)
double fxValue(const double* fxValues, int fxParam);

class Chain {
public:
    Chain();
    ~Chain();
    Chain(Chain&&) noexcept;
    Chain& operator=(Chain&&) noexcept;

    // makes and sets the effects that are On (nothing allocated for those Off); values indexed by FxParam
    void prepare(const double* fxValues, int sampleRate, double beatSeconds);
    // (main thread) every effect made and allocated for this rate, all Off until update(); maxBlock: the host's
    // largest block (any works: the effects are given at most 4096 frames at once, as in prepare)
    void prepareAll(int sampleRate, int maxBlock);
    // (audio thread, before each block) the effects On in these values switched on (from silence) and set, the rest
    // off, all in their Order; no allocation
    void update(const double* fxValues, double beatSeconds);
    // any effect On
    bool active() const;
    // in place, any frame count (in blocks the effects accept)
    void process(float* left, float* right, int frames);
    // (audio thread) what every effect holds cleared: delay lines, reverb tails (all notes off, now)
    void clear();
    // anything may still be coming out: an effect On, and the last sound came in less than fxTailSeconds ago
    // (an estimate: never shorter than the tail, so a caller may stop processing once it is false)
    bool ringing() const;

private:
    struct Stage;
    // `running`: the stages On, in their Order (ties: the default order); no allocation (room for all reserved)
    void orderRunning();
    std::vector<Stage> stages;
    std::vector<Stage*> running;
    std::vector<float> dryLeft, dryRight;  // a block's input, for the effects mixed here (phaser, flanger)
    int sampleRate = 0;
    int64_t framesSinceSound = 0, tailFrames = 0;  // (for ringing(): frames since the input was last not silent)
};

// how long the chain rings after its input stops (delay echoes to -60 dB, reverb decay, a resonant comb filter's
// ring), at most 30 s; 0: all Off
double fxTailSeconds(const double* fxValues, double beatSeconds);

// the chain over an interleaved stereo buffer (one live note): the same length back
std::vector<float> processedStereo(const double* fxValues, int sampleRate, double beatSeconds,
                                   std::vector<float> interleavedStereo);

}  // namespace subsynth::fx
