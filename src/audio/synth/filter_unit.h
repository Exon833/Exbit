// The built-in synth's filter: one channel of one of seven models (Digital, Analog, Ladder, Diode, Comb, Formant,
// Phaser), configured at control rate (every 16 frames) and run sample by sample. Every model is bounded at any
// setting; a non-finite sample resets it to silence. Digital at 12 dB is, bit for bit, the filter the voice had.
#pragma once
#include <vector>

namespace subsynth {

enum FilterModel : int { DIGITAL, ANALOG, LADDER, DIODE, COMB, FORMANT, PHASER, FILTER_MODELS };
// a model's shown name ("Digital"…); out of range gives the first's
const char* filterModelName(int model);
enum FilterResponse : int { RESPONSE_LOWPASS, RESPONSE_HIGHPASS, RESPONSE_BANDPASS, RESPONSE_NOTCH, RESPONSES };

struct FilterSettings {
    int model = DIGITAL, response = RESPONSE_LOWPASS;
    bool steep = false;  // 24 dB/oct instead of 12 (models that have both)
    double cutoffHz = 12000, resonance = 0, drive = 0, morph = 0;  // resonance, drive, morph 0..1
    double sampleRate = 48000;
};

namespace filter_parts {

// a rational tanh, exactly ±1 from ±3 on and monotonic (the Padé-style form shared on musicdsp.org)
inline double fastTanh(double x) {
    x = x < -3 ? -3 : x > 3 ? 3 : x;
    return x * (27 + x * x) / (27 + 9 * x * x);
}

// Simper's trapezoidal state-variable filter (cytomic "SvfLinearTrapOptimised2"): coefficients and one stage's state
struct SvfCoefficients {
    double k = 2, a1 = 0, a2 = 0, a3 = 0;
};
struct SvfStage {
    double ic1 = 0, ic2 = 0;
};
// the coefficients for a cutoff (clamped to 20 Hz..0.45 of the rate) and a damping k (2 = no resonance)
SvfCoefficients svfCoefficients(double cutoffHz, double damping, double sampleRate);
// one sample through a stage; the response's output (LP v2, HP x-k·v1-v2, BP k·v1, notch x-k·v1); saturate bounds
// the band-pass state with tanh (the Analog model)
inline double runSvfStage(SvfStage& stage, const SvfCoefficients& c, double x, int response, bool saturate) {
    double v3 = x - stage.ic2;
    double v1 = c.a1 * stage.ic1 + c.a2 * v3;
    double v2 = stage.ic2 + c.a2 * stage.ic1 + c.a3 * v3;
    stage.ic1 = 2 * v1 - stage.ic1;
    stage.ic2 = 2 * v2 - stage.ic2;
    if (saturate) stage.ic1 = fastTanh(stage.ic1);
    return response == RESPONSE_LOWPASS    ? v2
           : response == RESPONSE_HIGHPASS ? x - c.k * v1 - v2
           : response == RESPONSE_BANDPASS ? c.k * v1
                                           : x - c.k * v1;
}

// Digital (exact SVF) and Analog (the SVF with a saturating band-pass state, driven internally)
struct StateVariableFilter {
    SvfCoefficients first, second;
    SvfStage firstStage, secondStage;
    double comp = 1, inputGain = 1, outputGain = 1;
    int response = RESPONSE_LOWPASS;
    bool steep = false, saturate = false;
    void configure(const FilterSettings& settings);
    double process(double x);
    void reset() { firstStage = secondStage = SvfStage(); }
};

// a four-state linear network ẏ = ω(A·y + e1·u) with feedback u = tanh(x - k·y4): the transistor ladder (Moog) and
// the diode ladder (TB-303), solved without delay (Zavalishin, "The Art of VA Filter Design", ch. 5)
struct FourPoleShape {
    double network[4][4];        // A
    double resonanceFrequency;   // ω (normalized) where the loop turns by 180°: put at the cutoff
    double selfOscillation;      // the k where the loop gain reaches 1 there
};
const FourPoleShape& transistorLadderShape();
const FourPoleShape& diodeLadderShape();
// the output for a response from the ladder's input u and its four stages (in filter_ladder.cpp / filter_diode.cpp)
double transistorLadderOutput(double u, const double stages[4], int response, bool steep, double lowpassGain);
double diodeLadderOutput(double u, const double stages[4], int response, bool steep, double lowpassGain);
struct FourPoleFilter {
    double solved[4][4] = {};  // (I - g·A)⁻¹
    double inputColumn[4] = {};  // g·(I - g·A)⁻¹·e1
    double state[4] = {};
    double feedback = 0, lowpassGain = 1, inputGain = 1, outputGain = 1;
    int response = RESPONSE_LOWPASS;
    bool steep = false, diode = false;
    void configure(const FilterSettings& settings);
    double process(double x);
    void reset() { state[0] = state[1] = state[2] = state[3] = 0; }
};

// a feedback comb (or a feed-forward one for band-pass and notch) with a one-pole tone filter in its loop
struct CombFilter {
    std::vector<float> line;
    int writeIndex = 0, mask = 0, response = RESPONSE_LOWPASS;
    double targetDelay = 2, delay = 2, smoothing = 1, feedback = 0, inputScale = 1, toneGain = 1, toneState = 0;
    bool primed = false;  // the delay jumps to its target on the first configure after a reset
    void reserve(double sampleRate);  // the line long enough for 20 Hz at this rate (allocated only if shorter)
    void configure(const FilterSettings& settings);
    double process(double x);
    void reset();
};

// three parallel band-passes at a vowel's formants
constexpr int FORMANTS = 3;
struct FormantFilter {
    SvfCoefficients bands[FORMANTS];
    SvfStage stages[FORMANTS];
    void configure(const FilterSettings& settings);
    double process(double x);
    void reset() { for (auto& stage : stages) stage = SvfStage(); }
};

// a chain of 2 to 12 first-order allpasses with feedback, mixed with the dry signal
constexpr int PHASER_MAX_STAGES = 12;
struct PhaserFilter {
    double state[PHASER_MAX_STAGES] = {};
    double allpassGain = 0, feedback = 0, inputScale = 1, last = 0, mixSign = 1;
    int stages = 2;
    void configure(const FilterSettings& settings);
    double process(double x);
    void reset() { for (double& s : state) s = 0; last = 0; }
};

}  // namespace filter_parts

class FilterUnit {  // one channel (the voice keeps one per channel)
public:
    // (main thread) every model's buffers allocated for rates up to this one: configure() and process() then never
    // allocate, whatever model is switched to (without it, the comb allocates its line on its first configure)
    void reserve(double maxSampleRate);
    void configure(const FilterSettings& settings);  // called every 16 frames (control rate): cheap
    double process(double input);                    // per sample, in double (the voice converts after its level)
    void reset();

private:
    int model = DIGITAL;
    bool shapeInput = false;  // the shared tanh drive before the models without a nonlinearity of their own
    double driveGain = 1, driveNorm = 1, driveMix = 0;
    filter_parts::StateVariableFilter stateVariable;
    filter_parts::FourPoleFilter fourPole;
    filter_parts::CombFilter comb;
    filter_parts::FormantFilter formant;
    filter_parts::PhaserFilter phaser;
};

}  // namespace subsynth
