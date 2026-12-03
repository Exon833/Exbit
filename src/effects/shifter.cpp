// Shifter: every frequency in the sound moved by the same number of hertz (a frequency shifter: not
// a pitch shift, so harmonics stop being harmonic — bells, metallic chords, slow phasing near 0 Hz),
// or the sound ring modulated by a sine (the sum and the difference of each of its frequencies).
//
// How (frequency shift, single sideband): the sound goes through Olli Niemitalo's pair of allpass
// chains, whose outputs stay 90° apart over nearly the whole audio range (an IIR Hilbert
// transformer: the "in-phase" and "quadrature" halves of the analytic signal), and those are
// multiplied by a cosine and a sine of the shift and added: only the shifted sideband is left
// (the other one cancels: about 50 dB down at 1 kHz). A negative shift moves the sound down. Ring
// mode multiplies the sound by a cosine of the frequency instead: both sidebands, no original.
//
// Spread moves the left side by Frequency − Spread/2 and the right by Frequency + Spread/2 (a
// stereo image from a mono sound). Drive pushes the sound coming in into a tanh curve (0 dB:
// untouched; outside the feedback loop, so the loop's gain stays below 1). Feedback sends the shifted sound back into the input through a short delay, so
// each pass is shifted again (the rising or falling "barber pole" spiral). Mix blends it with the dry
// sound. Should the sound ever become not-a-number, what it holds is cleared (a silent block, no
// endless noise). It adds no latency.
#include <algorithm>
#include <cstdio>

#include "effects/builtin.h"

namespace effects {
namespace {

// Olli Niemitalo's 90° phase-difference allpass pair (yehar.com/blog/?p=368): each path four sections
// out(t) = a²·(in(t) + out(t−2)) − in(t−2); the first path is delayed by one more frame. The two
// outputs stay 90° (±0.7°) apart from 0.0012 to 0.4988 of the sample rate.
constexpr double PATH_COEFFICIENTS[2][4] = {{0.6923878, 0.9360654322959, 0.9882295226860, 0.9987488452737},
                                            {0.4021921162426, 0.8561710882420, 0.9722909545651, 0.9952884791278}};
constexpr double LONGEST_DELAY_MS = 500.0;  // the feedback's delay at most

// one channel's allpass pair: what each section heard and gave the last two frames
struct HilbertPair {
    double heard[2][4][2] = {}, gave[2][4][2] = {};
    double delayedInPhase = 0;

    // a frame of sound in; its in-phase and quadrature (90° ahead) halves out
    void run(double input, double& inPhase, double& quadrature) {
        double pathOutput[2];
        for (int path = 0; path < 2; path++) {
            double signal = input;
            for (int section = 0; section < 4; section++) {
                double squared = PATH_COEFFICIENTS[path][section] * PATH_COEFFICIENTS[path][section];
                double result = squared * (signal + gave[path][section][1]) - heard[path][section][1];
                heard[path][section][1] = heard[path][section][0];
                heard[path][section][0] = signal;
                gave[path][section][1] = gave[path][section][0];
                gave[path][section][0] = result;
                signal = result;
            }
            pathOutput[path] = signal;
        }
        inPhase = delayedInPhase;
        delayedInPhase = pathOutput[0];
        quadrature = pathOutput[1];
    }
};

class Shifter : public Effect {
public:
    Shifter()
        : Effect("shifter", "Shifter",
                 {choice("mode", "Mode", {"Frequency", "Ring"}),
                  param("freq", "Frequency", -2000, 2000, 100, "Hz", Scale::Linear, 1),
                  param("spread", "Spread", -500, 500, 0, "Hz", Scale::Linear, 1),
                  param("drive", "Drive", 0, 24, 0, "dB", Scale::Linear, 1),
                  param("feedback", "Feedback", 0, 90, 0, "%"),
                  param("delay", "Delay", 1, 500, 10, "ms", Scale::Log),
                  param("mix", "Mix", 0, 100, 100, "%")}) {}
    int mode = key("mode"), frequency = key("freq"), spread = key("spread"), drive = key("drive"),
        feedback = key("feedback"), delay = key("delay"), mix = key("mix");
    HilbertPair hilbert[2];
    double oscillatorTurns[2] = {0, 0};  // each side's carrier phase, in turns (0…1)
    std::vector<float> feedbackRing[2];  // the shifted sound, for the feedback
    size_t ringWrite = 0;

    // the feedback's ring sized for the longest delay
    void allocate(double rate, int) override {
        for (auto& ring : feedbackRing) ring.assign((size_t)(LONGEST_DELAY_MS * 0.001 * rate) + 2, 0.0f);
    }
    // the filters, carriers and feedback cleared
    void start() override {
        hilbert[0] = hilbert[1] = HilbertPair();
        oscillatorTurns[0] = oscillatorTurns[1] = 0;
        for (auto& ring : feedbackRing) std::fill(ring.begin(), ring.end(), 0.0f);
        ringWrite = 0;
    }
    // x → y: each frame (with the feedback) driven, shifted or ring modulated, then mixed with the dry sound
    void block(const float* const* x, const float* const*, float* const* y, int n) override {
        bool ringMode = v(mode) >= 0.5, driven = v(drive) > 0;
        double driveGain = dbToGain(v(drive)), feedbackAmount = v(feedback) / 100, wetShare = v(mix) / 100;
        double turnsPerFrame[2] = {(v(frequency) - 0.5 * v(spread)) / sr, (v(frequency) + 0.5 * v(spread)) / sr};
        size_t ringSize = feedbackRing[0].size();
        size_t delayFrames = std::min(ringSize - 1, std::max<size_t>(1, (size_t)roundEven(v(delay) * 0.001 * sr)));
        for (int j = 0; j < n; j++) {
            size_t readAt = (ringWrite + ringSize - delayFrames) % ringSize;
            for (int c = 0; c < 2; c++) {
                double input = (driven ? std::tanh(x[c][j] * driveGain) : x[c][j]) + feedbackAmount * feedbackRing[c][readAt];
                double angle = 2 * PI * oscillatorTurns[c], wet;
                if (ringMode) {
                    wet = input * std::cos(angle);
                } else {
                    double inPhase, quadrature;
                    hilbert[c].run(input, inPhase, quadrature);
                    wet = inPhase * std::cos(angle) + quadrature * std::sin(angle);  // (the upper sideband)
                }
                feedbackRing[c][ringWrite] = (float)wet;
                oscillatorTurns[c] += turnsPerFrame[c];
                oscillatorTurns[c] -= std::floor(oscillatorTurns[c]);
                y[c][j] = (float)(x[c][j] * (1 - wetShare) + wet * wetShare);
            }
            ringWrite = (ringWrite + 1) % ringSize;
        }
        // fail-safe: a not-a-number (a broken input) would ring in the filters and feedback for ever
        if (n > 0 && (!std::isfinite(y[0][n - 1]) || !std::isfinite(y[1][n - 1]))) {
            fprintf(stderr, "Shifter: not a number in its sound, cleared\n");
            start();
            for (int c = 0; c < 2; c++) std::fill(y[c], y[c] + n, 0.0f);
        }
    }
};

}  // namespace

std::unique_ptr<Effect> makeShifter() { return std::make_unique<Shifter>(); }

}  // namespace effects
