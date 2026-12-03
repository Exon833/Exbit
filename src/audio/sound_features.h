// Similar sounds (Live 12's "Show similar files"), without a trained model: each sound's first SECONDS described
// by a few numbers, and the sounds nearest in those numbers are the most alike. The numbers (the MFCC baseline of
// drum-sample retrieval, Mehrabi et al. ICASSP 2018, with the spectral centroid of Pampalk, Herrera and Goto 2008
// and a loudness envelope, since how a sound moves in time matters as much as its colour):
//   - its timbre: 12 mel-frequency cepstral coefficients (26 mel bands, c1…c12) of 1024-point frames every 512,
//     their mean and their spread (standard deviation) over the frames that sound (within 60 dB of the loudest);
//   - its brightness: the spectral centroid (log2 Hz) of those frames, its mean and spread;
//   - its shape in time: the loudness (dB below its peak) of each eighth of the SECONDS (silence after its end).
// nearest() puts every number on the same footing (each less its mean and over its spread across the sounds
// compared) and ranks by the distance between them. Any thread; files' numbers are kept (by path and size).
#pragma once
#include <cstddef>
#include <string>
#include <vector>

#include "audio/dsp.h"

namespace sound_features {

constexpr double SECONDS = 2.0;           // of the start described (as Live does)
constexpr long long MAX_FILE_BYTES = 64ll << 20;  // bigger files are skipped (songs, not samples)

std::vector<float> of(const AudioBuffer& audio, int sr);  // empty: no sound in it
std::vector<float> ofFile(const std::string& path);      // (kept; unreadable, too big or silent: empty)
// the indices of `all` (empty ones left out) by their distance from `target`, nearest first, at most `count`
std::vector<size_t> nearest(const std::vector<float>& target, const std::vector<std::vector<float>>& all, size_t count);

}  // namespace sound_features
