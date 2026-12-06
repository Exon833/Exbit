// The single-note recreation: listen, guess, refine (note_recreation.h).
#include "ai/recreate/note_recreation.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <mutex>

#include "ai/data/training_examples.h"
#include "ai/nn/cpu_threads.h"
#include "ai/recreate/cma_es.h"
#include "ai/recreate/patch_encoder.h"
#include "ai/recreate/similarity_batch.h"
#include "audio/scope.h"
#include "core/util.h"

namespace ai {

namespace {
constexpr double ONSET_LEVEL = 0.01, END_LEVEL = 0.003;  // of the peak: where the note starts, and where it has faded
constexpr int POPULATION = 16;
constexpr double STALL_IMPROVEMENT = 0.002;  // a smaller fall of the best distance over STALL_GENERATIONS: stalled
constexpr int STALL_GENERATIONS = 30;
constexpr int FRUITLESS_RESTARTS = 3;        // this many restarts in a row without gain: the best is as good as it gets
const double RESTART_STEPS[] = {0.06, 0.2, 0.03, 0.12};  // each restart's step, in turn: near the best, then wider
constexpr double WAVE_SEARCH_SHARE = 0.1;    // of the budget, the longest a first search with each wave may take
constexpr double GOOD_ENOUGH_SCORE = 99.5;
constexpr int FILTER_TAPS = 63;              // the low-pass before a higher rate is brought to the analysis rate…
constexpr double FILTER_CUTOFF_HZ = 10000;   // …(the target and the renders through the same one: alike, whatever it misses)

// the root-mean-square level
double rmsOf(const std::vector<float>& x) {
    double sum = 0;
    for (float v : x) sum += (double)v * v;
    return x.empty() ? 0 : std::sqrt(sum / (double)x.size());
}

// renders at the sound's own rate brought to the analysis rate as the sound was (the synth at another rate isn't quite
// the same: its reverb, its band-limiting), each brought to the target's RMS level (its gain kept), on the CPU's cores
std::vector<std::vector<float>> renderAll(const std::vector<std::vector<float>>& vectors, double pitch, double seconds, int renderRate,
                                          double targetRms, std::vector<double>& gains) {
    std::vector<std::vector<float>> sounds(vectors.size());
    gains.assign(vectors.size(), 1);
    nn::parallelFor(vectors.size(), [&](size_t begin, size_t end) {
        util::setThreadQuiet(true);
        for (size_t i = begin; i < end; i++) {
            sounds[i] = toAnalysisRate(renderSynthNoteMono(synthNoteFromVector(vectors[i], pitch), renderRate, seconds, LEAD_SECONDS),
                                       renderRate);
            sounds[i].resize((size_t)std::lround(seconds * ANALYSIS_RATE), 0.f);
            const double rms = rmsOf(sounds[i]);
            gains[i] = rms > 1e-9 ? targetRms / rms : 1;
            for (float& v : sounds[i]) v = (float)(v * gains[i]);
        }
        util::setThreadQuiet(false);
    }, 1);
    return sounds;
}
}  // namespace

// each output sample interpolated between the two input samples around it, each of those low-passed on its own (a
// Blackman-windowed sinc of FILTER_TAPS cut at FILTER_CUTOFF_HZ: only the samples needed are filtered)
std::vector<float> toAnalysisRate(const std::vector<float>& mono, int sampleRate) {
    if (sampleRate == ANALYSIS_RATE || sampleRate <= 0) return mono;
    const int middle = FILTER_TAPS / 2;
    const bool filter = sampleRate > ANALYSIS_RATE;
    std::vector<double> kernel((size_t)FILTER_TAPS);
    double sum = 0;
    for (int t = 0; t < FILTER_TAPS; t++) {
        const double x = t - middle, cutoff = FILTER_CUTOFF_HZ / sampleRate;
        const double sinc = x == 0 ? 2 * cutoff : std::sin(2 * M_PI * cutoff * x) / (M_PI * x);
        const double blackman = 0.42 - 0.5 * std::cos(2 * M_PI * t / (FILTER_TAPS - 1)) + 0.08 * std::cos(4 * M_PI * t / (FILTER_TAPS - 1));
        sum += kernel[(size_t)t] = sinc * blackman;
    }
    auto at = [&](int64_t i) {  // (the input low-passed at sample i)
        if (!filter) return i >= 0 && i < (int64_t)mono.size() ? (double)mono[(size_t)i] : 0.0;
        double acc = 0;
        for (int t = 0; t < FILTER_TAPS; t++) {
            const int64_t j = i + t - middle;
            if (j >= 0 && j < (int64_t)mono.size()) acc += kernel[(size_t)t] * mono[(size_t)j];
        }
        return acc / sum;
    };
    std::vector<float> out((size_t)((double)mono.size() * ANALYSIS_RATE / sampleRate));
    nn::parallelFor(out.size(), [&](size_t begin, size_t end) {
        for (size_t i = begin; i < end; i++) {
            const double position = (double)i * sampleRate / ANALYSIS_RATE;
            const int64_t whole = (int64_t)position;
            const double part = position - (double)whole;
            out[i] = (float)(at(whole) * (1 - part) + at(whole + 1) * part);
        }
    });
    return out;
}

// the channels mixed, then toAnalysisRate
std::vector<float> monoAtAnalysisRate(const AudioBuffer& audio, int sampleRate) {
    std::vector<float> mono((size_t)audio.frames());
    for (size_t i = 0; i < mono.size(); i++) mono[i] = 0.5f * (audio.frame((int64_t)i)[0] + audio.frame((int64_t)i)[1]);
    return toAnalysisRate(mono, sampleRate);
}

// listen, guess, refine (note_recreation.h)
RecreationResult recreateNote(const AudioBuffer& audio, int sampleRate, const RecreationSettings& settings) {
    static std::mutex oneAtATime;  // (two windows recreating: the second waits, as a GPU device is one thread's at a time)
    std::lock_guard<std::mutex> lock(oneAtATime);
    RecreationResult result;
    const auto started = std::chrono::steady_clock::now();
    auto elapsed = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count(); };
    auto report = [&](const char* stage, double bestScore) {
        if (settings.progress)
            settings.progress({std::min(1.0, elapsed() / std::max(0.1, settings.secondsBudget)), bestScore, result.evaluations, stage});
    };
    auto cancelled = [&] { return settings.cancel && settings.cancel->load(); };

