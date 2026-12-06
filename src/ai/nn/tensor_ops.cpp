// The tensor operations (tensor_ops.h): each one's GPU dispatch (its kernel's arguments as the .comp declares them)
// and its CPU twin, which computes the same thing in the same way.
#include "ai/nn/tensor_ops.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <mutex>
#include <stdexcept>

#include "audio/workers.h"

namespace nn {

namespace {
// --- the CPU's threads ---
// body(begin, end) over 0…count, in chunks on the AI's own pool of every core (not real-time: playback comes first);
// on this thread alone when small, or when already inside a pool's job
void parallelFor(size_t count, const std::function<void(size_t, size_t)>& body, size_t smallest = 4096) {
    static workers::Pool pool(std::max(0, workers::availableCores() - 1), false);
    static std::mutex poolMutex;  // (one run at a time; another thread wanting it works alone meanwhile)
    const size_t chunks = std::min<size_t>(count / std::max<size_t>(1, smallest) + 1, (size_t)pool.threads() * 4 + 1);
    std::unique_lock<std::mutex> lock(poolMutex, std::try_to_lock);
    if (chunks <= 1 || workers::inJob() || !lock.owns_lock()) return body(0, count);
    struct Run { const std::function<void(size_t, size_t)>* body; size_t count, chunks; } run{&body, count, chunks};
    pool.run((int)chunks, [](void* context, int index) {
        const Run& r = *(const Run*)context;
        (*r.body)(r.count * (size_t)index / r.chunks, r.count * (size_t)(index + 1) / r.chunks);
    }, &run);
}

// the GPU both tensors are on, or null for the CPU (mixing the two: an error)
gpu::Device* deviceOf(std::initializer_list<const Tensor*> tensors) {
    gpu::Device* device = (*tensors.begin())->device;
    for (const Tensor* t : tensors)
        if (t && t->device != device) throw std::runtime_error("nn: tensors on different devices in one operation");
    return device;
}
uint64_t addressOf(const Tensor& t) { return t.device->address(*t.buffer); }
// workgroups for `count` values, 256 a group (the kernels stride over the rest past 65535 groups)
uint32_t groupsFor(size_t count) { return (uint32_t)std::min<size_t>((count + 255) / 256, 65535); }

const float GELU_SCALE = 0.7978845608f;  // sqrt(2 / pi), as elementwise.comp

// elementwise.comp's operate(), for one value
float elementwiseValue(int op, const float* a, const float* b, size_t i, size_t bLength, int columns, float alpha, float beta) {
    if (op == ELEMENTWISE_PAIR_MAGNITUDE) {
        size_t row = i / (size_t)columns, column = i % (size_t)columns;
        return std::hypot(a[row * 2 * columns + column], a[row * 2 * columns + columns + column]);
    }
    float x = a[i];
    if (op == ELEMENTWISE_RELU) return std::max(x, 0.f);
    if (op == ELEMENTWISE_GELU) return 0.5f * x * (1 + std::tanh(GELU_SCALE * (x + 0.044715f * x * x * x)));
    if (op == ELEMENTWISE_TANH) return std::tanh(x);
    if (op == ELEMENTWISE_SIGMOID) return 1 / (1 + std::exp(-x));
    float y = b[i % bLength];
    if (op == ELEMENTWISE_AXPBY) return alpha * x + beta * y;
    if (op == ELEMENTWISE_MULTIPLY) return alpha * x * y;
    if (op == ELEMENTWISE_RELU_BACKWARD) return y > 0 ? x : 0;
    if (op == ELEMENTWISE_GELU_BACKWARD) {
        float t = std::tanh(GELU_SCALE * (y + 0.044715f * y * y * y));
        return x * (0.5f * (1 + t) + 0.5f * y * (1 - t * t) * GELU_SCALE * (1 + 3 * 0.044715f * y * y));
    }
    if (op == ELEMENTWISE_TANH_BACKWARD) { float t = std::tanh(y); return x * (1 - t * t); }
    float s = 1 / (1 + std::exp(-y));
    return x * s * (1 - s);
}

// a matrix transposed (rows × columns → columns × rows)
std::vector<float> transposed(const float* values, size_t rows, size_t columns) {
    std::vector<float> out(rows * columns);
    for (size_t r = 0; r < rows; r++)
        for (size_t c = 0; c < columns; c++) out[c * rows + r] = values[r * columns + c];
    return out;
}

// the im2col / col2im kernels' arguments
struct ConvolutionArguments {
    uint64_t columns, input;
    uint32_t batch, height, width, channels, kernelHeight, kernelWidth, strideHeight, strideWidth, padHeight, padWidth,
        outHeight, outWidth, accumulate;
};
ConvolutionArguments convolutionArguments(const Tensor& columns, const Tensor& input, const ConvolutionShape& s, bool accumulate) {
    return {addressOf(columns), addressOf(input), (uint32_t)s.batch, (uint32_t)s.height, (uint32_t)s.width,
            (uint32_t)s.channels, (uint32_t)s.kernelHeight, (uint32_t)s.kernelWidth, (uint32_t)s.strideHeight,
            (uint32_t)s.strideWidth, (uint32_t)s.padHeight, (uint32_t)s.padWidth, (uint32_t)s.outHeight(),
            (uint32_t)s.outWidth(), accumulate};
}
}  // namespace

// the tiled kernel, or rows of c in parallel (transposed inputs copied as stored first: then a plain i-k-j loop)
void matmul(const Tensor& a, const Tensor& b, Tensor& c, bool transposeA, bool transposeB, bool accumulate) {
    const size_t rows = transposeA ? (size_t)a.columns() : a.rows(), inner = transposeA ? a.rows() : (size_t)a.columns();
    const size_t columns = transposeB ? b.rows() : (size_t)b.columns();
    if ((transposeB ? (size_t)b.columns() : b.rows()) != inner || c.size() != rows * columns)
        throw std::runtime_error("nn: matmul of mismatched shapes");
    if (gpu::Device* device = deviceOf({&a, &b, &c})) {
        struct { uint64_t c, a, b; uint32_t rows, columns, inner, transposeA, transposeB, accumulate; } arguments{
            addressOf(c), addressOf(a), addressOf(b), (uint32_t)rows, (uint32_t)columns, (uint32_t)inner, transposeA,
            transposeB, accumulate};
        device->dispatch(gpu::MATMUL, &arguments, sizeof arguments, (uint32_t)((columns + 63) / 64), (uint32_t)((rows + 63) / 64));
        return;
    }
    std::vector<float> aCopy, bCopy;
    const float* av = a.data();
    const float* bv = b.data();
    if (transposeA) aCopy = transposed(av, inner, rows), av = aCopy.data();
    if (transposeB) bCopy = transposed(bv, columns, inner), bv = bCopy.data();
    float* cv = c.data();
    parallelFor(rows, [&](size_t begin, size_t end) {
        for (size_t r = begin; r < end; r++) {
            float* out = cv + r * columns;
            if (!accumulate) std::fill(out, out + columns, 0.f);
            for (size_t k = 0; k < inner; k++) {
                const float scale = av[r * inner + k];
                const float* from = bv + k * columns;
                for (size_t col = 0; col < columns; col++) out[col] += scale * from[col];
            }
        }
    }, std::max<size_t>(1, 65536 / std::max<size_t>(1, inner * columns)));
}

void elementwise(int operation, const Tensor& a, const Tensor* b, Tensor& out, float alpha, float beta) {
    const Tensor& second = b ? *b : a;
    const bool pairs = operation == ELEMENTWISE_PAIR_MAGNITUDE;
    if (out.size() != (pairs ? a.size() / 2 : a.size()) || !second.size()) throw std::runtime_error("nn: elementwise of mismatched shapes");
    const int columns = pairs ? out.columns() : 1;
    if (gpu::Device* device = deviceOf({&a, &second, &out})) {
        struct { uint64_t result, a, b; uint32_t count, bLength, operation, columns; float alpha, beta; } arguments{
            addressOf(out), addressOf(a), addressOf(second), (uint32_t)out.size(), (uint32_t)second.size(),
            (uint32_t)operation, (uint32_t)columns, alpha, beta};
        device->dispatch(gpu::ELEMENTWISE, &arguments, sizeof arguments, groupsFor(out.size()));
        return;
    }
    const float* av = a.data();
    const float* bv = second.data();
    float* ov = out.data();
    const size_t bLength = second.size();
    parallelFor(out.size(), [&](size_t begin, size_t end) {
        for (size_t i = begin; i < end; i++) ov[i] = elementwiseValue(operation, av, bv, i, bLength, columns, alpha, beta);
    });
}

void sumRows(const Tensor& a, Tensor& out, bool accumulate) {
    const size_t rows = a.rows(), columns = (size_t)a.columns();
    if (out.size() != columns) throw std::runtime_error("nn: sumRows of mismatched shapes");
    if (gpu::Device* device = deviceOf({&a, &out})) {
        struct { uint64_t result, a; uint32_t rows, columns, accumulate; } arguments{addressOf(out), addressOf(a), (uint32_t)rows,
                                                                                    (uint32_t)columns, accumulate};
        uint32_t groupsX = (uint32_t)std::min<size_t>(columns, 65535);
        device->dispatch(gpu::REDUCE_COLUMNS, &arguments, sizeof arguments, groupsX, (uint32_t)((columns + groupsX - 1) / groupsX));
        return;
    }
    const float* av = a.data();
    float* ov = out.data();
    parallelFor(columns, [&](size_t begin, size_t end) {
        for (size_t c = begin; c < end; c++) {
            double sum = 0;
            for (size_t r = 0; r < rows; r++) sum += av[r * columns + c];
            ov[c] = (float)sum + (accumulate ? ov[c] : 0.f);
        }
    }, 16);
}

void rowOperation(int operation, const Tensor& a, const Tensor* b, const Tensor* c, Tensor& out, float epsilon) {
    const size_t rows = a.rows(), n = (size_t)a.columns();
    if (out.size() != a.size()) throw std::runtime_error("nn: a row operation of mismatched shapes");
    const Tensor& second = b ? *b : a;
    const Tensor& third = c ? *c : a;
    if (gpu::Device* device = deviceOf({&a, &second, &third, &out})) {
        struct { uint64_t result, a, b, c; uint32_t rows, columns, operation; float epsilon; } arguments{
            addressOf(out), addressOf(a), addressOf(second), addressOf(third), (uint32_t)rows, (uint32_t)n, (uint32_t)operation, epsilon};
        uint32_t groupsX = (uint32_t)std::min<size_t>(rows, 65535);
        device->dispatch(gpu::ROWS, &arguments, sizeof arguments, groupsX, (uint32_t)((rows + groupsX - 1) / groupsX));
        return;
    }
    const float* av = a.data();
    const float* bv = second.data();
    const float* cv = third.data();
    float* ov = out.data();
    parallelFor(rows, [&](size_t begin, size_t end) {
        for (size_t r = begin; r < end; r++) {
            const float* x = av + r * n;
            const float* y = bv + r * n;
            float* o = ov + r * n;
            if (operation == ROWS_SOFTMAX) {
                float largest = *std::max_element(x, x + n);
                double sum = 0;
                for (size_t i = 0; i < n; i++) sum += std::exp(x[i] - largest);
                for (size_t i = 0; i < n; i++) o[i] = (float)(std::exp(x[i] - largest) / sum);
            } else if (operation == ROWS_SOFTMAX_BACKWARD) {
                double dot = 0;
                for (size_t i = 0; i < n; i++) dot += (double)x[i] * y[i];
                for (size_t i = 0; i < n; i++) o[i] = y[i] * (x[i] - (float)dot);
            } else {
                const float* input = operation == ROWS_LAYER_NORM ? x : cv + r * n;
                double mean = 0, squares = 0;
                for (size_t i = 0; i < n; i++) mean += input[i];
                mean /= (double)n;
                for (size_t i = 0; i < n; i++) squares += (input[i] - mean) * (input[i] - mean);
                const double deviation = std::sqrt(squares / (double)n + epsilon);
                if (operation == ROWS_LAYER_NORM) {
                    for (size_t i = 0; i < n; i++) o[i] = (float)((input[i] - mean) / deviation);
                } else {
                    double meanDy = 0, meanDyY = 0;
                    for (size_t i = 0; i < n; i++) meanDy += x[i], meanDyY += (double)x[i] * y[i];
                    meanDy /= (double)n, meanDyY /= (double)n;
                    for (size_t i = 0; i < n; i++) o[i] = (float)((x[i] - meanDy - y[i] * meanDyY) / deviation);
                }
            }
        }
    }, 8);
}

void adamStep(Tensor& parameters, const Tensor& gradients, Tensor& m, Tensor& v, float stepSize, float beta1, float beta2,
              float epsilon) {
    const size_t count = parameters.size();
    if (gradients.size() != count || m.size() != count || v.size() != count) throw std::runtime_error("nn: adam of mismatched shapes");
    if (gpu::Device* device = deviceOf({&parameters, &gradients, &m, &v})) {
        struct { uint64_t parameters, gradients, m, v; uint32_t count; float stepSize, beta1, beta2, epsilon; } arguments{
            addressOf(parameters), addressOf(gradients), addressOf(m), addressOf(v), (uint32_t)count, stepSize, beta1, beta2, epsilon};
        device->dispatch(gpu::ADAM, &arguments, sizeof arguments, groupsFor(count));
        return;
    }
    float *p = parameters.data(), *mv = m.data(), *vv = v.data();
    const float* g = gradients.data();
    parallelFor(count, [&](size_t begin, size_t end) {
        for (size_t i = begin; i < end; i++) {
            mv[i] = beta1 * mv[i] + (1 - beta1) * g[i];
            vv[i] = beta2 * vv[i] + (1 - beta2) * g[i] * g[i];
            p[i] -= stepSize * mv[i] / (std::sqrt(vv[i]) + epsilon);
        }
    });
}

void imageToColumns(const Tensor& input, Tensor& columns, const ConvolutionShape& s) {
    const size_t patch = (size_t)s.kernelHeight * s.kernelWidth * s.channels;
    const size_t count = (size_t)s.batch * s.outHeight() * s.outWidth() * patch;
    if (columns.size() != count || input.size() != (size_t)s.batch * s.height * s.width * s.channels)
        throw std::runtime_error("nn: im2col of mismatched shapes");
    if (gpu::Device* device = deviceOf({&input, &columns})) {
        ConvolutionArguments arguments = convolutionArguments(columns, input, s, false);
        device->dispatch(gpu::IM2COL, &arguments, sizeof arguments, groupsFor(count));
        return;
    }
    const float* in = input.data();
    float* out = columns.data();
    const int outHeight = s.outHeight(), outWidth = s.outWidth();
    parallelFor(count / patch, [&](size_t begin, size_t end) {
        for (size_t position = begin; position < end; position++) {
            const int ow = (int)(position % outWidth), oh = (int)(position / outWidth % outHeight), n = (int)(position / ((size_t)outWidth * outHeight));
            float* row = out + position * patch;
            for (int kh = 0; kh < s.kernelHeight; kh++)
                for (int kw = 0; kw < s.kernelWidth; kw++)
                    for (int c = 0; c < s.channels; c++) {
                        const int ih = oh * s.strideHeight + kh - s.padHeight, iw = ow * s.strideWidth + kw - s.padWidth;
                        const bool inside = ih >= 0 && iw >= 0 && ih < s.height && iw < s.width;
                        *row++ = inside ? in[(((size_t)n * s.height + ih) * s.width + iw) * s.channels + c] : 0.f;
                    }
        }
    }, 64);
}

void columnsToImage(const Tensor& columns, Tensor& inputGradient, const ConvolutionShape& s, bool accumulate) {
    const size_t patch = (size_t)s.kernelHeight * s.kernelWidth * s.channels;
    const size_t count = (size_t)s.batch * s.height * s.width * s.channels;
    if (inputGradient.size() != count || columns.size() != (size_t)s.batch * s.outHeight() * s.outWidth() * patch)
        throw std::runtime_error("nn: col2im of mismatched shapes");
    if (gpu::Device* device = deviceOf({&columns, &inputGradient})) {
        ConvolutionArguments arguments = convolutionArguments(columns, inputGradient, s, accumulate);
        device->dispatch(gpu::COL2IM, &arguments, sizeof arguments, groupsFor(count));
        return;
    }
    const float* cols = columns.data();
    float* grad = inputGradient.data();
    const int outHeight = s.outHeight(), outWidth = s.outWidth();
    parallelFor(count, [&](size_t begin, size_t end) {
        for (size_t i = begin; i < end; i++) {
            const int c = (int)(i % s.channels), w = (int)(i / s.channels % s.width), h = (int)(i / ((size_t)s.channels * s.width) % s.height);
            const size_t n = i / ((size_t)s.channels * s.width * s.height);
            float sum = 0;
            for (int kh = 0; kh < s.kernelHeight; kh++) {
                const int oh = h + s.padHeight - kh;
                if (oh < 0 || oh % s.strideHeight || oh / s.strideHeight >= outHeight) continue;
                for (int kw = 0; kw < s.kernelWidth; kw++) {
                    const int ow = w + s.padWidth - kw;
                    if (ow < 0 || ow % s.strideWidth || ow / s.strideWidth >= outWidth) continue;
                    const size_t position = (n * outHeight + oh / s.strideHeight) * outWidth + ow / s.strideWidth;
                    sum += cols[position * patch + ((size_t)kh * s.kernelWidth + kw) * s.channels + c];
                }
            }
            grad[i] = sum + (accumulate ? grad[i] : 0.f);
        }
    });
}

}  // namespace nn
