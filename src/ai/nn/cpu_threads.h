// The AI's work on the CPU spread over the processor's cores (the tensor operations without a GPU, the training
// data's renders, the recreation's trial renders): one workers::Pool of its own, not real-time (playback comes first).
#pragma once
#include <cstddef>
#include <functional>

namespace nn {

// body(begin, end) over 0…count in chunks (each at least `smallest`) on every core; on this thread alone when small,
// when already inside a pool's job, or while another thread has the pool
void parallelFor(size_t count, const std::function<void(size_t, size_t)>& body, size_t smallest = 4096);

}  // namespace nn
