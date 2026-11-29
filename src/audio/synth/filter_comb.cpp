// Comb: a delay of one period of the cutoff, read between samples with a 4-point Hermite (Catmull-Rom) interpolation
// and fed back through a one-pole tone filter (the Karplus-Strong loop: Jaffe & Smith, "Extensions of the
// Karplus-Strong Plucked-String Algorithm", 1983, incl. tuning the loop by the tone filter's phase delay).
#include <algorithm>
#include <cmath>

#include "audio/synth/filter_unit.h"

namespace subsynth::filter_parts {

namespace {
constexpr double PI = 3.14159265358979323846;
constexpr double LOWEST_HZ = 20;
constexpr double MAX_FEEDBACK = 0.985;
constexpr double DELAY_SMOOTHING_SECONDS = 0.003;  // the delay glides to a new length: no jumps, no clicks
constexpr double MIN_DELAY = 2;  // (the interpolation reads one sample nearer than the delay)
}  // namespace

// the line long enough for 20 Hz at this rate: a power of two, allocated only if the one held is shorter
void CombFilter::reserve(double sampleRate) {
    size_t needed = 4;
    while (needed < (size_t)(sampleRate / LOWEST_HZ) + 8) needed *= 2;
    if (line.size() >= needed) return;
    line.assign(needed, 0.0f);
    mask = (int)needed - 1, writeIndex = 0;
}

// the delay for this cutoff (a period, half of one for negative feedback), its feedback, tone and level
void CombFilter::configure(const FilterSettings& settings) {
    double sampleRate = settings.sampleRate > 0 && std::isfinite(settings.sampleRate) ? settings.sampleRate : 48000;
    reserve(sampleRate);  // (allocates only on the first configure of a unit not reserved, or for a higher rate)
    double cutoff = std::isfinite(settings.cutoffHz) ? settings.cutoffHz : 1000;
    cutoff = std::clamp(cutoff, LOWEST_HZ, 0.45 * sampleRate);
    double resonance = std::clamp(std::isfinite(settings.resonance) ? settings.resonance : 0.0, 0.0, 1.0);
    double morph = std::clamp(std::isfinite(settings.morph) ? settings.morph : 0.0, 0.0, 1.0);
    response = std::clamp(settings.response, 0, RESPONSES - 1);
    bool negative = response == RESPONSE_HIGHPASS;
    // the tone: a trapezoidal one-pole low-pass from 2× the cutoff (dark) to the top of the band (bright)
    double toneHz = std::min(0.45 * sampleRate, cutoff * std::exp2(1 + 9 * morph));
    double g = std::tan(PI * toneHz / sampleRate), pole = (1 - g) / (1 + g);
    toneGain = g / (1 + g);
    // its phase delay at the cutoff, taken off the line so the peaks stay on the cutoff's multiples
    double w = 2 * PI * cutoff / sampleRate;
    double tonePhaseDelay = (w / 2 + std::atan2(pole * std::sin(w), 1 - pole * std::cos(w))) / w;
    double period = sampleRate / cutoff / (negative ? 2 : 1);
    targetDelay = std::clamp(period - tonePhaseDelay, MIN_DELAY, (double)(line.size() - 4));
    smoothing = 1 - std::exp(-1 / (DELAY_SMOOTHING_SECONDS * sampleRate));
    if (!primed) delay = targetDelay, primed = true;
    bool feedforward = response == RESPONSE_BANDPASS || response == RESPONSE_NOTCH;
    feedback = feedforward ? (response == RESPONSE_NOTCH ? -resonance : resonance)
                           : (negative ? -1 : 1) * MAX_FEEDBACK * resonance;
    inputScale = feedforward ? 1 : std::sqrt(1 - std::fabs(feedback));  // (a sine on a peak gains at most 1/√(1-fb))
}

// one sample: the delayed sample, through the tone filter, fed back (or forward) with the input
double CombFilter::process(double x) {
    delay += (targetDelay - delay) * smoothing;
    int whole = (int)delay;
    double fraction = delay - whole;
    auto at = [&](int samplesBack) { return (double)line[(size_t)((writeIndex - samplesBack) & mask)]; };
    double newer = at(whole - 1), here = at(whole), older = at(whole + 1), oldest = at(whole + 2);
    // Catmull-Rom between "here" and "older"
    double c1 = 0.5 * (older - newer), c2 = newer - 2.5 * here + 2 * older - 0.5 * oldest;
    double c3 = 0.5 * (oldest - newer) + 1.5 * (here - older);
    double delayed = ((c3 * fraction + c2) * fraction + c1) * fraction + here;
    double toneStep = (delayed - toneState) * toneGain, toned = toneStep + toneState;
    toneState = toned + toneStep;
    bool feedforward = response == RESPONSE_BANDPASS || response == RESPONSE_NOTCH;
    double written = feedforward ? x : x * inputScale + feedback * toned;
    line[(size_t)writeIndex] = (float)written;
    writeIndex = (writeIndex + 1) & mask;
    return feedforward ? 0.5 * (x + feedback * toned) : written;
}

// silences the line and the tone filter; the next configure sets the delay at once
void CombFilter::reset() {
    std::fill(line.begin(), line.end(), 0.0f);
    toneState = 0, primed = false;
}

}  // namespace subsynth::filter_parts
