// A sound's pitch for cutting it into single cycles: YIN (de Cheveigne & Kawahara 2002, "YIN, a fundamental frequency
// estimator for speech and music": difference function, cumulative mean normalised difference, the first dip under a
// threshold, parabolic interpolation), at a few points through the sound, their median taken.
#include <algorithm>
#include <cmath>

#include "audio/synth/custom_wavetable.h"

namespace subsynth {

namespace {
constexpr double YIN_THRESHOLD = 0.15;  // (the paper: 0.1..0.15 "not too critical")
constexpr double LOWEST_PITCH_HZ = 30, HIGHEST_PITCH_HZ = 2000;
constexpr int ANALYSIS_POINTS = 7;

// the period (samples) of `window` analysis samples from `sound` (with `maxLag` more after them), 0 when unclear
double yinPeriod(const float* sound, int window, int minLag, int maxLag) {
    std::vector<double> normalised((size_t)maxLag + 1, 1.0);
    double runningSum = 0;
    for (int lag = 1; lag <= maxLag; lag++) {
        double difference = 0;
        for (int i = 0; i < window; i++) {
            double gap = (double)sound[i] - sound[i + lag];
            difference += gap * gap;
        }
        runningSum += difference;
        normalised[(size_t)lag] = runningSum > 1e-12 ? difference * lag / runningSum : 1.0;
    }
    for (int lag = minLag; lag < maxLag; lag++) {
        if (normalised[(size_t)lag] >= YIN_THRESHOLD) continue;
        while (lag + 1 < maxLag && normalised[(size_t)lag + 1] < normalised[(size_t)lag]) lag++;  // (down to the dip)
        double before = normalised[(size_t)lag - 1], here = normalised[(size_t)lag], after = normalised[(size_t)lag + 1];
        double curvature = before - 2 * here + after;
        double shift = curvature > 1e-12 ? 0.5 * (before - after) / curvature : 0.0;
        return lag + std::clamp(shift, -0.5, 0.5);
    }
    return 0;
}
}  // namespace

// the median period of the analysis points that have a clear pitch; 0 unless at least half of them do
double soundPeriod(const std::vector<float>& mono, int sampleRate) {
    if (sampleRate <= 0) return 0;
    int length = (int)mono.size();
    int minLag = std::max(2, (int)(sampleRate / HIGHEST_PITCH_HZ));
    int maxLag = std::min((int)(sampleRate / LOWEST_PITCH_HZ), length / 3);
    if (maxLag <= minLag + 2) return 0;
    int window = maxLag;  // (an analysis window as long as the longest period searched)
    std::vector<float> clean(mono);
    for (float& value : clean) value = std::isfinite(value) ? value : 0.0f;
    std::vector<double> periods;
    for (int point = 0; point < ANALYSIS_POINTS; point++) {
        int start = (int)((double)(length - window - maxLag - 1) * (point + 0.5) / ANALYSIS_POINTS);
        double period = yinPeriod(clean.data() + start, window, minLag, maxLag);
        if (period > 0) periods.push_back(period);
    }
    if (periods.size() * 2 < (size_t)ANALYSIS_POINTS) return 0;
    std::nth_element(periods.begin(), periods.begin() + periods.size() / 2, periods.end());
    return periods[periods.size() / 2];
}

}  // namespace subsynth