    // 1. listen: mono at the analysis rate, the note's start and end, its pitch
    report("Listening", 0);
    std::vector<float> mono = monoAtAnalysisRate(audio, sampleRate);
    const int renderRate = std::clamp(sampleRate, ANALYSIS_RATE, 96000);  // (the renders at the sound's rate, as it was made)
    float peak = 0;
    for (float v : mono) peak = std::max(peak, std::fabs(v));
    if (peak < 1e-4f) return result.error = "The sound is silent", result;
    size_t onset = 0, end = mono.size();
    while (onset < mono.size() && std::fabs(mono[onset]) < peak * ONSET_LEVEL) onset++;
    while (end > onset && std::fabs(mono[end - 1]) < peak * END_LEVEL) end--;
    const size_t lead = (size_t)(LEAD_SECONDS * ANALYSIS_RATE), from = onset - std::min(onset, lead);
    end = std::min({mono.size(), end + (size_t)(0.02 * ANALYSIS_RATE), onset + (size_t)(MAX_TARGET_SECONDS * ANALYSIS_RATE)});
    result.onsetSeconds = (double)onset / ANALYSIS_RATE;
    result.target.assign(lead - (onset - from), 0.f);  // (a note at the very start: silence before it, as the renders have)
    result.target.insert(result.target.end(), mono.begin() + (long)from, mono.begin() + (long)end);
    const double seconds = (double)result.target.size() / ANALYSIS_RATE, targetRms = rmsOf(result.target);
    const size_t pitchFrom = std::min(result.target.size(), (size_t)(0.02 * ANALYSIS_RATE));
    const size_t pitchLength = std::min(result.target.size() - pitchFrom, (size_t)(0.3 * ANALYSIS_RATE));
    scope::Pitch heard = scope::detectPitch(result.target.data() + pitchFrom, pitchLength, ANALYSIS_RATE, 30, 2000);
    double pitch = 60;
    if (heard.hz > 0) pitch = 69 + 12 * std::log2(heard.hz / 440);
    else result.notes += "No clear pitch: played at C4. ";
    util::debugf("ai: recreating a note of %.2f s (onset %.3f s), pitch %.2f (%.1f Hz, clarity %.2f)\n", seconds,
                 result.onsetSeconds, pitch, heard.hz, heard.clarity);

