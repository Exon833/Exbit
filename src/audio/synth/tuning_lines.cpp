// A Scala file's lines without its comments.
#include "audio/synth/tuning.h"
#include "core/util.h"

namespace subsynth {

// every line not starting with '!', trimmed (Windows line ends too), in order
std::vector<std::string> scalaLines(const std::string& text) {
    std::vector<std::string> lines;
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        if (line.empty() || line[0] != '!') lines.push_back(util::trim(line));
        at = end + 1;
    }
    return lines;
}

}  // namespace subsynth
