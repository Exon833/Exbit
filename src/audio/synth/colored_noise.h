// The built-in synth's noise in three colours (Noise ▸ Color): white as it always was (a xorshift32 per voice,
// bit for bit), pink (-3 dB an octave: Paul Kellet's economy filter of white noise, musicdsp.org) and brown
// (-6 dB an octave: white noise leakily integrated).
#pragma once
#include <cstdint>

namespace subsynth {

enum NoiseColor : int { NOISE_WHITE, NOISE_PINK, NOISE_BROWN };

struct ColoredNoise {
    uint32_t state = 1;  // the white noise's xorshift32 (never 0)
    double pinkB0 = 0, pinkB1 = 0, pinkB2 = 0, brown = 0;

    // the next sample (-1…1 or so) of noise in `color`
    inline float next(int color) {
        state ^= state << 13, state ^= state >> 17, state ^= state << 5;
        float white = (float)((double)state * (2.0 / 4294967295.0) - 1.0);
        if (color == NOISE_PINK) {
            pinkB0 = 0.99765 * pinkB0 + white * 0.0990460;
            pinkB1 = 0.96300 * pinkB1 + white * 0.2965164;
            pinkB2 = 0.57000 * pinkB2 + white * 1.0526913;
            return (float)((pinkB0 + pinkB1 + pinkB2 + white * 0.1848) * 0.22);  // (about white's loudness)
        }
        if (color == NOISE_BROWN) {
            brown = (brown + 0.02 * white) / 1.02;
            return (float)(brown * 3.5);
        }
        return white;
    }
};

}  // namespace subsynth
