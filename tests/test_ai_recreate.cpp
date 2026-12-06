// The AI recreation of one synth note (ai/recreate/): CMA-ES finds the minima of test functions; a smoke-size training
// run of the patch encoder saves, loads and resumes; the population's
// scores are the same on every GPU as on the CPU; the patch encoder's features and training data are the same for the
// same seed; and each benchmark note — rendered by Exbit at 48 kHz, after a little silence — is recreated within a
// time budget (20 s; the first argument) at the right pitch and onset, to a score of at least 90 (70 for the two with
// unison and reverb, whose true settings score 92–93), 90 on average. With EXBIT_NO_VULKAN=1 (a second run of this
// program) it still recreates, on the CPU, and says so.
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>

#include "ai/data/training_examples.h"
#include "ai/nn/network_file.h"
#include "ai/recreate/cma_es.h"
#include "ai/recreate/note_recreation.h"
#include "ai/recreate/patch_encoder.h"
#include "ai/recreate/similarity_batch.h"
#include "check.h"
#include "core/util.h"

using namespace ai;

namespace {
constexpr int SR = 48000;

// the minimum of f from `start` (each generation's best kept), after `generations`
double minimise(const std::function<double(const std::vector<double>&)>& f, std::vector<double> start, int generations) {
    CmaEs search(start, 0.5, 0, 3);
    double best = f(start);
    for (int g = 0; g < generations; g++) {
        std::vector<double> costs;
        for (const auto& x : search.ask()) costs.push_back(f(x)), best = std::min(best, costs.back());
        search.tell(costs);
    }
    return best;
}

// a benchmark note as a clip would hold it: stereo at SR, after 0.1 s of silence
AudioBuffer benchmarkClip(const BenchmarkNote& b) {
    SynthNote note = synthNoteFromVector(b.normalisedValues, b.pitch);
    Note played;
    played.start = 0.1, played.end = 0.1 + note.lengthSeconds, played.pitch = note.pitch, played.velocity = note.velocity;
    return *subsynth::render(note.patch, {played}, SR, played.end);
}
}  // namespace

