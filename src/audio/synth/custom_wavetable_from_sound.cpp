// A wavetable from a sound: single cycles at its pitch, evenly through it, each resampled to one wavetable cycle
// (cubic), taken to a spectrum, its phases turned so the fundamental starts as a sine (so frames morph without
// phase sweeps: the usual "phase alignment" of wavetable editors), and band-limited to a frame's harmonics.
// A sound with no clear pitch is cut into UNPITCHED_SLICE-sample slices instead, each one frame (Vital's "TTWT").
#include <algorithm>

#include "audio/synth/custom_wavetable.h"
#include "core/util.h"

namespace subsynth {

namespace {
constexpr double PI = 3.14159265358979323846;

// the sound at a fractional position (Catmull-Rom; silence outside it)
double soundAt(const std::vector<float>& sound, double position) {
    long index = (long)std::floor(position);
    double fraction = position - index;
    auto at = [&](long i) { return i >= 0 && i < (long)sound.size() ? (double)sound[(size_t)i] : 0.0; };
    double before = at(index - 1), here = at(index), next = at(index + 1), after = at(index + 2);
    return here + 0.5 * fraction * (next - before + fraction * (2 * before - 5 * here + 4 * next - after +
                                                                fraction * (3 * (here - next) + after - before)));
}

// the spectrum turned in time so its fundamental (or, when that is missing, its strongest harmonic) has the phase
// of a sine: harmonic k shifted by k times the fundamental's turn
void alignPhase(wavetable::Spectrum& spectrum) {
    size_t reference = 1;
    for (size_t k = 2; k < spectrum.size(); k++)
        if (std::abs(spectrum[reference]) < 1e-3f * std::abs(spectrum[k])) reference = k;  // (only if 1 is missing)
    if (std::abs(spectrum[reference]) < 1e-9f) return;
    double turn = (-PI / 2 - std::arg(spectrum[reference])) / reference;
    for (size_t k = 1; k < spectrum.size(); k++) spectrum[k] *= std::complex<float>(std::polar(1.0, turn * k));
}

// the frame peak-normalised to 1 (a silent one stays silent)
void normaliseFrame(std::vector<float>& frame) {
    float peak = 0;
    for (float value : frame) peak = std::max(peak, std::fabs(value));
    if (peak > 1e-9f)
        for (float& value : frame) value /= peak;
}
}  // namespace

// `frameCount` single cycles (or slices) evenly through the sound, phase-aligned and finished
bool customTableFromSound(const std::vector<float>& mono, int sampleRate, int frameCount, CustomTable& out,
                          std::string& error) {
    if (mono.empty()) return error = "the sound is empty", false;
    if (sampleRate <= 0) return error = "the sound has no sample rate", false;
    error.clear();
    std::vector<float> sound(mono);
    for (float& value : sound) value = std::isfinite(value) ? value : 0.0f;
    int frames = std::clamp(frameCount, 1, MAX_CUSTOM_FRAMES);
    double period = soundPeriod(sound, sampleRate);
    bool pitched = period > 0;
    double cycleLength = pitched ? period : UNPITCHED_SLICE;
    double lastStart = std::max(0.0, sound.size() - cycleLength - 2);
    out = CustomTable();
    out.name = pitched ? "From Sound" : "From Sound (slices)";
    std::vector<double> cycle((size_t)wavetable::CYCLE);
    wavetable::Spectrum spectrum;
    for (int f = 0; f < frames; f++) {
        double start = frames > 1 ? lastStart * f / (frames - 1) : lastStart / 2;
        for (int i = 0; i < wavetable::CYCLE; i++) cycle[(size_t)i] = soundAt(sound, start + cycleLength * i / wavetable::CYCLE);
        wavetable::detail::sampledSpectrum(cycle, spectrum);
        if (pitched) alignPhase(spectrum);
        std::vector<float> frame = detail::frameFromSpectrum(spectrum);
        normaliseFrame(frame);
        out.frames.push_back(std::move(frame));
    }
    finishCustomTable(out);
    util::debugf("synth: wavetable from a sound of %zu samples: %s, %d frames\n", sound.size(),
                 pitched ? ("period " + std::to_string(period) + " samples").c_str() : "no clear pitch, slices", frames);
    return true;
}

}  // namespace subsynth
