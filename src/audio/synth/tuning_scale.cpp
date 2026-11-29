// A Scala scale (.scl) read into a tuning.
#include <charconv>
#include <cmath>
#include <cstdint>

#include "audio/synth/tuning.h"
#include "core/util.h"

namespace subsynth {
namespace {

// one pitch line's value in cents (cents when it has a period, else a ratio); false: not a pitch
bool pitchCents(const std::string& line, double& cents) {
    std::string word = line.substr(0, line.find_first_of(" \t"));
    const char *begin = word.data(), *end = word.data() + word.size();
    if (word.find('.') != std::string::npos) {
        if (word.back() == '.') word += '0', begin = word.data(), end = word.data() + word.size();  // ("408.")
        auto made = std::from_chars(begin, end, cents);
        return made.ec == std::errc() && made.ptr == end && std::isfinite(cents);
    }
    int64_t over = 0, under = 1;
    auto top = std::from_chars(begin, end, over);
    if (top.ec != std::errc() || over <= 0) return false;  // (a negative or zero ratio: meaningless)
    if (top.ptr != end) {
        if (*top.ptr != '/') return false;
        auto bottom = std::from_chars(top.ptr + 1, end, under);
        if (bottom.ec != std::errc() || bottom.ptr != end || under <= 0) return false;
    }
    cents = 1200 * std::log2((double)over / (double)under);
    return true;
}

}  // namespace

// the description, the count, then that many pitches; the last one (the period) must be above 1/1
bool readScale(const std::string& text, Tuning& out, std::string& error) {
    std::vector<std::string> lines = scalaLines(text);
    std::vector<std::string> values;  // (after the description: the lines with something on them)
    for (size_t i = 1; i < lines.size(); i++)
        if (!lines[i].empty()) values.push_back(lines[i]);
    if (lines.empty() || values.empty()) {
        error = "It has no number of pitches: not a Scala scale.";
        return false;
    }
    int count = 0;
    const std::string& first = values[0];
    auto made = std::from_chars(first.data(), first.data() + first.size(), count);
    if (made.ec != std::errc() || count < 1 || count > 4096) {
        error = "\"" + first + "\" is not a number of pitches (1 to 4096).";
        return false;
    }
    if ((int)values.size() - 1 < count) {
        error = util::format("It names %d pitches but has %d.", count, (int)values.size() - 1);
        return false;
    }
    std::vector<double> cents((size_t)count);
    for (int k = 0; k < count; k++)
        if (!pitchCents(values[(size_t)k + 1], cents[(size_t)k])) {
            error = "\"" + values[(size_t)k + 1] + "\" is not a pitch (cents such as 408.0, or a ratio such as 5/4).";
            return false;
        }
    if (cents.back() <= 0) {
        error = "Its last pitch (where the scale repeats) is not above 1/1.";
        return false;
    }
    out.description = lines[0], out.scaleText = text, out.cents = std::move(cents);
    util::debugf("synth: a scale of %d pitches, its period %.3f cents: %s\n", count, out.cents.back(), lines[0].c_str());
    return true;
}

}  // namespace subsynth
