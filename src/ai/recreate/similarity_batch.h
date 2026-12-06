// Many candidates scored against one target at once (the recreation's search scores a whole CMA-ES population per
// step): on a GPU the spectrograms are one batch each resolution — the sounds cut into frames (im2col), times a
// Hann-windowed DFT matrix (matmul: real and imaginary parts), magnitudes (elementwise) — read back and measured as
// similarity.cpp does; with no GPU, each candidate's compareSounds on the CPU's cores.
#pragma once
#include <vector>

#include "ai/recreate/similarity.h"
#include "ai/vulkan/vulkan_runtime.h"

namespace ai {

// each candidate's distance parts to the target (all padded to the longest of them); device null: the CPU
std::vector<SimilarityParts> compareMany(const std::vector<float>& target, const std::vector<std::vector<float>>& candidates,
                                         int sampleRate, gpu::Device* device);

}  // namespace ai
