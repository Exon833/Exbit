// The AI's GPU runtime (ai/vulkan/vulkan_runtime.h) and its operations (ai/nn/tensor_ops.h): on every GPU here, each
// operation gives what its CPU twin gives (within rounding); the backward operations are the forward ones' true
// gradients (finite differences, on the CPU); the speed of the main ones on each GPU and on the CPU; and with
// EXBIT_NO_VULKAN=1 there is no GPU and everything still runs (on the CPU).
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>

#include "ai/nn/tensor_ops.h"
#include "check.h"

using namespace nn;

namespace {
std::mt19937 randomGenerator(1234);

// n values, normally distributed
std::vector<float> randomValues(size_t n, float scale = 1) {
    std::normal_distribution<float> normal(0.f, scale);
    std::vector<float> v(n);
    for (float& x : v) x = normal(randomGenerator);
    return v;
}

// the largest difference between two value lists, relative to the largest value
double relativeDifference(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return 1e9;
    double largest = 1e-6, difference = 0;
    for (size_t i = 0; i < a.size(); i++) {
        largest = std::max(largest, (double)std::fabs(a[i]));
        difference = std::max(difference, (double)std::fabs(a[i] - b[i]));
    }
    return difference / largest;
}

// milliseconds since `start`
double millisecondsSince(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

// every operation on the GPU against the CPU, with the same inputs
void compareWithCpu(gpu::Device* gpuDevice) {
    auto both = [&](const std::vector<int>& shape, const std::vector<float>& values) {
        return std::make_pair(tensorFrom(shape, values, nullptr), tensorFrom(shape, values, gpuDevice));
    };
    const char* name = gpuDevice->name().c_str();
    // matmul, every transposition, odd sizes (partial tiles), and accumulating
    for (int transposes = 0; transposes < 4; transposes++) {
        bool ta = transposes & 1, tb = transposes & 2;
        const int rows = 70, inner = 33, columns = 129;
        auto [a, ga] = both(ta ? std::vector<int>{inner, rows} : std::vector<int>{rows, inner}, randomValues((size_t)rows * inner));
        auto [b, gb] = both(tb ? std::vector<int>{columns, inner} : std::vector<int>{inner, columns}, randomValues((size_t)inner * columns));
        auto [c, gc] = both({rows, columns}, randomValues((size_t)rows * columns));
        matmul(a, b, c, ta, tb, transposes == 3), matmul(ga, gb, gc, ta, tb, transposes == 3);
        double d = relativeDifference(c.values(), gc.values());
        printf("%s: matmul (transposed %d %d) differs by %.2g\n", name, ta, tb, d);
        CHECK(d < 1e-5);
    }
    // every elementwise operation (b broadcast as a bias of 13 columns)
    for (int op = ELEMENTWISE_AXPBY; op <= ELEMENTWISE_PAIR_MAGNITUDE; op++) {
        auto [a, ga] = both({20, 26}, randomValues(520, 2));
        auto [b, gb] = both({13}, randomValues(13));
        bool pairs = op == ELEMENTWISE_PAIR_MAGNITUDE;
        auto [o, go] = both({20, pairs ? 13 : 26}, std::vector<float>(pairs ? 260 : 520));
        elementwise(op, a, &b, o, 0.5f, -2.f), elementwise(op, ga, &gb, go, 0.5f, -2.f);
        double d = relativeDifference(o.values(), go.values());
        if (d >= 1e-5) printf("%s: elementwise %d differs by %.2g\n", name, op, d);
        CHECK(d < 1e-5);
    }
    // column sums, accumulating too
    {
        auto [a, ga] = both({1000, 37}, randomValues(37000));
        auto [o, go] = both({37}, randomValues(37));
        sumRows(a, o, true), sumRows(ga, go, true);
        CHECK(relativeDifference(o.values(), go.values()) < 1e-5);
    }
    // the row operations, rows longer than a workgroup
    for (int op = ROWS_SOFTMAX; op <= ROWS_LAYER_NORM_BACKWARD; op++) {
        auto [a, ga] = both({9, 300}, randomValues(2700, 3));
        auto [b, gb] = both({9, 300}, randomValues(2700));
        auto [c, gc] = both({9, 300}, randomValues(2700, 2));
        auto [o, go] = both({9, 300}, std::vector<float>(2700));
        rowOperation(op, a, &b, &c, o), rowOperation(op, ga, &gb, &gc, go);
        double d = relativeDifference(o.values(), go.values());
        if (d >= 1e-4) printf("%s: row operation %d differs by %.2g\n", name, op, d);
        CHECK(d < 1e-4);
    }
    // Adam, three steps
    {
        auto [p, gp] = both({1000}, randomValues(1000));
        auto [g, gg] = both({1000}, randomValues(1000));
        auto [m, gm] = both({1000}, std::vector<float>(1000));
        auto [v, gv] = both({1000}, std::vector<float>(1000));
        for (int step = 0; step < 3; step++) adamStep(p, g, m, v, 0.01f, 0.9f, 0.999f, 1e-8f), adamStep(gp, gg, gm, gv, 0.01f, 0.9f, 0.999f, 1e-8f);
        CHECK(relativeDifference(p.values(), gp.values()) < 1e-5);
        CHECK(relativeDifference(v.values(), gv.values()) < 1e-4);  // (g² rounded with or without a fused multiply-add)
    }
    // im2col and col2im: a strided, padded 3×3 convolution's patches, and their gradient
    {
        ConvolutionShape s;
        s.batch = 2, s.height = 11, s.width = 9, s.channels = 3, s.kernelHeight = 3, s.kernelWidth = 3;
        s.strideHeight = 2, s.strideWidth = 2, s.padHeight = 1, s.padWidth = 1;
        const size_t patches = (size_t)s.batch * s.outHeight() * s.outWidth() * 27;
        auto [x, gx] = both({2, 11, 9, 3}, randomValues(594));
        auto [cols, gcols] = both({(int)(patches / 27), 27}, std::vector<float>(patches));
        imageToColumns(x, cols, s), imageToColumns(gx, gcols, s);
        CHECK(relativeDifference(cols.values(), gcols.values()) == 0);
        auto [y, gy] = both({(int)(patches / 27), 27}, randomValues(patches));
        columnsToImage(y, x, s, true), columnsToImage(gy, gx, s, true);
        CHECK(relativeDifference(x.values(), gx.values()) < 1e-5);
    }
}

// the backward operations are the forward ones' gradients (numerically, on the CPU)
void checkGradients() {
    const float h = 1e-2f;
    // each activation: d/dx f(x) against (f(x+h) − f(x−h)) / 2h
    for (int op = ELEMENTWISE_GELU; op <= ELEMENTWISE_SIGMOID; op++) {
        std::vector<float> xs = randomValues(50, 2);
        Tensor x = tensorFrom({50}, xs, nullptr), ones = tensorFrom({50}, std::vector<float>(50, 1.f), nullptr);
        Tensor gradient = makeTensor({50}, nullptr), plus = makeTensor({50}, nullptr), minus = makeTensor({50}, nullptr);
        elementwise(op - ELEMENTWISE_GELU + ELEMENTWISE_GELU_BACKWARD, ones, &x, gradient);
        std::vector<float> up = xs, down = xs;
        for (size_t i = 0; i < 50; i++) up[i] += h, down[i] -= h;
        elementwise(op, tensorFrom({50}, up, nullptr), nullptr, plus), elementwise(op, tensorFrom({50}, down, nullptr), nullptr, minus);
        double worst = 0;
        for (size_t i = 0; i < 50; i++)
            worst = std::max(worst, (double)std::fabs((plus.values()[i] - minus.values()[i]) / (2 * h) - gradient.values()[i]));
        CHECK(worst < 2e-3);
    }
    // softmax and layer norm: the gradient of Σ w·f(x) for random weights w
    for (int op : {ROWS_SOFTMAX, ROWS_LAYER_NORM}) {
        const int n = 12;
        std::vector<float> xs = randomValues(n, 1.5f), weights = randomValues(n);
        auto objective = [&](const std::vector<float>& input) {
            Tensor out = makeTensor({1, n}, nullptr);
            rowOperation(op, tensorFrom({1, n}, input, nullptr), nullptr, nullptr, out);
            double sum = 0;
            for (int i = 0; i < n; i++) sum += weights[(size_t)i] * out.values()[(size_t)i];
            return sum;
        };
        Tensor x = tensorFrom({1, n}, xs, nullptr), y = makeTensor({1, n}, nullptr), gradient = makeTensor({1, n}, nullptr);
        rowOperation(op, x, nullptr, nullptr, y);
        Tensor w = tensorFrom({1, n}, weights, nullptr);
        rowOperation(op + 1, w, &y, &x, gradient);
        double worst = 0;
        for (int i = 0; i < n; i++) {
            std::vector<float> up = xs, down = xs;
            up[(size_t)i] += h, down[(size_t)i] -= h;
            worst = std::max(worst, std::fabs((objective(up) - objective(down)) / (2 * h) - gradient.values()[(size_t)i]));
        }
        printf("row operation %d: gradient off by %.2g\n", op, worst);
        CHECK(worst < 2e-3);
    }
    // col2im is im2col's adjoint: <im2col(x), y> = <x, col2im(y)>
    ConvolutionShape s;
    s.batch = 1, s.height = 7, s.width = 6, s.channels = 2, s.kernelHeight = 3, s.kernelWidth = 2, s.strideHeight = 2, s.padHeight = 1;
    const size_t patches = (size_t)s.outHeight() * s.outWidth() * 12;
    std::vector<float> xs = randomValues(84), ys = randomValues(patches);
    Tensor cols = makeTensor({(int)patches}, nullptr), back = makeTensor({84}, nullptr);
    imageToColumns(tensorFrom({84}, xs, nullptr), cols, s);
    columnsToImage(tensorFrom({(int)patches}, ys, nullptr), back, s);
    double left = 0, right = 0;
    for (size_t i = 0; i < patches; i++) left += cols.values()[i] * ys[i];
    for (size_t i = 0; i < 84; i++) right += xs[i] * back.values()[i];
    CHECK_NEAR(left, right, 1e-3);
}

// the time of a 1024³ matmul, a 256×4096 GELU and im2col of a 64-image batch, on the device (null: the CPU)
void timeOperations(gpu::Device* device, const char* name) {
    Tensor a = tensorFrom({1024, 1024}, randomValues(1 << 20), device), b = tensorFrom({1024, 1024}, randomValues(1 << 20), device);
    Tensor c = makeTensor({1024, 1024}, device);
    ConvolutionShape s;
    s.batch = 64, s.height = 64, s.width = 64, s.channels = 1, s.kernelHeight = 3, s.kernelWidth = 3, s.strideHeight = 2,
    s.strideWidth = 2, s.padHeight = 1, s.padWidth = 1;
    Tensor image = tensorFrom({64, 64, 64, 1}, randomValues(64 * 64 * 64), device);
    Tensor cols = makeTensor({64 * 32 * 32, 9}, device);
    Tensor activations = tensorFrom({256, 4096}, randomValues(1 << 20), device), out = makeTensor({256, 4096}, device);
    if (device) device->flush();
    double times[3];
    for (int op = 0; op < 3; op++) {
        auto start = std::chrono::steady_clock::now();
        const int repeats = 5;
        for (int r = 0; r < repeats; r++) {
            if (op == 0) matmul(a, b, c);
            if (op == 1) elementwise(ELEMENTWISE_GELU, activations, nullptr, out);
            if (op == 2) imageToColumns(image, cols, s);
        }
        if (device) device->flush();
        times[op] = millisecondsSince(start) / repeats;
    }
    printf("speed on %-40s matmul 1024^3 %8.2f ms (%6.1f GFLOP/s)  GELU 1M %7.3f ms  im2col 64x64x64 %7.3f ms\n", name,
           times[0], 2.0 * 1024 * 1024 * 1024 / times[0] / 1e6, times[1], times[2]);
}
}  // namespace

int main(int argc, char** argv) {
    std::vector<gpu::DeviceDescription> devices = gpu::availableDevices();
    const char* disabled = getenv("EXBIT_NO_VULKAN");
    if (disabled && std::string(disabled) == "1") {
        // the fallback: no GPU, a reason given, and the operations run on the CPU
        CHECK(devices.empty());
        CHECK(gpu::Device::shared() == nullptr);
        CHECK(gpu::unavailableReason().find("EXBIT_NO_VULKAN") != std::string::npos);
        Tensor a = tensorFrom({2, 2}, {1, 2, 3, 4}, gpu::Device::shared()), c = makeTensor({2, 2}, gpu::Device::shared());
        matmul(a, a, c);
        CHECK(c.values() == std::vector<float>({7, 10, 15, 22}));
        TEST_MAIN_END();
    }
    printf("GPUs: %zu%s\n", devices.size(), devices.empty() ? (" (" + gpu::unavailableReason() + ")").c_str() : "");
    checkGradients();
    timeOperations(nullptr, "the CPU");
    for (const gpu::DeviceDescription& d : devices) {
        gpu::Device* device = gpu::Device::open(d.index);
        CHECK(device != nullptr);
        if (!device) continue;
        compareWithCpu(device);
        timeOperations(device, d.name.c_str());
    }
    // the automatic choice: a discrete GPU first
    if (!devices.empty()) {
        bool anyDiscrete = false;
        for (const gpu::DeviceDescription& d : devices) anyDiscrete |= d.discrete;
        if (!getenv("EXBIT_GPU") && anyDiscrete) CHECK(gpu::Device::shared() && gpu::Device::shared() == gpu::Device::open([&] {
            for (const gpu::DeviceDescription& d : devices) if (d.discrete) return d.index;
            return 0;
        }()));
    }
#ifdef __linux__
    // the same program with Vulkan switched off
    if (argc > 0) CHECK(system(("EXBIT_NO_VULKAN=1 " + std::string(argv[0]) + " > /dev/null").c_str()) == 0);
#endif
    TEST_MAIN_END();
}
