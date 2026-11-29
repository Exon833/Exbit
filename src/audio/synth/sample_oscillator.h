// The built-in synth's sample oscillator (an idea from Vital's sample source, written from scratch): a clip's audio
// played at any rate with cubic interpolation, from octave-downsampled copies (mipmaps, each halved through a
// half-band low-pass) when played fast, so high notes don't alias. Built off the audio thread; shared read-only.
#pragma once
#include <memory>
#include <vector>

#include "model/model.h"

namespace subsynth {

struct SampleSource {
    ClipPtr clip;    // whose audio this is (saved with the project as the sampler's is)
    int sampleRate;  // of the clip's audio
    // [0]: the audio itself, [1]: half as many frames, low-passed below its Nyquist, [2]: a quarter...
    std::vector<std::vector<float>> left, right;  // right empty: a mono sound (left plays into both sides)
};
using SampleSourcePtr = std::shared_ptr<const SampleSource>;

// the clip's audio (its source) with its mipmaps; null if the clip has no audio
SampleSourcePtr makeSampleSource(const ClipPtr& clip);

struct SamplePlayer {
    // playing from `startFrame` frames into the source, forwards
    void start(double startFrame);
    // n frames added into l and r at the gains, at `rate` source frames per output frame (the pitch) from the
    // mipmap that keeps it under Nyquist; loop: wraps at the end; bounce: back and forth; neither: silent past the end
    // (loopStart / loopEnd: the region looped or bounced, fractions of the sound: the whole by default)
    void render(const SampleSource& source, double rate, bool loop, bool bounce, float gainL, float gainR, float* l,
                float* r, int n,
                double loopStart = 0, double loopEnd = 1);
    double position = 0;  // frames into the source
    int direction = 1;    // 1 forwards, -1 backwards (bounce)
};

}  // namespace subsynth
