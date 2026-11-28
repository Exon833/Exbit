// The built-in synth's unison voices stacked into intervals (unison_stack.h).
#include "audio/synth/unison_stack.h"

#include <cmath>
#include <vector>

namespace subsynth {

// how many semitones `voice` of a unison stacked in `style` is raised (0 Unison: none)
double unisonStackSemitones(int style, int voice, int voices) {
    static const std::vector<std::vector<double>> notes = {
        {0},                                  // Unison
        {0, 12},                              // Octave
        {0, 12, 24},                          // 2 octaves
        {0, 7},                               // Fifth
        {0, 7, 12},                           // Power chord
        {0, 4, 7},                            // Major
        {0, 3, 7},                            // Minor
        {0, 12, 19.02, 24, 27.86, 31.02, 33.69, 36},  // Harmonics 1…8 (12·log2 n)
        {0, 19.02, 27.86, 33.69, 38.04, 41.51, 44.4, 46.88},  // Odd harmonics 1, 3, 5…15
    };
    if (voices <= 1 || voice < 0) return 0;
    if (style == (int)notes.size()) return std::abs(2 * voice - (voices - 1)) <= 1 ? -12 : 0;  // Center drop
    if (style <= 0 || style > (int)notes.size()) return 0;
    const std::vector<double>& stack = notes[(size_t)style];
    return stack[(size_t)voice % stack.size()];
}

}  // namespace subsynth
