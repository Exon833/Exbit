// The AI's CPU threads (cpu_threads.h).
#include "ai/nn/cpu_threads.h"

#include <algorithm>
#include <mutex>

#include "audio/workers.h"

namespace nn {

// the range in chunks, one run of the AI's pool at a time (cpu_threads.h)
void parallelFor(size_t count, const std::function<void(size_t, size_t)>& body, size_t smallest) {
    static workers::Pool pool(std::max(0, workers::availableCores() - 1), false);
    static std::mutex poolMutex;
    const size_t chunks = std::min<size_t>(count / std::max<size_t>(1, smallest) + 1, (size_t)pool.threads() * 4 + 1);
    std::unique_lock<std::mutex> lock(poolMutex, std::try_to_lock);
    if (chunks <= 1 || workers::inJob() || !lock.owns_lock()) return body(0, count);
    struct Run { const std::function<void(size_t, size_t)>* body; size_t count, chunks; } run{&body, count, chunks};
    pool.run((int)chunks, [](void* context, int index) {
        const Run& r = *(const Run*)context;
        (*r.body)(r.count * (size_t)index / r.chunks, r.count * (size_t)(index + 1) / r.chunks);
    }, &run);
}

}  // namespace nn
