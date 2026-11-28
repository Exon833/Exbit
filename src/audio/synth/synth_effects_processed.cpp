// The synth effects chain (synth_effects.h) over an interleaved stereo buffer: one live note's sound.
#include "audio/synth/synth_effects.h"

namespace subsynth::fx {

// the chain over an interleaved stereo buffer (one live note): the same length back
std::vector<float> processedStereo(const double* fxValues, int sampleRate, double beatSeconds,
                                   std::vector<float> interleavedStereo) {
    Chain chain;
    chain.prepare(fxValues, sampleRate, beatSeconds);
    if (!chain.active()) return interleavedStereo;
    size_t frames = interleavedStereo.size() / 2;
    std::vector<float> left(frames), right(frames);
    for (size_t frame = 0; frame < frames; frame++) {
        left[frame] = interleavedStereo[2 * frame];
        right[frame] = interleavedStereo[2 * frame + 1];
    }
    chain.process(left.data(), right.data(), (int)frames);
    for (size_t frame = 0; frame < frames; frame++) {
        interleavedStereo[2 * frame] = left[frame];
        interleavedStereo[2 * frame + 1] = right[frame];
    }
    return interleavedStereo;
}

}  // namespace subsynth::fx