    // 2. guess: the encoder (on the chosen device), then each wave with that guess
    gpu::Device* device = settings.useGpu ? gpu::Device::shared() : nullptr;
    if (settings.useGpu && !device) result.notes += "No GPU (" + gpu::unavailableReason() + "): running on the CPU. ";
    auto score = [&](const std::vector<std::vector<float>>& vectors, std::vector<double>& gains) {
        std::vector<std::vector<float>> sounds = renderAll(vectors, pitch, seconds, renderRate, targetRms, gains);
        std::vector<SimilarityParts> parts;
        try {
            parts = compareMany(result.target, sounds, ANALYSIS_RATE, device);
        } catch (const std::exception& e) {  // (the GPU failed: the CPU from now on)
            result.notes += std::string("The GPU failed (") + e.what() + "): running on the CPU. ";
            util::debugf("ai: %s: on the CPU from now on\n", e.what());
            device = nullptr;
            parts = compareMany(result.target, sounds, ANALYSIS_RATE, nullptr);
        }
        result.evaluations += (int)vectors.size();
        std::vector<double> distances;
        for (const SimilarityParts& p : parts) distances.push_back(p.distance());
        return distances;
    };
    report("Guessing", 0);
    std::vector<float> guess(NOTE_DIMENSIONS, 0.5f);
    std::string why;
    bool guessed = false;
    try {
        guessed = guessNoteVector(logMelFeatures(result.target), device, guess, why);
    } catch (const std::exception& e) {
        why = e.what();
    }
    if (!guessed) guess.assign(NOTE_DIMENSIONS, 0.5f), result.notes += "No first guess (" + why + "): searching from the middle. ";
    std::vector<std::vector<float>> starts;
    for (int wave = 0; wave < 4; wave++) {
        starts.push_back(guess);
        starts.back()[WAVE] = wave / 3.f;
    }
    starts.push_back(guess);
    std::vector<double> gains;
    std::vector<double> distances = score(starts, gains);
    result.guessScore = scoreForDistance(distances.back());
    size_t bestStart = (size_t)(std::min_element(distances.begin(), distances.end()) - distances.begin());
    std::vector<float> best = starts[bestStart];
    double bestDistance = distances[bestStart], bestGain = gains[bestStart];
    util::debugf("ai: first guess %s scores %.1f; from %s (%.1f)\n", guessed ? "(the encoder's)" : "(the middle)", result.guessScore,
                 describeNoteVector(best).c_str(), scoreForDistance(bestDistance));

