// The built-in synth's 2x oversampling (oversampling.h).
#include "audio/synth/oversampling.h"

#include "effects/effect.h"

namespace subsynth {

// interleaved stereo at twice the rate, low-passed under the new Nyquist and every other frame kept
std::vector<float> halvedRate(const std::vector<float>& interleavedStereo) {
    const size_t frames = interleavedStereo.size() / 2;
    std::vector<float> left(frames), right(frames);
    for (size_t i = 0; i < frames; i++) left[i] = interleavedStereo[2 * i], right[i] = interleavedStereo[2 * i + 1];
    effects::Filters lowPass;
    lowPass.set(effects::OVERSAMPLING_SOS, 4);
    float* rows[2] = {left.data(), right.data()};
    lowPass.run(rows, rows, (int)frames);
    std::vector<float> out((frames + 1) / 2 * 2);  // (frames 0, 2, 4…: an odd count's last one too)
    for (size_t i = 0; i < (frames + 1) / 2; i++) out[2 * i] = left[2 * i], out[2 * i + 1] = right[2 * i];
    return out;
}

}  // namespace subsynth
