// The neural-network library (ai/nn/layers.h, network_file.h): a tiny convolutional network learns a small task (its
// loss falls tenfold) on the CPU and on every GPU here, the first steps' losses the same on each; a dense layer's
// gradient is the true one (finite differences); weights and checkpoints survive a file, and a file of another make
// is refused.
#include <chrono>
#include <cmath>
#include <cstdio>

#include "ai/nn/network_file.h"
#include "check.h"
#include "core/util.h"

using namespace nn;

namespace {
constexpr int SIDE = 8, BATCH = 32;

// conv 3×3 stride 2 (4 filters) → GELU → flatten → dense 16 → tanh → layer norm → dense 2
void buildNetwork(Network& network, gpu::Device* device, unsigned seed) {
    std::mt19937 randomGenerator(seed);
    ConvolutionShape shape;
    shape.height = shape.width = SIDE, shape.kernelHeight = shape.kernelWidth = 3, shape.strideHeight = shape.strideWidth = 2;
    shape.padHeight = shape.padWidth = 1;
    network.add(std::make_unique<Convolution>("conv", shape, 4, device, randomGenerator));
    network.add(std::make_unique<Activation>(ELEMENTWISE_GELU));
    network.add(std::make_unique<Flatten>());
    network.add(std::make_unique<Dense>("hidden", 4 * 4 * 4, 16, device, randomGenerator));
    network.add(std::make_unique<Activation>(ELEMENTWISE_TANH));
    network.add(std::make_unique<LayerNorm>());
    network.add(std::make_unique<Dense>("out", 16, 2, device, randomGenerator));
}

// images, and their answers: the mean of the left half, and of the top half
void makeTask(std::vector<float>& images, std::vector<float>& answers) {
    std::mt19937 randomGenerator(7);
    std::uniform_real_distribution<float> uniform(0.f, 1.f);
    for (int n = 0; n < BATCH; n++) {
        double left = 0, top = 0;
        for (int y = 0; y < SIDE; y++)
            for (int x = 0; x < SIDE; x++) {
                float v = uniform(randomGenerator) * (x < SIDE / 2 ? 2.f : 0.5f);
                images.push_back(v);
                if (x < SIDE / 2) left += v;
                if (y < SIDE / 2) top += v;
            }
        answers.push_back((float)(left / 32)), answers.push_back((float)(top / 32));
    }
}

// the losses of `steps` training steps on the device (null: the CPU)
std::vector<double> train(gpu::Device* device, int steps) {
    Network network;
    buildNetwork(network, device, 42);
    std::vector<float> images, answers;
    makeTask(images, answers);
    Tensor input = tensorFrom({BATCH, SIDE, SIDE, 1}, images, device), target = tensorFrom({BATCH, 2}, answers, device);
    Tensor gradient = makeTensor({BATCH, 2}, device);
    Adam adam;
    adam.rate = 3e-3f;
    std::vector<double> losses;
    for (int step = 0; step < steps; step++) {
        Tensor prediction = network.forward(input);
        losses.push_back(meanSquaredError(prediction, target, gradient));
        network.backward(gradient);
        adam.step(network.parameters());
    }
    return losses;
}
}  // namespace

int main() {
    // the loss falls, on the CPU and on each GPU, and starts the same everywhere
    const int steps = 400;
    std::vector<gpu::Device*> devices = {nullptr};
    for (const gpu::DeviceDescription& d : gpu::availableDevices()) devices.push_back(gpu::Device::open(d.index));
    std::vector<double> cpuLosses;
    for (gpu::Device* device : devices) {
        auto start = std::chrono::steady_clock::now();
        std::vector<double> losses = train(device, steps);
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        printf("%-36s loss %.4f → %.5f after %d steps (%.1f ms a step)\n", device ? device->name().c_str() : "CPU", losses.front(),
               losses.back(), steps, ms / steps);
        CHECK(losses.back() < losses.front() * 0.1);
        if (!device) cpuLosses = losses;
        else for (int i = 0; i < 5; i++) CHECK_NEAR(losses[(size_t)i], cpuLosses[(size_t)i], 1e-4 * cpuLosses[0]);
    }

    // a dense layer's weight gradient against finite differences of Σ w·y
    {
        std::mt19937 randomGenerator(3);
        Dense dense("d", 5, 3, nullptr, randomGenerator);
        std::vector<float> xs = {0.3f, -1.2f, 0.7f, 2.f, -0.4f, 1.f, 0.f, -0.5f, 0.25f, 0.9f}, ws = {1, -2, 0.5f, 0.3f, 1.5f, -1};
        Tensor x = tensorFrom({2, 5}, xs, nullptr), w = tensorFrom({2, 3}, ws, nullptr);
        auto objective = [&] {
            std::vector<float> y = dense.forward(x).values();
            double sum = 0;
            for (size_t i = 0; i < y.size(); i++) sum += ws[i] * y[i];
            return sum;
        };
        objective();
        dense.backward(w);
        Parameter* weight = dense.parameters()[0];
        std::vector<float> analytic = weight->gradient.values(), values = weight->value.values();
        double worst = 0;
        for (size_t i = 0; i < values.size(); i++) {
            std::vector<float> changed = values;
            changed[i] += 1e-2f, weight->value.setValues(changed);
            double up = objective();
            changed[i] -= 2e-2f, weight->value.setValues(changed);
            double down = objective();
            worst = std::max(worst, std::fabs((up - down) / 2e-2 - analytic[i]));
        }
        weight->value.setValues(values);
        CHECK(worst < 1e-3);
    }

    // weights through a file: another network loads them and answers the same; a checkpoint keeps Adam's steps
    {
        std::string folder = "build/test-ai-nn";
        util::makeDirs(folder);
        std::string path = util::joinPath(folder, "tiny.exbitnn"), error;
        Network saved, loaded;
        buildNetwork(saved, nullptr, 1), buildNetwork(loaded, nullptr, 2);
        std::vector<float> images, answers;
        makeTask(images, answers);
        Tensor input = tensorFrom({BATCH, SIDE, SIDE, 1}, images, nullptr);
        Adam adam;
        adam.steps = 17;
        CHECK(saveNetwork(path, "tiny", saved, &adam, Json::object({{"seed", 1}}), error));
        Adam resumed;
        Json notes;
        CHECK(loadNetwork(path, "tiny", loaded, &resumed, &notes, error));
        CHECK(resumed.steps == 17 && notes.integer("seed", 0) == 1);
        CHECK(saved.forward(input).values() == loaded.forward(input).values());
        Network other;  // (another make: refused)
        std::mt19937 randomGenerator(0);
        other.add(std::make_unique<Dense>("hidden", 3, 3, nullptr, randomGenerator));
        CHECK(!loadNetwork(path, "tiny", other, nullptr, nullptr, error));
        CHECK(!loadNetwork(path, "other model", loaded, nullptr, nullptr, error));
        printf("refused: %s\n", error.c_str());
        util::removeFile(path);
    }
    TEST_MAIN_END();
}
