// The AI's view of the WHOLE built-in synth (plan v2, phase A: docs/research/ai-recreation-plan.md). Every control of
// audio/synth_patch.h's Param is described from the synth's own table (subsynth::info, the effects' fx::fxInfo): its
// section, kind, range and scale, so a control added to the synth is here at once. Some the AI never sets (each with
// its reason: the sample oscillator, live-only and voice-allocation controls). A patch becomes numbers a network reads
// and writes (PatchRepresentation) and back, exactly for every shipped preset.
#pragma once
#include <memory>
#include <vector>

#include "audio/synth_patch.h"

namespace subsynth {
struct LineShape;
}

namespace ai {

enum class ControlKind { Continuous, WholeNumber, Choice, Switch };

// one synth control as the AI sees it
struct PatchControl {
    int parameter;                 // subsynth::Param
    const char* key;               // as in preset files
    const char* name;              // as the synth window shows it
    const char* section;           // "Osc 1", "Filter 2", "Env 3", "LFO 8", "Macro 1", "Voice", "Reverb"…
    ControlKind kind;
    int choiceCount;               // Choice and Switch: how many (0 for the others)
    double lowest, highest;
    bool logarithmic;              // its 0…1 value is along the logarithm of its range (the synth's own scale)
    bool modulatable;              // a routing may move it
    const char* exclusionReason;   // null: the AI sets it; otherwise why it never does (the control stays at Init's)
    bool included() const { return exclusionReason == nullptr; }
};

// every control, one per Param, in the enum's order
const std::vector<PatchControl>& patchControls();
// the included controls carried as 0…1 numbers (Continuous, WholeNumber) and as indices (Choice, Switch), enum order
const std::vector<int>& continuousParameters();
const std::vector<int>& choiceParameters();
// what a routing may connect: the included modulatable controls, and the sources a rendered note has (not the live
// ones: mod wheel, pitch bend, aftertouch, MPE timbre)
const std::vector<int>& modulationTargetParameters();
const std::vector<int>& modulationSources();

constexpr int MOD_SLOTS = 16;

// one routing: indices into modulationSources() and modulationTargetParameters(); sourceIndex -1: an empty slot
struct ModSlot {
    int sourceIndex = -1, targetIndex = -1;
    float depth = 0;      // -1…1 of the target's range (0: no routing)
    float curve = 0;      // -10…10
    bool flipped = false;
    bool empty() const { return sourceIndex < 0; }
};

// a patch as a network sees it
struct PatchRepresentation {
    std::vector<float> continuousValues;  // continuousParameters()' values, each 0…1
    std::vector<int> choiceIndices;       // choiceParameters()' values, each 0…choiceCount-1
    ModSlot modSlots[MOD_SLOTS];
    // each oscillator's own wavetable (subsynth::CustomTable): its frames, empty: none
    std::vector<std::vector<float>> customTableFrames[subsynth::OSCILLATORS];
    // each LFO's drawn shape, carried as it is (the AI doesn't draw these: a shipped preset's own), null: none
    std::shared_ptr<const subsynth::LineShape> drawnLfoShapes[subsynth::LFOS];
    // the excluded controls' values (enum order), carried as they are so a patch comes back exactly (a preset's mono
    // and glide); never set by the AI. Empty: Init's
    std::vector<double> excludedControlValues;
};

// the patch as numbers (routings past MOD_SLOTS, bypassed ones and those of live-only sources left out: logged)
PatchRepresentation representationOf(const subsynth::Patch& patch);
// the patch the numbers stand for: values clamped to their ranges, excluded controls as carried, empty and duplicate
// routings (the same source and target) left out, as a preset file would load them
subsynth::Patch patchFrom(const PatchRepresentation& representation);

}  // namespace ai
