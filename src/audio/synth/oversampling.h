// The built-in synth's 2x oversampling (Voice ▸ Quality): its voices rendered at twice the rate, then brought down
// here — the effects' own elliptic low-pass (effects::OVERSAMPLING_SOS, under 0.45 of the doubled rate) and every
// other frame kept. Aliasing from warps, FM and drive folds back far less.
#pragma once
#include <vector>

namespace subsynth {

// interleaved stereo at twice the rate as interleaved stereo at the rate (half as many frames)
std::vector<float> halvedRate(const std::vector<float>& interleavedStereo);

}  // namespace subsynth
