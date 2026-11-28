// The built-in synth's random numbers: splitmix64, bit for bit what synth_voice.cpp has always used, so every
// voice's drift, start phases and LFO randomness stay the same when they move over to these.
#pragma once
#include <cstdint>

namespace subsynth {

// mixes a 64-bit number into an unrelated-looking one (splitmix64's finalizer, Steele, Lea & Flood 2014)
inline uint64_t mix64(uint64_t value) {
    value ^= value >> 30;
    value *= 0xbf58476d1ce4e5b9ULL;
    value ^= value >> 27;
    value *= 0x94d049bb133111ebULL;
    value ^= value >> 31;
    return value;
}

// a random number in [0, 1), stepping the state on (splitmix64: the golden-ratio increment, then mixed)
inline double unitRandom(uint64_t& state) {
    state = mix64(state + 0x9e3779b97f4a7c15ULL);
    return (double)(state >> 11) * (1.0 / 9007199254740992.0);
}

}  // namespace subsynth
