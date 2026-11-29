// Playing a sample source: the mipmap whose rate keeps the pitch under Nyquist (as mipmapped samplers and texture
// mipmapping pick a level by log2 of the step), read with Catmull-Rom cubic interpolation, looping, bouncing or
// stopping at the end. Real-time safe: no allocation, no locks.
#include <algorithm>
#include <cmath>

#include "audio/synth/sample_oscillator.h"

namespace subsynth {

namespace {
constexpr double FASTEST_RATE = 1e6;   // (source frames per output frame: anything faster is clamped)
constexpr double PASSBAND_EDGE = 0.85;  // (a mipmap is clean up to about 0.41 of its rate: 0.82 of its Nyquist)

// the sample at index i of a level of `length` samples: wrapped (loop), mirrored (bounce) or silence outside
inline float levelSample(const float* level, long length, long i, bool loop, bool bounce) {
    if (i >= 0 && i < length) return level[i];
    if (loop) return level[((i % length) + length) % length];
    if (bounce && length > 1) {
        long period = 2 * (length - 1), folded = ((i % period) + period) % period;
        return level[folded < length ? folded : period - folded];
    }
    return 0.0f;
}

// a level read at a fractional index (Catmull-Rom, as wavetable::readCycle)
inline float levelAt(const std::vector<float>& level, double index, bool loop, bool bounce) {
    long whole = (long)std::floor(index), length = (long)level.size();
    float t = (float)(index - whole);
    float before = levelSample(level.data(), length, whole - 1, loop, bounce);
    float here = levelSample(level.data(), length, whole, loop, bounce);
    float next = levelSample(level.data(), length, whole + 1, loop, bounce);
    float after = levelSample(level.data(), length, whole + 2, loop, bounce);
    return here + 0.5f * t * (next - before + t * (2 * before - 5 * here + 4 * next - after +
                                                     t * (3 * (here - next) + after - before)));
}
}  // namespace

// playing from `startFrame`, forwards (a broken start: from the beginning)
void SamplePlayer::start(double startFrame) {
    position = std::isfinite(startFrame) ? std::max(0.0, startFrame) : 0.0;
    direction = 1;
}

// n frames added into l and r: per frame, read at the position (in the chosen mipmap's frames), then step and wrap
void SamplePlayer::render(const SampleSource& source, double rate, bool loop, bool bounce, float gainL, float gainR,
                          float* l, float* r, int n, double loopStart, double loopEnd) {
    if (source.left.empty() || source.left[0].empty() || n <= 0) return;
    double step = std::isfinite(rate) ? std::min(std::fabs(rate), FASTEST_RATE) : 0.0;
    int level = step * PASSBAND_EDGE > 1 ? (int)std::ceil(std::log2(step * PASSBAND_EDGE)) : 0;
    level = std::min(level, (int)source.left.size() - 1);
    const std::vector<float>& left = source.left[(size_t)level];
    const std::vector<float>& right = source.right.empty() ? left : source.right[(size_t)std::min(level, (int)source.right.size() - 1)];
    double scale = std::ldexp(1.0, -level);  // (source frames to the level's)
    double length = (double)source.left[0].size();
    // the loop's region (fractions of the sound; the whole of it by default): looped or bounced within it
    double from = std::clamp(std::isfinite(loopStart) ? loopStart : 0.0, 0.0, 1.0) * length;
    double to = std::clamp(std::isfinite(loopEnd) ? loopEnd : 1.0, 0.0, 1.0) * length;
    if (to - from < 2) from = 0, to = length;  // (a region too short to loop: the whole sound)
    const bool whole = from == 0 && to == length;
    double lastFrame = whole ? length - 1 : to - from;
    if (!std::isfinite(position)) start(0);
    for (int i = 0; i < n; i++) {
        if (!loop && !bounce && (position >= length || position < 0)) return;  // (past the end: silent)
        double index = position * scale;
        l[i] += gainL * levelAt(left, index, loop, bounce);
        r[i] += gainR * levelAt(right, index, loop, bounce);
        position += step * direction;
        if (loop && whole && (position >= length || position < 0)) {
            position = std::fmod(position, length);
            if (position < 0) position += length;
        } else if (loop && position >= to) {  // (a region: back to its start once past its end)
            position = from + std::fmod(position - from, to - from);
        } else if (bounce && (whole ? position > lastFrame || position < 0 : position > to || (direction < 0 && position < from))) {
            if (lastFrame <= 0) { position = from; continue; }
            // unfolded onto a forwards-then-backwards period of 2 * lastFrame (backwards: its second half)
            double offset = whole ? 0.0 : from, local = position - offset;
            double unfolded = direction > 0 ? local : 2 * lastFrame - local;
            double folded = std::fmod(unfolded, 2 * lastFrame);
            if (folded < 0) folded += 2 * lastFrame;
            direction = folded <= lastFrame ? 1 : -1;
            position = offset + (folded <= lastFrame ? folded : 2 * lastFrame - folded);
        }
    }
}

}  // namespace subsynth
