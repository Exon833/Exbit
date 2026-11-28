// The built-in wavetables, generated in code once (a function-local static: thread-safe) and then only read.
// Every frame keeps its harmonics in sine phase where the shape allows, so neighbouring frames interpolate without
// cancelling, and every frame is peak-normalised to 1 so a position sweep keeps its level.
#include <algorithm>

#include "audio/synth/wavetable.h"

namespace subsynth::wavetable {

namespace {
constexpr double PI = 3.14159265358979323846;
using detail::Corner;
using Frames = std::vector<Spectrum>;

// a pulse of `width` (up to 0.5) centred on phase 0.25, levels -1 and 1, so its fundamental is in sine phase
std::vector<Corner> centredPulse(double width) {
    double rise = 0.25 - width / 2, fall = 0.25 + width / 2;
    return {{0, -1}, {rise, -1}, {rise, 1}, {fall, 1}, {fall, -1}, {1, -1}};
}

// a spectrum of the given straight-line cycle
Spectrum polylineFrame(const std::vector<Corner>& corners) {
    Spectrum frame;
    detail::polylineSpectrum(corners, frame);
    return frame;
}

// a spectrum of a smooth shape given as a function of the phase 0..1
template <typename Shape>
Spectrum sampledFrame(Shape shape) {
    std::vector<double> samples((size_t)CYCLE);
    for (int i = 0; i < CYCLE; i++) samples[(size_t)i] = shape((double)i / CYCLE);
    Spectrum frame;
    detail::sampledSpectrum(samples, frame);
    return frame;
}

// sine, saturated sine, triangle, square, narrow pulse, saw (the saw falling, so its harmonics are in sine phase)
Frames basicShapes() {
    return {sampledFrame([](double phase) { return std::sin(2 * PI * phase); }),
            sampledFrame([](double phase) { return std::tanh(3 * std::sin(2 * PI * phase)); }),
            polylineFrame({{0, 0}, {0.25, 1}, {0.75, -1}, {1, 0}}), polylineFrame(centredPulse(0.5)),
            polylineFrame(centredPulse(0.1)), polylineFrame({{0, 1}, {1, -1}})};
}

// a sine gaining harmonics (at a saw's 1/k levels) until it is a full saw, the count growing exponentially
Frames harmonicSeries() {
    Frames frames(32, Spectrum((size_t)HARMONICS + 1));
    for (int frame = 0; frame < 32; frame++) {
        int harmonicCount = (int)std::lround(std::pow(HARMONICS - 1.0, frame / 31.0));
        for (int k = 1; k <= harmonicCount; k++) frames[(size_t)frame][(size_t)k] = {0.0f, -1.0f / k};
    }
    return frames;
}

// a square narrowing exponentially to a 2% pulse, always centred so the frames line up
Frames pulseWidthSweep() {
    Frames frames;
    for (int frame = 0; frame < 32; frame++)
        frames.push_back(polylineFrame(centredPulse(0.5 * std::pow(0.04, frame / 31.0))));
    return frames;
}

// a rising saw hard-synced at 1x to 8x the cycle (many frames: the high harmonics' phases turn quickly)
Frames sawSyncSweep() {
    Frames frames;
    for (int frame = 0; frame < 64; frame++) {
        double ratio = 1 + 7.0 * frame / 63, period = 1 / ratio;
        std::vector<Corner> corners;
        for (double start = 0; start < 1 - 1e-9; start += period) {
            double end = std::min(1.0, start + period);
            corners.push_back({start, -1});
            corners.push_back({end, -1 + 2 * (end - start) * ratio});
        }
        frames.push_back(polylineFrame(corners));
    }
    return frames;
}

// a buzz (1/k) through three resonances per vowel, for a 110 Hz note
// (formant frequencies: Peterson and Barney 1952, adult male averages)
Frames vowels() {
    const double formants[5][3] = {{730, 1090, 2440}, {530, 1840, 2480}, {270, 2290, 3010},
                                   {570, 840, 2410}, {300, 870, 2240}};  // A E I O U
    const double halfBandwidths[3] = {50, 60, 80}, gains[3] = {1, 0.6, 0.3}, noteHz = 110;
    Frames frames(5, Spectrum((size_t)HARMONICS + 1));
    for (int vowel = 0; vowel < 5; vowel++)
        for (int k = 1; k <= HARMONICS; k++) {
            double envelope = 0;
            for (int formant = 0; formant < 3; formant++) {
                double distance = (k * noteHz - formants[vowel][formant]) / halfBandwidths[formant];
                envelope += gains[formant] / (1 + distance * distance);
            }
            frames[(size_t)vowel][(size_t)k] = {0.0f, (float)(-envelope / k)};
        }
    return frames;
}

// tonewheel registrations on the 8', 4', 2 2/3', 2', 1 3/5', 1 1/3' and 1' drawbars (harmonics 1 2 3 4 5 6 8),
// each drawbar step about 3 dB as on a tonewheel organ
Frames organDrawbars() {
    const int harmonics[7] = {1, 2, 3, 4, 5, 6, 8};
    const int registrations[8][7] = {{8, 0, 0, 0, 0, 0, 0}, {8, 4, 0, 0, 0, 0, 0}, {8, 8, 0, 0, 0, 0, 0},
                                     {8, 8, 8, 0, 0, 0, 0}, {8, 6, 8, 4, 0, 0, 0}, {8, 0, 8, 0, 0, 0, 8},
                                     {8, 8, 8, 8, 4, 4, 4}, {8, 8, 8, 8, 8, 8, 8}};
    Frames frames(8, Spectrum((size_t)HARMONICS + 1));
    for (int frame = 0; frame < 8; frame++)
        for (int bar = 0; bar < 7; bar++) {
            int drawbar = registrations[frame][bar];
            double level = drawbar > 0 ? std::pow(10.0, -3.0 * (8 - drawbar) / 20) : 0.0;
            frames[(size_t)frame][(size_t)harmonics[bar]] = {0.0f, (float)-level};
        }
    return frames;
}

// two-operator phase modulation, carrier 1 and modulator 7 (sidebands 1, 6, 8, 13, 15...), index 0 to 5
// (Chowning 1973: FM sidebands at carrier +- n modulator, here all whole harmonics so the cycle repeats)
Frames fmBell() {
    Frames frames;
    for (int frame = 0; frame < 16; frame++) {
        double index = 5.0 * frame / 15;
        frames.push_back(sampledFrame(
            [index](double phase) { return std::sin(2 * PI * phase + index * std::sin(2 * PI * 7 * phase)); }));
    }
    return frames;
}

// a sine held in 64 down to 2 steps (each step the sine at its middle, so the steps stay in sine phase)
Frames steppedSine() {
    Frames frames;
    for (int frame = 0; frame < 16; frame++) {
        int steps = std::max(2, (int)std::lround(64 * std::pow(2.0 / 64, frame / 15.0)));
        std::vector<Corner> corners;
        for (int step = 0; step < steps; step++) {
            double level = std::sin(2 * PI * (step + 0.5) / steps);
            corners.push_back({(double)step / steps, level});
            corners.push_back({(double)(step + 1) / steps, level});
        }
        frames.push_back(polylineFrame(corners));
    }
    return frames;
}

// every frame scaled so its full-band cycle peaks at 1 (a silent frame stays silent)
void normaliseFrames(Frames& frames) {
    std::vector<float> cycle;
    for (Spectrum& frame : frames) {
        bandLimitedCycle(frame, HARMONICS - 1, cycle);
        float peak = 0;
        for (int i = 0; i < CYCLE; i++) peak = std::max(peak, std::fabs(cycle[(size_t)i]));
        float scale = peak > 1e-9f ? 1.0f / peak : 0.0f;
        for (auto& bin : frame) bin *= scale;
    }
}

// every table's frames, built once on first use and shared read-only by all threads
const std::vector<Frames>& allTables() {
    static const std::vector<Frames> tables = [] {
        std::vector<Frames> built = {basicShapes(), harmonicSeries(), pulseWidthSweep(), sawSyncSweep(),
                                     vowels(),      organDrawbars(),  fmBell(),          steppedSine()};
        for (Frames& frames : built) normaliseFrames(frames);
        return built;
    }();
    return tables;
}

// a table index, unknown ones falling back to the first table
int knownTable(int table) { return table >= 0 && table < TABLES ? table : BASIC_SHAPES; }
}  // namespace

// the table's name, an unknown index giving the first table's
const char* tableName(int table) {
    static const char* const names[TABLES] = {"Basic Shapes", "Harmonic Series", "Pulse Width", "Saw Sync",
                                              "Vowels",       "Organ Drawbars",  "FM Bell",     "Stepped Sine"};
    return names[knownTable(table)];
}

// how many frames the table has
int frameCount(int table) { return (int)allTables()[(size_t)knownTable(table)].size(); }

// the spectrum at `position` 0..1, linearly interpolated between the two neighbouring frames
void tableSpectrum(int table, double position, Spectrum& out) {
    const Frames& frames = allTables()[(size_t)knownTable(table)];
    double clamped = std::isfinite(position) ? std::clamp(position, 0.0, 1.0) : 0.0;
    double framePosition = clamped * (frames.size() - 1);
    size_t lower = std::min((size_t)framePosition, frames.size() - 2);
    float fraction = (float)(framePosition - lower);
    const Spectrum &below = frames[lower], &above = frames[lower + 1];
    out.resize(below.size());
    for (size_t k = 0; k < below.size(); k++) out[k] = below[k] + (above[k] - below[k]) * fraction;
}

}  // namespace subsynth::wavetable