int main(int argc, char** argv) {
    const char* disabled = getenv("EXBIT_NO_VULKAN");
    if (disabled && std::string(disabled) == "1") {
        // no GPU: the CPU does it all, and the result says so
        RecreationSettings settings;
        settings.secondsBudget = 4;
        RecreationResult r = recreateNote(benchmarkClip(benchmarkNotes()[0]), SR, settings);
        printf("without Vulkan: score %.1f on %s; %s\n", r.score, r.device.c_str(), r.notes.c_str());
        CHECK(r.ok && r.device == "CPU" && r.notes.find("No GPU") != std::string::npos && r.score > 50);
        TEST_MAIN_END();
    }

    // CMA-ES: a sphere in 10 dimensions, and Rosenbrock's valley in 6
    CHECK(minimise([](const std::vector<double>& x) {
        double s = 0;
        for (double v : x) s += (v - 0.3) * (v - 0.3);
        return s;
    }, std::vector<double>(10, 2.0), 300) < 1e-10);
    double rosenbrock = minimise([](const std::vector<double>& x) {
        double s = 0;
        for (size_t i = 0; i + 1 < x.size(); i++) s += 100 * std::pow(x[i + 1] - x[i] * x[i], 2) + std::pow(1 - x[i], 2);
        return s;
    }, std::vector<double>(6, 0.0), 1500);
    printf("CMA-ES on Rosenbrock (6-D): %.3g\n", rosenbrock);
    CHECK(rosenbrock < 1e-6);
    // the eigendecomposition: A·v = λ·v
    std::vector<std::vector<double>> a = {{4, 1, 0.5}, {1, 3, -0.2}, {0.5, -0.2, 2}}, vectors;
    std::vector<double> values;
    symmetricEigen(a, values, vectors);
    for (int k = 0; k < 3; k++)
        for (int i = 0; i < 3; i++) {
            double av = 0;
            for (int j = 0; j < 3; j++) av += a[(size_t)i][(size_t)j] * vectors[(size_t)j][(size_t)k];
            CHECK_NEAR(av, values[(size_t)k] * vectors[(size_t)i][(size_t)k], 1e-9);
        }

    // the training data: the same seed, the same examples; features in range
    std::vector<float> f1, a1, f2, a2;
    makeTrainingExamples(8, 5, f1, a1), makeTrainingExamples(8, 5, f2, a2);
    CHECK(f1 == f2 && a1 == a2 && f1.size() == (size_t)8 * FEATURE_FRAMES * FEATURE_MELS && a1.size() == (size_t)8 * NOTE_DIMENSIONS);
    float lowest = 9, highest = -9;
    for (float v : f1) lowest = std::min(lowest, v), highest = std::max(highest, v);
    printf("features: %.2f … %.2f\n", lowest, highest);
    CHECK(lowest >= -1.5f && highest <= 1.5f && highest > 0);

    // a smoke-size training run (exbit --train patch-encoder): saved, loadable, resumed from its checkpoint
    {
        util::makeDirs("build/test-ai-recreate");
        EncoderTraining training;
        training.steps = 30, training.batch = 16, training.out = "build/test-ai-recreate/encoder.exbitnn";
        training.device = gpu::Device::shared();
        double validation = 0;
        std::string error;
        CHECK(trainPatchEncoder(training, validation, error));
        printf("smoke training: validation loss %.4f %s\n", validation, error.c_str());
        CHECK(validation > 0 && validation < 0.2);
        nn::Network loaded;
        buildPatchEncoder(loaded, nullptr, 9);
        CHECK(nn::loadNetwork(training.out, PATCH_ENCODER_MODEL, loaded, nullptr, nullptr, error));
        training.steps = 35, training.resume = true;
        int lastStep = 0;
        training.progress = [&](int step, double, double) { return lastStep = step, true; };
        CHECK(trainPatchEncoder(training, validation, error) && lastStep == 35);
    }

    // a population scored on each GPU as on the CPU
    std::vector<float> target = renderSynthNoteMono(synthNoteFromVector(benchmarkNotes()[2].normalisedValues, 64), ANALYSIS_RATE, 2.5);
    std::vector<std::vector<float>> candidates;
    std::mt19937 randomGenerator(9);
    for (int i = 0; i < 6; i++) candidates.push_back(renderSynthNoteMono(synthNoteFromVector(randomNoteVector(randomGenerator), 64), ANALYSIS_RATE, 2.5));
    candidates.push_back(target);
    std::vector<SimilarityParts> onCpu = compareMany(target, candidates, ANALYSIS_RATE, nullptr);
    CHECK_NEAR(onCpu.back().score(), 100, 1e-9);
    for (const gpu::DeviceDescription& d : gpu::availableDevices()) {
        std::vector<SimilarityParts> onGpu = compareMany(target, candidates, ANALYSIS_RATE, gpu::Device::open(d.index));
        double worst = 0;
        for (size_t i = 0; i < onCpu.size(); i++) worst = std::max(worst, std::fabs(onCpu[i].distance() - onGpu[i].distance()));
        printf("%s: scores within %.2g of the CPU's\n", d.name.c_str(), worst);
        CHECK(worst < 2e-3);
    }

    // every benchmark note recreated: score ≥ 90, its pitch and onset found
    const double budget = argc > 1 ? std::atof(argv[1]) : 20;
    double scoreSum = 0;
    for (const BenchmarkNote& b : benchmarkNotes()) {
        RecreationSettings settings;
        settings.secondsBudget = budget;
        // (the ceiling: the true settings, rendered as the search renders, against the clip as the search hears it)
        std::vector<float> heard = monoAtAnalysisRate(benchmarkClip(b), SR);
        heard.erase(heard.begin(), heard.begin() + (long)((0.1 - LEAD_SECONDS) * ANALYSIS_RATE));
        std::vector<float> truth = toAnalysisRate(renderSynthNoteMono(synthNoteFromVector(b.normalisedValues, b.pitch), SR,
                                                                      (double)heard.size() / ANALYSIS_RATE, LEAD_SECONDS), SR);
        SimilarityParts ceiling = compareSounds(heard, truth, ANALYSIS_RATE);
        printf("%-20s the true settings score %.1f (SC %.3f, log %.3f, loudness %.3f)\n", b.name, ceiling.score(),
               ceiling.spectralConvergence, ceiling.logMagnitude, ceiling.loudness);
        RecreationResult r = recreateNote(benchmarkClip(b), SR, settings);
        printf("%-20s score %5.1f (first guess %5.1f)  %.1f s, %4d renders on %s  pitch %.2f  onset %.3f s  %s\n", b.name, r.score,
               r.guessScore, r.seconds, r.evaluations, r.device.c_str(), r.note.pitch, r.onsetSeconds, r.notes.c_str());
        // (≥ 90 where the true settings reach ≥ 99 at this rate; with unison and reverb, whose randomness differs from
        // one rendering to the next, the true settings themselves score 92–93 and the search may settle near them)
        CHECK(r.ok && r.score >= (ceiling.score() >= 99 ? 90 : 70));
        CHECK_NEAR(r.note.pitch, b.pitch, 0.25);
        CHECK_NEAR(r.onsetSeconds, 0.1, 0.01);
        CHECK(r.seconds < budget + 10);
        scoreSum += r.score;
    }
    printf("mean score %.1f\n", scoreSum / benchmarkNotes().size());
    CHECK(scoreSum / benchmarkNotes().size() >= 90);
    // Cancel: stops at once with the best so far
    std::atomic<bool> cancel{true};
    RecreationSettings settings;
    settings.cancel = &cancel;
    RecreationResult r = recreateNote(benchmarkClip(benchmarkNotes()[1]), SR, settings);
    CHECK(r.ok && r.seconds < 5);
    // silence: refused
    AudioBuffer silence;
    silence.samples.assign(SR * 2, 0.f);
    CHECK(!recreateNote(silence, SR, RecreationSettings()).ok);
#ifdef __linux__
    if (argc > 0) CHECK(system(("EXBIT_NO_VULKAN=1 " + std::string(argv[0])).c_str()) == 0);
#endif
    TEST_MAIN_END();
}