    // 3. refine: CMA-ES over everything but the wave (a choice: each wave gets searches of its own). First each wave,
    // best first, for a share of the budget from the guess; then restarts from the best, until the budget is spent
    // or restarts no longer gain anything
    auto search = [&](const std::vector<float> from, double sigma, double until, uint32_t seed, bool unisonToo = false) {
        auto fixed = [&](int d) { return d == WAVE || (unisonToo && d == UNISON_VOICES); };  // (kept as `from` has them)
        std::vector<double> start;
        for (int d = 0; d < NOTE_DIMENSIONS; d++)
            if (!fixed(d)) start.push_back(from[(size_t)d]);
        CmaEs cma(start, sigma, POPULATION, seed);
        auto full = [&](const std::vector<double>& x) {  // (the fixed ones put back in)
            std::vector<float> v = from;
            for (int d = 0, i = 0; d < NOTE_DIMENSIONS; d++)
                if (!fixed(d)) v[(size_t)d] = (float)std::clamp(x[(size_t)i++], 0.0, 1.0);
            return v;
        };
        double found = 1e9;
        std::vector<double> history;  // the best distance of this search after each generation
        while (!cancelled() && elapsed() < until && scoreForDistance(bestDistance) < GOOD_ENOUGH_SCORE) {
            const std::vector<std::vector<double>>& points = cma.ask();
            std::vector<std::vector<float>> vectors;
            for (const auto& x : points) vectors.push_back(full(x));
            std::vector<double> costs = score(vectors, gains);
            for (size_t i = 0; i < costs.size(); i++) {
                found = std::min(found, costs[i]);
                if (costs[i] < bestDistance) bestDistance = costs[i], best = vectors[i], bestGain = gains[i];
                double outside = 0;  // (pulled back inside: points beyond the edges cost their distance from it)
                for (size_t d = 0; d < points[i].size(); d++) outside += std::pow(points[i][d] - std::clamp(points[i][d], 0.0, 1.0), 2);
                costs[i] += outside;
            }
            cma.tell(costs);
            history.push_back(found);
            report("Refining", scoreForDistance(bestDistance));
            if ((history.size() > STALL_GENERATIONS &&
                 history[history.size() - 1 - STALL_GENERATIONS] - found < STALL_IMPROVEMENT * (1 + found)) ||
                cma.sigma() < 1e-4)
                break;
        }
        util::debugf("ai: search (wave %.0f, unison %.0f%s, step %.2f): %zu generations, found %.4f; best %.4f (score %.1f), %d renders, %.1f s\n",
                     dimensionValue(WAVE, from[WAVE]), dimensionValue(UNISON_VOICES, from[UNISON_VOICES]), unisonToo ? " kept" : "", sigma,
                     history.size(), found, bestDistance, scoreForDistance(bestDistance),
                     result.evaluations, elapsed());
    };
    std::vector<size_t> waveOrder = {0, 1, 2, 3};
    std::sort(waveOrder.begin(), waveOrder.end(), [&](size_t a, size_t b) { return distances[a] < distances[b]; });
    const double share = settings.secondsBudget * WAVE_SEARCH_SHARE;
    for (size_t w : waveOrder) search(starts[w], guessed ? 0.12 : 0.3, elapsed() + share, settings.seed + (uint32_t)w);
    // (unison's voices are a count too: one fewer and one more than the best's, each tried with the rest searched)
    const std::vector<float> afterWaves = best;
    const double unisonStep = 1.0 / (noteDimensionInfo(UNISON_VOICES).highest - noteDimensionInfo(UNISON_VOICES).lowest);
    for (int change : {-1, 1}) {
        std::vector<float> from = afterWaves;
        from[UNISON_VOICES] = (float)(from[UNISON_VOICES] + change * unisonStep);
        if (from[UNISON_VOICES] >= -0.01f && from[UNISON_VOICES] <= 1.01f)
            search(from, 0.08, elapsed() + share, settings.seed + 5 + (uint32_t)(change + 1), true);
    }
    int fruitless = 0;
    for (int restart = 0; fruitless < FRUITLESS_RESTARTS && !cancelled() && elapsed() < settings.secondsBudget &&
                          scoreForDistance(bestDistance) < GOOD_ENOUGH_SCORE;
         restart++) {
        const double before = bestDistance;
        search(best, RESTART_STEPS[restart % 4], settings.secondsBudget, settings.seed + 10 + (uint32_t)restart);
        fruitless = before - bestDistance < STALL_IMPROVEMENT * (1 + bestDistance) ? fruitless + 1 : 0;
    }

    // the result
    result.ok = true;
    result.settings = best;
    result.note = synthNoteFromVector(best, pitch);
    result.gainDb = 20 * std::log10(std::max(1e-6, bestGain));
    std::vector<std::vector<float>> finalSounds = renderAll({best}, pitch, seconds, renderRate, targetRms, gains);
    result.recreation = finalSounds[0];
    result.score = compareSounds(result.target, result.recreation, ANALYSIS_RATE).score();
    result.device = device ? device->name() : "CPU";
    result.seconds = elapsed();
    util::debugf("ai: recreated on %s in %.1f s (%d renders): score %.1f (first guess %.1f), gain %+.1f dB: %s\n", result.device.c_str(),
                 result.seconds, result.evaluations, result.score, result.guessScore, result.gainDb, describeNoteVector(best).c_str());
    report("Done", result.score);
    return result;
}

}  // namespace ai
