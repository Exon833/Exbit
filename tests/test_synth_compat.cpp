// The built-in synth's old sounds kept: every shipped preset (and Init, and a patch with every old control and
// routing at work) renders bit for bit as it did before the synth grew (3 oscillators, wavetables, 2 filters, more
// modulators, effects). The expected checksums were taken from the synth as it was (2026-11-28). EXBIT_PRINT_HASHES=1
// prints the table instead of checking it (to take it again after a change meant to alter the sound).
#include <cstdio>
#include <cstdlib>
#include <map>

#include "audio/md5.h"
#include "audio/synth_patch.h"
#include "check.h"
#include "core/util.h"

using namespace subsynth;

namespace {
constexpr int SR = 44100;

// a note from start to end (seconds) at pitch, with velocity, pan and a slide
Note noteOf(double start, double end, double pitch, double velocity, double pan = 0, bool slide = false) {
    Note n;
    n.start = start, n.end = end, n.pitch = pitch, n.velocity = velocity, n.pan = pan, n.slide = slide;
    return n;
}

// a phrase that reaches every old voice path: a chord, overlapping notes, a slide, quiet and loud, panned
std::vector<Note> phrase() {
    return {noteOf(0.0, 0.6, 48, 100),       noteOf(0.0, 0.6, 52, 80, -0.5), noteOf(0.0, 0.6, 55, 60, 0.5),
            noteOf(0.7, 1.1, 60, 127),       noteOf(1.0, 1.4, 67, 90, 0, true), noteOf(1.5, 1.6, 72, 40),
            noteOf(1.55, 1.9, 36, 110, 0.3)};
}

// the md5 of a rendering's float bytes
std::string checksumOf(const Patch& patch) {
    AudioPtr audio = render(patch, phrase(), SR, 2.0, 0.5);
    Md5 md5;
    md5.update(audio->samples.data(), audio->samples.size() * sizeof(float));
    return md5.hex();
}

// a patch with every old control off its default and every old source routed (the old voice paths at once)
Patch everyOldControl() {
    Patch p;
    p.name = "Every old control";
    p.v[O1_WAVE] = PULSE, p.v[O1_WIDTH] = 0.3, p.v[O2_WAVE] = TRIANGLE, p.v[O2_LEVEL] = 0.7, p.v[O2_OCT] = -1;
    p.v[O2_SEMI] = 7, p.v[O2_FINE] = -12, p.v[NOISE] = 0.2, p.v[UNISON] = 5, p.v[SPREAD] = 30, p.v[F_TYPE] = BANDPASS;
    p.v[CUTOFF] = 2500, p.v[RESO] = 0.6, p.v[DRIVE] = 0.5, p.v[KEYTRACK] = 0.5, p.v[F_ENV] = 0.4, p.v[E1_A] = 0.02;
    p.v[E1_R] = 0.3, p.v[E2_D] = 0.2, p.v[LFO_SHAPE] = 4, p.v[LFO_RATE] = 5, p.v[LFO_RETRIG] = 0, p.v[GLIDE] = 0.05;
    p.v[DRIFT] = 0.5, p.v[OUTPUT] = -3;
    p.setMod(LFO, CUTOFF, 0.3), p.setMod(ENV2, O1_WIDTH, -0.4), p.setMod(ENV1, NOISE, 0.5), p.setMod(LFO, LFO_RATE, 0.2);
    p.setMod(ENV2, O2_SEMI, 0.1), p.setMod(LFO, SPREAD, 0.5);
    return p;
}
}  // namespace

int main() {
    std::map<std::string, std::string> expected = {
#include "test_synth_compat_hashes.inc"
    };
    setShippedFolder(util::absolutePath("data/presets/synth"));  // (the program's data, from the source tree)
    std::vector<std::pair<std::string, Patch>> patches = {{"Init", Patch()}, {"Every old control", everyOldControl()}};
    Patch mono = everyOldControl();
    mono.v[MONO] = 1;
    patches.push_back({"Every old control, mono", mono});
    for (const Preset& preset : presets()) {
        Patch p;
        std::string error;
        CHECK(load(preset.path, p, error));
        if (!preset.user) patches.push_back({preset.category + "/" + preset.name, p});
    }
    const bool printing = std::getenv("EXBIT_PRINT_HASHES") != nullptr;
    int same = 0;
    for (auto& [name, patch] : patches) {
        std::string sum = checksumOf(patch);
        if (printing) {
            printf("{\"%s\", \"%s\"},\n", name.c_str(), sum.c_str());
            continue;
        }
#ifndef EXBIT_WINDOWS  // (another C library's sin and tanh: the same sound, other last bits)
        if (!expected.count(name)) continue;  // (a preset newer than the checksums: nothing to keep)
        if (expected[name] != sum) {
            printf("%s sounds different now (%s, was %s)\n", name.c_str(), sum.c_str(), expected[name].c_str());
            CHECK(false);
        } else {
            same++;
        }
#endif
    }
    printf("test_synth_compat: %d of %zu old sounds bit for bit as before\n", same, expected.size());
#ifndef EXBIT_WINDOWS
    if (!printing) CHECK(same == (int)expected.size());  // (every old sound still there: none renamed or lost)
#endif
    TEST_MAIN_END();
}
