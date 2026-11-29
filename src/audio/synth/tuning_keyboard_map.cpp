// A Scala keyboard map (.kbm) read into a tuning.
#include <charconv>
#include <cmath>

#include "audio/synth/tuning.h"
#include "core/util.h"

namespace subsynth {

// seven numbers (map size, first and last key, middle key, reference key and Hz, the repeat's degree), then the
// mapping. shortcut: the first and last key to retune are read but not kept (every key is retuned, as Surge's
// tuning library does); keep them if a map needs keys outside them left in equal temperament
bool readKeyboardMap(const std::string& text, Tuning& out, std::string& error) {
    std::vector<std::string> values;
    for (std::string& line : scalaLines(text))
        if (!line.empty()) values.push_back(line.substr(0, line.find_first_of(" \t")));
    if (values.size() < 7) {
        error = util::format("It has %d of the 7 numbers a keyboard map starts with.", (int)values.size());
        return false;
    }
    int number[7] = {};
    double hz = 0;
    for (int k = 0; k < 7; k++) {
        const std::string& v = values[(size_t)k];
        auto made = k == 5 ? std::from_chars(v.data(), v.data() + v.size(), hz)
                           : std::from_chars(v.data(), v.data() + v.size(), number[k]);
        if (made.ec != std::errc() || made.ptr != v.data() + v.size()) {
            error = "\"" + v + "\" is not a number.";
            return false;
        }
    }
    const int size = number[0], middle = number[3], reference = number[4], octave = number[6];
    if (size < 0 || size > 4096 || middle < 0 || middle > 127 || reference < 0 || reference > 127 || octave < 0) {
        error = "Its map size, middle key, reference key or repeat degree is out of range.";
        return false;
    }
    if (!std::isfinite(hz) || hz <= 0 || hz > 100000) {
        error = "Its reference frequency is not a frequency.";
        return false;
    }
    std::vector<int> mapping;
    for (size_t k = 7; k < values.size() && (int)mapping.size() < size; k++) {
        const std::string& v = values[k];
        int degree = -1;
        if (v != "x" && v != "X") {
            auto made = std::from_chars(v.data(), v.data() + v.size(), degree);
            if (made.ec != std::errc() || made.ptr != v.data() + v.size() || degree < 0) {
                error = "\"" + v + "\" is not a degree of the scale (or x for none).";
                return false;
            }
        }
        mapping.push_back(degree);
    }
    Tuning made = out;
    made.mapSize = size, made.middle = middle, made.referenceKey = reference, made.referenceHz = hz;
    made.octaveDegree = octave, made.mapping = std::move(mapping), made.mapText = text;
    if (std::isnan(tunedPitch(made, reference))) {
        error = util::format("Its reference key (%d) plays no note.", reference);
        return false;
    }
    out = std::move(made);
    util::debugf("synth: a keyboard map of %d keys, key %d at %.3f Hz, the middle key %d\n", size, reference, hz, middle);
    return true;
}

}  // namespace subsynth
