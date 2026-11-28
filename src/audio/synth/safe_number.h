// The modulators' fail-safe for settings: a non-finite number becomes the default, any other is kept in range.
#pragma once
#include <algorithm>
#include <cmath>

namespace subsynth {

// the value within lowest…highest, or the fallback if it is NaN or infinite
inline double finiteInRange(double value, double lowest, double highest, double fallback) {
    return std::isfinite(value) ? std::clamp(value, lowest, highest) : fallback;
}

}  // namespace subsynth
