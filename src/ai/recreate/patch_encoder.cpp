// The patch encoder: its network, its weights, its guess, and its training (patch_encoder.h).
#include "ai/recreate/patch_encoder.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <future>
#include <map>
#include <mutex>

#include "ai/data/note_patch_space.h"
#include "ai/data/training_examples.h"
#include "ai/nn/network_file.h"
#include "core/util.h"
#include "paths.h"
#include "platform/platform.h"

namespace ai {

namespace {
constexpr uint64_t VALIDATION_SEED = 999999;
constexpr int VALIDATION_EXAMPLES = 512, LOG_EVERY = 100, VALIDATE_EVERY = 1000, CHECKPOINT_EVERY = 1000;

// the mean-squared error of the network on examples, in chunks of 128
double validationError(nn::Network& network, gpu::Device* device, const std::vector<float>& features, const std::vector<float>& answers) {
    const size_t featureSize = (size_t)FEATURE_FRAMES * FEATURE_MELS, count = answers.size() / NOTE_DIMENSIONS;
    double sum = 0;
    for (size_t start = 0; start < count; start += 128) {
        const int n = (int)std::min<size_t>(128, count - start);
        nn::Tensor input = nn::tensorFrom({n, FEATURE_FRAMES, FEATURE_MELS, 1},
                                          std::vector<float>(features.begin() + (long)(start * featureSize),
                                                             features.begin() + (long)((start + n) * featureSize)), device);
        std::vector<float> predicted = network.forward(input).values();
        for (size_t i = 0; i < predicted.size(); i++) {
            double d = predicted[i] - answers[start * NOTE_DIMENSIONS + i];
            sum += d * d;
        }
    }
    return count ? sum / (double)(count * NOTE_DIMENSIONS) : 0;
}
}  // namespace

// 4 strided convolutions, a dense layer, the answer through a sigmoid
void buildPatchEncoder(nn::Network& network, gpu::Device* device, unsigned seed) {
    std::mt19937 randomGenerator(seed);
    static_assert(FEATURE_FRAMES == FEATURE_MELS, "a square input");
    int side = FEATURE_FRAMES, channels = 1;
    const int filters[] = {16, 32, 64, 64};
    for (int layer = 0; layer < 4; layer++) {
        nn::ConvolutionShape shape;
        shape.height = shape.width = side, shape.channels = channels;
        shape.kernelHeight = shape.kernelWidth = 3, shape.strideHeight = shape.strideWidth = 2;
        shape.padHeight = shape.padWidth = 1;
        network.add(std::make_unique<nn::Convolution>("conv" + std::to_string(layer + 1), shape, filters[layer], device, randomGenerator));
        network.add(std::make_unique<nn::Activation>(ELEMENTWISE_GELU));
        side = shape.outHeight(), channels = filters[layer];
    }
    network.add(std::make_unique<nn::Flatten>());
    network.add(std::make_unique<nn::Dense>("hidden", side * side * channels, 128, device, randomGenerator));
    network.add(std::make_unique<nn::Activation>(ELEMENTWISE_GELU));
    network.add(std::make_unique<nn::Dense>("out", 128, NOTE_DIMENSIONS, device, randomGenerator));
    network.add(std::make_unique<nn::Activation>(ELEMENTWISE_SIGMOID));
}

std::string userPatchEncoderPath() { return util::joinPath(paths::dataDir("ai"), PATCH_ENCODER_FILE); }

// the user's, then the program's data, then ./data (a build run from its sources: the tests)
std::string patchEncoderPath() {
    for (const std::string& path : {userPatchEncoderPath(), util::joinPath(util::joinPath(plat::dataDir(), "ai"), PATCH_ENCODER_FILE),
                                    util::joinPath("data/ai", PATCH_ENCODER_FILE)})
        if (util::fileExists(path)) return path;
    return "";
}

// the weights loaded once per device (the user's own first, the shipped ones if those don't load)
bool guessNoteVector(const std::vector<float>& features, gpu::Device* device, std::vector<float>& guess, std::string& why) {
    static std::mutex mutex;
    static std::map<gpu::Device*, std::unique_ptr<nn::Network>> loaded;
    std::lock_guard<std::mutex> lock(mutex);
    std::unique_ptr<nn::Network>& network = loaded[device];
    if (!network) {
        for (const std::string& path : {userPatchEncoderPath(), patchEncoderPath()}) {
            if (path.empty() || !util::fileExists(path)) continue;
            auto candidate = std::make_unique<nn::Network>();
            buildPatchEncoder(*candidate, device, 0);
            if (nn::loadNetwork(path, PATCH_ENCODER_MODEL, *candidate, nullptr, nullptr, why)) {
                util::debugf("ai: patch encoder weights from %s\n", path.c_str());
                network = std::move(candidate);
                break;
            }
            util::debugf("ai: %s\n", why.c_str());
        }
        if (!network) {
            if (why.empty()) why = "no patch encoder weights (data/ai/" + std::string(PATCH_ENCODER_FILE) + ")";
            return false;
        }
    }
    guess = network->forward(nn::tensorFrom({1, FEATURE_FRAMES, FEATURE_MELS, 1}, features, device)).values();
    return true;
}

// batches made on the CPU's cores while the device learns from the one before; validated, logged and checkpointed
bool trainPatchEncoder(const EncoderTraining& options, double& validationLoss, std::string& error) {
    const std::string out = options.out.empty() ? userPatchEncoderPath() : options.out, checkpoint = out + ".checkpoint";
    gpu::Device* device = options.device;
    nn::Network network;
    buildPatchEncoder(network, device, 1);
    nn::Adam adam;
    adam.rate = options.rate;
    if (options.resume && util::fileExists(checkpoint) && !nn::loadNetwork(checkpoint, PATCH_ENCODER_MODEL, network, &adam, nullptr, error))
        return false;
    util::debugf("ai: training the patch encoder (%zu parameters) on %s from step %d to %d, batch %d\n", network.parameterCount(),
                 device ? device->name().c_str() : "the CPU", adam.steps, options.steps, options.batch);
    std::vector<float> validationFeatures, validationAnswers;
    makeTrainingExamples(VALIDATION_EXAMPLES, VALIDATION_SEED, validationFeatures, validationAnswers);
    auto makeBatch = [&](int step) {
        auto batch = std::make_shared<std::pair<std::vector<float>, std::vector<float>>>();
        makeTrainingExamples(options.batch, (uint64_t)step, batch->first, batch->second);
        return batch;
    };
    auto next = std::async(std::launch::async, makeBatch, adam.steps);
    nn::Tensor gradient = nn::makeTensor({options.batch, NOTE_DIMENSIONS}, device);
    const auto started = std::chrono::steady_clock::now();
    double lossSum = 0;
    int lossCount = 0;
    validationLoss = -1;
    auto save = [&](const std::string& path, bool withOptimizer) {
        Json notes = Json::object({{"steps", adam.steps}, {"batch", options.batch}, {"validation_loss", validationLoss},
                                   {"trained_on", device ? device->name() : std::string("CPU")}});
        return nn::saveNetwork(path, PATCH_ENCODER_MODEL, network, withOptimizer ? &adam : nullptr, notes, error);
    };
    util::makeDirs(util::dirName(out));
    while (adam.steps < options.steps) {
        auto batch = next.get();
        if (adam.steps + 1 < options.steps) next = std::async(std::launch::async, makeBatch, adam.steps + 1);
        nn::Tensor input = nn::tensorFrom({options.batch, FEATURE_FRAMES, FEATURE_MELS, 1}, batch->first, device);
        nn::Tensor target = nn::tensorFrom({options.batch, NOTE_DIMENSIONS}, batch->second, device);
        lossSum += nn::meanSquaredError(network.forward(input), target, gradient), lossCount++;
        network.backward(gradient);
        adam.rate = options.rate * (float)(0.55 + 0.45 * std::cos(M_PI * adam.steps / options.steps));
        adam.step(network.parameters());
        const double minutes = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() / 60;
        const bool last = adam.steps >= options.steps || (options.minutes > 0 && minutes >= options.minutes);
        if (adam.steps % VALIDATE_EVERY == 0 || last) validationLoss = validationError(network, device, validationFeatures, validationAnswers);
        if (adam.steps % LOG_EVERY == 0 || last) {
            util::debugf("ai: step %d  loss %.5f  validation %.5f  rate %.2g  (%.1f min)\n", adam.steps, lossSum / lossCount,
                         validationLoss, adam.rate, minutes);
            bool goOn = !options.progress || options.progress(adam.steps, lossSum / lossCount, validationLoss);
            lossSum = 0, lossCount = 0;
            if (!goOn) break;
        }
        if ((adam.steps % CHECKPOINT_EVERY == 0 || last) && !save(checkpoint, true)) return false;
        if (last) break;
    }
    if (next.valid()) next.wait();
    if (validationLoss < 0) validationLoss = validationError(network, device, validationFeatures, validationAnswers);
    if (!save(checkpoint, true) || !save(out, false)) return false;
    util::debugf("ai: patch encoder saved to %s (step %d, validation loss %.5f)\n", out.c_str(), adam.steps, validationLoss);
    return true;
}

// the command line's options, a training run, its result printed
int trainingCommand(const std::vector<std::string>& arguments) {
    if (arguments.empty() || arguments[0] != PATCH_ENCODER_MODEL) {
        fprintf(stderr, "usage: exbit --train patch-encoder [--steps N] [--batch N] [--rate R] [--minutes M] [--resume] "
                        "[--out file] [--cpu]\n");
        return 2;
    }
    EncoderTraining options;
    bool cpu = false;
    for (size_t i = 1; i < arguments.size(); i++) {
        const std::string& a = arguments[i];
        const std::string value = i + 1 < arguments.size() ? arguments[i + 1] : "";
        if (a == "--steps") options.steps = std::atoi(value.c_str()), i++;
        else if (a == "--batch") options.batch = std::max(1, std::atoi(value.c_str())), i++;
        else if (a == "--rate") options.rate = (float)std::atof(value.c_str()), i++;
        else if (a == "--minutes") options.minutes = std::atof(value.c_str()), i++;
        else if (a == "--out") options.out = value, i++;
        else if (a == "--resume") options.resume = true;
        else if (a == "--cpu") cpu = true;
        else return fprintf(stderr, "exbit --train: unknown option %s\n", a.c_str()), 2;
    }
    options.device = cpu ? nullptr : gpu::Device::shared();
    if (!cpu && !options.device) printf("No GPU (%s): training on the CPU\n", gpu::unavailableReason().c_str());
    options.progress = [](int step, double loss, double validation) {
        printf("step %6d  loss %.5f%s\n", step, loss, validation >= 0 ? ("  validation " + std::to_string(validation)).c_str() : "");
        fflush(stdout);
        return true;
    };
    double validationLoss = 0;
    std::string error;
    if (!trainPatchEncoder(options, validationLoss, error)) return fprintf(stderr, "exbit --train: %s\n", error.c_str()), 1;
    printf("saved %s (validation loss %.5f)\n", (options.out.empty() ? userPatchEncoderPath() : options.out).c_str(), validationLoss);
    return 0;
}

}  // namespace ai
