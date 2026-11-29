// The built-in synth's effects chain (audio/synth/synth_effects.h): its controls' table, all Off a bit-exact
// passthrough, each effect changing the sound, the delay's synced echoes and ping-pong, the tail's length,
// the whole chain at its most for 5 s of noise, any frame count, the effects' Order (default: today's order, bit
// for bit; reversed; ties), the Filter FX, the 1.1.0 keys kept, how long 10 s of audio takes, and the real-time
// mode (prepareAll + update: the same sound as prepare, nothing allocated on the audio thread, clear(), ringing()).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <new>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "audio/synth/filter_unit.h"
#include "audio/synth/synth_effects.h"
#include "check.h"

using namespace subsynth;
using namespace subsynth::fx;

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"  // (GCC sees the replaced new's malloc meet delete's free)
#endif
// every operator new and delete counted while countAllocations is set (this program's replace the library's; aligned
// new is left out: nothing in the chain asks for it)
static std::atomic<bool> countAllocations{false};
static std::atomic<long> allocationsCounted{0};
void* operator new(std::size_t size) {
    if (countAllocations.load(std::memory_order_relaxed)) allocationsCounted++;
    if (void* memory = std::malloc(size ? size : 1)) return memory;
    throw std::bad_alloc();
}
void operator delete(void* memory) noexcept {
    if (memory && countAllocations.load(std::memory_order_relaxed)) allocationsCounted++;
    std::free(memory);
}
void operator delete(void* memory, std::size_t) noexcept { operator delete(memory); }

namespace {

// every control at its default (all Off)
std::vector<double> defaults() {
    std::vector<double> values(FX_PARAMS);
    for (int p = 0; p < FX_PARAMS; p++) values[p] = fxInfo(p).def;
    return values;
}

// a decaying 220 Hz saw burst (0.5 s), then silence, `seconds` long, the same on both sides
void sawBurst(int sampleRate, double seconds, std::vector<float>& left, std::vector<float>& right) {
    int frames = (int)(seconds * sampleRate);
    left.assign(frames, 0.0f);
    for (int i = 0; i < frames && i < sampleRate / 2; i++) {
        double phase = std::fmod(220.0 * i / sampleRate, 1.0);
        left[i] = (float)(0.5 * (2 * phase - 1) * std::exp(-6.0 * i / sampleRate));
    }
    right = left;
}

// the largest difference between two buffers (different lengths: infinity)
double maxDifference(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return INFINITY;
    double most = 0;
    for (size_t i = 0; i < a.size(); i++) most = std::max(most, (double)std::fabs(a[i] - b[i]));
    return most;
}

// every value finite and the loudest one's size
bool allFinite(const std::vector<float>& samples, double& peak) {
    peak = 0;
    for (float s : samples) {
        if (!std::isfinite(s)) return false;
        peak = std::max(peak, (double)std::fabs(s));
    }
    return true;
}

// the frame of the loudest value at or after `from`
size_t loudestFrom(const std::vector<float>& samples, size_t from) {
    size_t best = from;
    for (size_t i = from; i < samples.size(); i++)
        if (std::fabs(samples[i]) > std::fabs(samples[best])) best = i;
    return best;
}

// the energy of samples [centre - half, centre + half]
double energyAround(const std::vector<float>& samples, size_t centre, size_t half) {
    double sum = 0;
    for (size_t i = centre > half ? centre - half : 0; i <= centre + half && i < samples.size(); i++)
        sum += (double)samples[i] * samples[i];
    return sum;
}

// the table: keys, sections, defaults Off, nothing modulated, every default within its range, each effect's
// block from its On toggle to its Order (Int 1..9, defaults 1..9 in today's order)
void testTable() {
    std::set<std::string> keys;
    const char* sections[] = {"Distortion", "Compressor", "EQ",    "Chorus",   "Phaser",
                              "Flanger",    "Delay",      "Reverb", "Filter FX"};
    int sectionIndex = -1, toggles = 0, orders = 0;
    for (int p = 0; p < FX_PARAMS; p++) {
        const ParamInfo& info = fxInfo(p);
        std::string key = info.key;
        CHECK(key.rfind("fx_", 0) == 0);
        CHECK(keys.insert(key).second);
        CHECK(!info.mod);
        CHECK(info.def >= info.lo && info.def <= info.hi);
        if (info.kind == ParamInfo::Choice) CHECK((int)info.choices.size() == (int)(info.hi - info.lo) + 1);
        if (key.size() > 3 && key.compare(key.size() - 3, 3, "_on") == 0) {
            toggles++;
            CHECK(info.kind == ParamInfo::Toggle);
            CHECK(info.def == 0);
            sectionIndex++;  // (each effect starts with its On toggle, in chain order)
        }
        CHECK(sectionIndex >= 0 && sectionIndex < 9 && std::string(info.section) == sections[sectionIndex]);
        bool lastOfBlock = p == FX_PARAMS - 1 || std::string(fxInfo(p + 1).key).find("_on") != std::string::npos;
        bool isOrder = key.size() > 6 && key.compare(key.size() - 6, 6, "_order") == 0;
        CHECK(isOrder == lastOfBlock);
        if (isOrder) {
            orders++;
            CHECK(info.kind == ParamInfo::Int && info.lo == 1 && info.hi == 9 && info.def == sectionIndex + 1);
            CHECK(std::string(info.name) == "Order");
        }
    }
    CHECK(toggles == 9 && orders == 9);
    CHECK(std::string(fxInfo(FX_REVERB_MIX).key) == "fx_reverb_mix");
    CHECK(std::string(fxInfo(FX_DELAY_SYNC).choices[DELAY_FREE]) == "Free");
    CHECK((int)fxInfo(FX_FILTER_MODEL).choices.size() == FILTER_MODELS);
    for (int model = 0; model < FILTER_MODELS; model++)
        CHECK(std::string(fxInfo(FX_FILTER_MODEL).choices[model]) == filterModelName(model));
    std::vector<double> values = defaults();
    values[FX_DELAY_MIX] = NAN;
    values[FX_DELAY_FEEDBACK] = 1000;
    CHECK(fxValue(values.data(), FX_DELAY_MIX) == fxInfo(FX_DELAY_MIX).def);
    CHECK(fxValue(values.data(), FX_DELAY_FEEDBACK) == fxInfo(FX_DELAY_FEEDBACK).hi);
    CHECK(fxValue(nullptr, FX_REVERB_ON) == 0);
}

// the controls 1.1.0 saved (key, name, section, default): every one still there, the same (patches load the same)
void testOldKeysKept() {
    struct OldControl {
        const char *key, *name, *section;
        double def;
    };
    const OldControl OLD[] = {
        {"fx_distortion_on", "On", "Distortion", 0}, {"fx_distortion_type", "Type", "Distortion", 0},
        {"fx_distortion_drive", "Drive", "Distortion", 12}, {"fx_distortion_mix", "Mix", "Distortion", 100},
        {"fx_compressor_on", "On", "Compressor", 0}, {"fx_compressor_amount", "Amount", "Compressor", 50},
        {"fx_compressor_attack", "Attack", "Compressor", 8}, {"fx_compressor_release", "Release", "Compressor", 150},
        {"fx_compressor_gain", "Gain", "Compressor", 0}, {"fx_eq_on", "On", "EQ", 0},
        {"fx_eq_low_gain", "Low gain", "EQ", 0}, {"fx_eq_mid_freq", "Mid freq", "EQ", 1000},
        {"fx_eq_mid_gain", "Mid gain", "EQ", 0}, {"fx_eq_high_gain", "High gain", "EQ", 0},
        {"fx_chorus_on", "On", "Chorus", 0}, {"fx_chorus_rate", "Rate", "Chorus", 0.8},
        {"fx_chorus_depth", "Depth", "Chorus", 3}, {"fx_chorus_voices", "Voices", "Chorus", 2},
        {"fx_chorus_mix", "Mix", "Chorus", 50}, {"fx_phaser_on", "On", "Phaser", 0},
        {"fx_phaser_rate", "Rate", "Phaser", 0.5}, {"fx_phaser_depth", "Depth", "Phaser", 70},
        {"fx_phaser_feedback", "Feedback", "Phaser", 30}, {"fx_phaser_mix", "Mix", "Phaser", 100},
        {"fx_flanger_on", "On", "Flanger", 0}, {"fx_flanger_rate", "Rate", "Flanger", 0.25},
        {"fx_flanger_depth", "Depth", "Flanger", 70}, {"fx_flanger_feedback", "Feedback", "Flanger", 50},
        {"fx_flanger_mix", "Mix", "Flanger", 100}, {"fx_delay_on", "On", "Delay", 0},
        {"fx_delay_sync", "Time", "Delay", 2}, {"fx_delay_time", "Free time", "Delay", 250},
        {"fx_delay_feedback", "Feedback", "Delay", 40}, {"fx_delay_pingpong", "Ping-pong", "Delay", 0},
        {"fx_delay_mix", "Mix", "Delay", 25}, {"fx_reverb_on", "On", "Reverb", 0},
        {"fx_reverb_size", "Size", "Reverb", 60}, {"fx_reverb_damping", "Damping", "Reverb", 50},
        {"fx_reverb_predelay", "Pre-delay", "Reverb", 10}, {"fx_reverb_mix", "Mix", "Reverb", 25},
    };
    int found = 0;
    for (const OldControl& old : OLD)
        for (int p = 0; p < FX_PARAMS; p++)
            if (std::string(fxInfo(p).key) == old.key) {
                found++;
                CHECK(std::string(fxInfo(p).name) == old.name && std::string(fxInfo(p).section) == old.section);
                CHECK(fxInfo(p).def == old.def);
            }
    CHECK(found == 40);
}

// all Off: inactive, the sound untouched bit for bit
void testAllOffPassthrough() {
    std::vector<double> values = defaults();
    std::vector<float> left, right;
    sawBurst(48000, 1.0, left, right);
    std::vector<float> leftOut = left, rightOut = right;
    Chain chain;
    chain.prepare(values.data(), 48000, 0.5);
    CHECK(!chain.active());
    chain.process(leftOut.data(), rightOut.data(), (int)leftOut.size());
    CHECK(std::memcmp(left.data(), leftOut.data(), left.size() * sizeof(float)) == 0);
    CHECK(std::memcmp(right.data(), rightOut.data(), right.size() * sizeof(float)) == 0);
    std::vector<float> interleaved(2 * left.size());
    for (size_t i = 0; i < left.size(); i++) interleaved[2 * i] = left[i], interleaved[2 * i + 1] = right[i];
    std::vector<float> processed = processedStereo(values.data(), 48000, 0.5, interleaved);
    CHECK(processed == interleaved);
    CHECK(fxTailSeconds(values.data(), 0.5) == 0);
}

// one effect On (its defaults, then the extra values given) over the saw burst: changed, finite
void checkAloneChanges(int onParam, const char* what, std::vector<std::pair<int, double>> extra = {}) {
    std::vector<double> values = defaults();
    values[onParam] = 1;
    for (auto& [param, value] : extra) values[param] = value;
    std::vector<float> left, right;
    sawBurst(48000, 2.0, left, right);
    std::vector<float> leftOut = left, rightOut = right;
    Chain chain;
    chain.prepare(values.data(), 48000, 0.5);
    CHECK(chain.active());
    chain.process(leftOut.data(), rightOut.data(), (int)leftOut.size());
    double peakLeft = 0, peakRight = 0;
    bool finite = allFinite(leftOut, peakLeft) && allFinite(rightOut, peakRight);
    double change = std::max(maxDifference(left, leftOut), maxDifference(right, rightOut));
    printf("  %-22s alone: largest change %.4f, peak %.3f\n", what, change, std::max(peakLeft, peakRight));
    CHECK(finite);
    CHECK(change > 1e-3);
    CHECK(fxTailSeconds(values.data(), 0.5) > 0);
}

// every effect alone (and every distortion type) changes the sound
void testEachEffectAlone() {
    for (int p = 0; p < FX_PARAMS; p++)
        if (fxInfo(p).kind == ParamInfo::Toggle && std::string(fxInfo(p).key).find("_on") != std::string::npos)
            checkAloneChanges(p, fxInfo(p).section, {{FX_EQ_LOW_GAIN, 6}});  // (a flat EQ: nothing to change)
    for (int type = SOFT_CLIP; type <= DOWNSAMPLE; type++)
        checkAloneChanges(FX_DISTORTION_ON, fxInfo(FX_DISTORTION_TYPE).choices[type], {{FX_DISTORTION_TYPE, type}});
    checkAloneChanges(FX_DELAY_ON, "Delay (free, ping-pong)",
                      {{FX_DELAY_SYNC, DELAY_FREE}, {FX_DELAY_TIME, 120}, {FX_DELAY_PINGPONG, 1}});
}

// the tail: 0 Off, longer with more delay feedback and a bigger reverb, never past 30 s
void testTail() {
    std::vector<double> values = defaults();
    values[FX_DELAY_ON] = 1;
    values[FX_DELAY_FEEDBACK] = 0;
    double noFeedback = fxTailSeconds(values.data(), 0.5);
    values[FX_DELAY_FEEDBACK] = 80;
    double feedback = fxTailSeconds(values.data(), 0.5);
    values[FX_DELAY_FEEDBACK] = 95;
    values[FX_DELAY_SYNC] = DELAY_FREE;
    values[FX_DELAY_TIME] = 2000;
    double longest = fxTailSeconds(values.data(), 0.5);
    printf("  tail: delay feedback 0 %.2f s, 80 %% %.2f s, 95 %% of 2 s %.2f s\n", noFeedback, feedback, longest);
    CHECK(noFeedback > 0 && feedback > noFeedback);
    CHECK(longest <= 30);
    values = defaults();
    values[FX_REVERB_ON] = 1;
    values[FX_REVERB_SIZE] = 10;
    double smallRoom = fxTailSeconds(values.data(), 0.5);
    values[FX_REVERB_SIZE] = 95;
    double bigRoom = fxTailSeconds(values.data(), 0.5);
    printf("  tail: reverb size 10 %% %.2f s, 95 %% %.2f s\n", smallRoom, bigRoom);
    CHECK(smallRoom > 0 && bigRoom > smallRoom);
}

// an impulse through the delay alone (mix 100 %, no feedback): its echo at the synced time
void checkEcho(int syncChoice, double beats, double beatSeconds, double freeMs = 250) {
    const int sampleRate = 48000;
    std::vector<double> values = defaults();
    values[FX_DELAY_ON] = 1, values[FX_DELAY_MIX] = 100, values[FX_DELAY_FEEDBACK] = 0;
    values[FX_DELAY_SYNC] = syncChoice, values[FX_DELAY_TIME] = freeMs;
    std::vector<float> left(sampleRate * 3, 0.0f), right(left.size(), 0.0f);
    left[0] = right[0] = 1;
    Chain chain;
    chain.prepare(values.data(), sampleRate, beatSeconds);
    chain.process(left.data(), right.data(), (int)left.size());
    double expectedSeconds = syncChoice == DELAY_FREE ? freeMs / 1000 : beats * beatSeconds;
    size_t expected = (size_t)std::llround(expectedSeconds * sampleRate), found = loudestFrom(left, 0);
    printf("  echo (%s at a beat of %.3f s): frame %zu, expected %zu\n", fxInfo(FX_DELAY_SYNC).choices[syncChoice],
           beatSeconds, found, expected);
    CHECK(found + 3 >= expected && found <= expected + 3);
    CHECK(std::fabs(left[expected / 2]) < 1e-6);  // (nothing before it: the dry sound is gone)
}

// the delay's echoes come at the synced lengths
void testDelaySync() {
    checkEcho(4, 1.0, 0.25);    // 1/4
    checkEcho(2, 0.5, 0.5);     // 1/8
    checkEcho(3, 0.75, 0.4);    // dotted 1/8
    checkEcho(0, 0.25, 0.6);    // 1/16
    checkEcho(DELAY_FREE, 0, 0.5, 333);
}

// ping-pong: echo 1 on the left, 2 on the right, 3 on the left
void testPingPong() {
    const int sampleRate = 48000;
    const double beatSeconds = 0.4;
    std::vector<double> values = defaults();
    values[FX_DELAY_ON] = 1, values[FX_DELAY_MIX] = 100, values[FX_DELAY_FEEDBACK] = 60, values[FX_DELAY_PINGPONG] = 1;
    values[FX_DELAY_SYNC] = 4;  // 1/4: 0.4 s
    std::vector<float> left(sampleRate * 2, 0.0f), right(left.size(), 0.0f);
    left[0] = right[0] = 1;
    Chain chain;
    chain.prepare(values.data(), sampleRate, beatSeconds);
    chain.process(left.data(), right.data(), (int)left.size());
    size_t echo = (size_t)(beatSeconds * sampleRate), half = 200;
    for (int k = 1; k <= 3; k++) {
        double leftEnergy = energyAround(left, k * echo, half), rightEnergy = energyAround(right, k * echo, half);
        printf("  ping-pong echo %d: left %.3g, right %.3g\n", k, leftEnergy, rightEnergy);
        if (k % 2) CHECK(leftEnergy > 100 * rightEnergy && leftEnergy > 1e-4);
        else CHECK(rightEnergy > 100 * leftEnergy && rightEnergy > 1e-4);
    }
}

// every control at its highest (every effect On), 5 s of loud noise: finite, bounded, not growing
void testWholeChainAtMost(int sampleRate) {
    std::vector<double> values(FX_PARAMS);
    for (int p = 0; p < FX_PARAMS; p++) values[p] = fxInfo(p).hi;
    std::mt19937 random(7);
    std::uniform_real_distribution<float> noise(-1.0f, 1.0f);
    std::vector<float> left(sampleRate * 5), right(left.size());
    for (size_t i = 0; i < left.size(); i++) left[i] = noise(random), right[i] = noise(random);
    Chain chain;
    chain.prepare(values.data(), sampleRate, 0.5);
    chain.process(left.data(), right.data(), (int)left.size());
    double peakLeft = 0, peakRight = 0;
    bool finite = allFinite(left, peakLeft) && allFinite(right, peakRight);
    // (the 2 s delay lets nothing out before 2 s, its second echo joins at 4 s and the 98 % reverb keeps filling:
    // it grows, about 2× at 96 kHz; feedback running away would grow far more)
    double secondRms = std::sqrt(energyAround(left, sampleRate * 7 / 2, sampleRate / 2) / sampleRate);
    double lastRms = std::sqrt(energyAround(left, sampleRate * 9 / 2, sampleRate / 2 - 1) / sampleRate);
    printf("  everything at its most, %d Hz: peak %.2f, rms 3-4 s %.3f, 4-5 s %.3f\n", sampleRate,
           std::max(peakLeft, peakRight), secondRms, lastRms);
    CHECK(finite);
    CHECK(std::max(peakLeft, peakRight) < 1000);
    CHECK(secondRms > 0.01 && lastRms < 4 * secondRms);
}

// any frame count: pieces of 1, 17, 4096 and 100000 frames sound as one call does (the compressor follows
// its level in 16-frame steps from each call's start, so it is only checked to stay finite in pieces)
void testFrameCounts() {
    const int sampleRate = 44100;
    for (bool withCompressor : {false, true}) {
        std::vector<double> values = defaults();
        for (int p = 0; p < FX_PARAMS; p++)
            if (fxInfo(p).kind == ParamInfo::Toggle && std::string(fxInfo(p).key).find("_on") != std::string::npos)
                values[p] = 1;
        values[FX_COMPRESSOR_ON] = withCompressor;
        std::vector<float> left, right;
        sawBurst(sampleRate, 250000.0 / sampleRate, left, right);
        std::vector<float> wholeLeft = left, wholeRight = right;
        Chain whole;
        whole.prepare(values.data(), sampleRate, 0.5);
        whole.process(wholeLeft.data(), wholeRight.data(), (int)wholeLeft.size());
        for (int piece : {1, 17, 4096, 100000}) {
            std::vector<float> pieceLeft = left, pieceRight = right;
            Chain chain;
            chain.prepare(values.data(), sampleRate, 0.5);
            for (int done = 0; done < (int)pieceLeft.size(); done += piece)
                chain.process(pieceLeft.data() + done, pieceRight.data() + done,
                              std::min(piece, (int)pieceLeft.size() - done));
            double peak;
            CHECK(allFinite(pieceLeft, peak) && allFinite(pieceRight, peak));
            double difference = std::max(maxDifference(pieceLeft, wholeLeft), maxDifference(pieceRight, wholeRight));
            printf("  pieces of %6d frames%s: largest difference from one call %.3g\n", piece,
                   withCompressor ? " (compressor too)" : "", difference);
            if (!withCompressor) CHECK(difference < 1e-5);
        }
        Chain empty;
        empty.prepare(values.data(), sampleRate, 0.5);
        empty.process(left.data(), right.data(), 0);  // (nothing: no harm)
    }
}

// a not-finite input value does not poison the chain
void testNotFiniteInput() {
    std::vector<double> values = defaults();
    for (int p = 0; p < FX_PARAMS; p++)
        if (fxInfo(p).kind == ParamInfo::Toggle && std::string(fxInfo(p).key).find("_on") != std::string::npos)
            values[p] = 1;
    std::vector<float> left, right;
    sawBurst(48000, 1.0, left, right);
    left[100] = NAN, right[200] = INFINITY;
    Chain chain;
    chain.prepare(values.data(), 48000, 0.5);
    chain.process(left.data(), right.data(), (int)left.size());
    double peak;
    CHECK(allFinite(left, peak) && allFinite(right, peak));
}

// each effect's On toggle and Order control, in today's chain order
const int ON_AND_ORDER[][2] = {{FX_DISTORTION_ON, FX_DISTORTION_ORDER}, {FX_COMPRESSOR_ON, FX_COMPRESSOR_ORDER},
                               {FX_EQ_ON, FX_EQ_ORDER},                 {FX_CHORUS_ON, FX_CHORUS_ORDER},
                               {FX_PHASER_ON, FX_PHASER_ORDER},         {FX_FLANGER_ON, FX_FLANGER_ORDER},
                               {FX_DELAY_ON, FX_DELAY_ORDER},           {FX_REVERB_ON, FX_REVERB_ORDER},
                               {FX_FILTER_ON, FX_FILTER_ORDER}};

// the values given through the chain (every effect named On, the rest Off)
void throughChain(std::vector<double> values, const std::vector<int>& onParams, std::vector<float>& left,
                  std::vector<float>& right) {
    for (int onParam : onParams) values[onParam] = 1;
    Chain chain;
    chain.prepare(values.data(), 48000, 0.5);
    chain.process(left.data(), right.data(), (int)left.size());
}

// the effects named, one chain each, run one after another in the order given: the chain as it used to be built
void throughOneByOne(const std::vector<double>& values, const std::vector<int>& onParams, std::vector<float>& left,
                     std::vector<float>& right) {
    for (int onParam : onParams) throughChain(values, {onParam}, left, right);
}

// a saw burst with a little noise on both sides (two seconds)
void testSignal(std::vector<float>& left, std::vector<float>& right) {
    sawBurst(48000, 2.0, left, right);
    std::mt19937 random(3);
    std::uniform_real_distribution<float> noise(-0.05f, 0.05f);
    for (size_t i = 0; i < left.size(); i++) left[i] += noise(random), right[i] = left[i] + noise(random);
}

// the default orders: today's chain, bit for bit; all orders equal: the same (ties keep today's order)
void testDefaultOrder() {
    std::vector<int> all;
    for (auto& pair : ON_AND_ORDER) all.push_back(pair[0]);
    std::vector<double> values = defaults();
    values[FX_EQ_LOW_GAIN] = 6;
    std::vector<float> left, right;
    testSignal(left, right);
    std::vector<float> oldLeft = left, oldRight = right, newLeft = left, newRight = right;
    throughOneByOne(values, all, oldLeft, oldRight);
    throughChain(values, all, newLeft, newRight);
    printf("  default orders: largest difference from today's order %.3g\n",
           std::max(maxDifference(oldLeft, newLeft), maxDifference(oldRight, newRight)));
    CHECK(oldLeft == newLeft && oldRight == newRight);
    for (auto& pair : ON_AND_ORDER) values[pair[1]] = 5;
    std::vector<float> tiedLeft = left, tiedRight = right;
    throughChain(values, all, tiedLeft, tiedRight);
    CHECK(tiedLeft == oldLeft && tiedRight == oldRight);
}

// the reverb before the distortion: as the two run one after the other in that order, unlike the default, finite;
// both on Order 1: a tie, today's order (distortion first)
void testReorder() {
    std::vector<double> values = defaults();
    values[FX_DISTORTION_DRIVE] = 30, values[FX_REVERB_MIX] = 60;
    std::vector<float> left, right;
    testSignal(left, right);
    std::vector<float> defaultLeft = left, defaultRight = right;
    throughChain(values, {FX_DISTORTION_ON, FX_REVERB_ON}, defaultLeft, defaultRight);
    std::vector<double> reversed = values;
    reversed[FX_REVERB_ORDER] = 1, reversed[FX_DISTORTION_ORDER] = 9;
    std::vector<float> reversedLeft = left, reversedRight = right, expectedLeft = left, expectedRight = right;
    throughChain(reversed, {FX_DISTORTION_ON, FX_REVERB_ON}, reversedLeft, reversedRight);
    throughOneByOne(values, {FX_REVERB_ON, FX_DISTORTION_ON}, expectedLeft, expectedRight);
    double peak, change = std::max(maxDifference(defaultLeft, reversedLeft), maxDifference(defaultRight, reversedRight));
    printf("  reverb before distortion: largest change from the default order %.4f\n", change);
    CHECK(allFinite(reversedLeft, peak) && allFinite(reversedRight, peak));
    CHECK(change > 0.01);
    CHECK(reversedLeft == expectedLeft && reversedRight == expectedRight);
    std::vector<double> tied = values;
    tied[FX_REVERB_ORDER] = 1, tied[FX_DISTORTION_ORDER] = 1;
    std::vector<float> tiedLeft = left, tiedRight = right;
    throughChain(tied, {FX_DISTORTION_ON, FX_REVERB_ON}, tiedLeft, tiedRight);
    CHECK(tiedLeft == defaultLeft && tiedRight == defaultRight);
}

// a sine's level (rms) after the Filter FX alone, from 0.5 s on
double filteredSineRms(double hz, std::vector<std::pair<int, double>> settings) {
    std::vector<double> values = defaults();
    for (auto& [param, value] : settings) values[param] = value;
    std::vector<float> left(48000), right;
    for (size_t i = 0; i < left.size(); i++) left[i] = (float)(0.5 * std::sin(2 * M_PI * hz * i / 48000));
    right = left;
    throughChain(values, {FX_FILTER_ON}, left, right);
    return std::sqrt(energyAround(left, 36000, 12000) / 24001);
}

// the Filter FX: a low-pass at 500 Hz takes out 5 kHz and keeps 100 Hz; every model and type finite at full
// resonance and drive; mix 0 the dry sound, bit for bit; a resonant comb's tail longer than 0.2 s
void testFilterEffect() {
    double sineRms = 0.5 / std::sqrt(2.0);
    double high = filteredSineRms(5000, {{FX_FILTER_CUTOFF, 500}}), low = filteredSineRms(100, {{FX_FILTER_CUTOFF, 500}});
    printf("  filter fx low-pass 500 Hz: 5 kHz at %.1f dB, 100 Hz at %.1f dB\n", 20 * std::log10(high / sineRms),
           20 * std::log10(low / sineRms));
    CHECK(high < 0.02 * sineRms);
    CHECK(low > 0.6 * sineRms);  // (the Digital model keeps 1 / (1 + 1.5 · resonance) of the pass band: -3.2 dB)
    for (int model = 0; model < FILTER_MODELS; model++)
        for (int type = 0; type < 4; type++) {
            std::vector<double> values = defaults();
            values[FX_FILTER_MODEL] = model, values[FX_FILTER_TYPE] = type, values[FX_FILTER_RESONANCE] = 100;
            values[FX_FILTER_DRIVE] = 100, values[FX_FILTER_MORPH] = 50, values[FX_FILTER_CUTOFF] = 300;
            std::vector<float> left, right;
            testSignal(left, right);
            throughChain(values, {FX_FILTER_ON}, left, right);
            double peakLeft = 0, peakRight = 0;
            bool finite = allFinite(left, peakLeft) && allFinite(right, peakRight);
            if (type == 0) printf("  filter fx %-8s at full resonance and drive: peak %.2f\n", filterModelName(model),
                                  std::max(peakLeft, peakRight));
            CHECK(finite && std::max(peakLeft, peakRight) < 100);
        }
    std::vector<double> values = defaults();
    values[FX_FILTER_MIX] = 0;
    std::vector<float> left, right;
    testSignal(left, right);
    std::vector<float> dryLeft = left, dryRight = right;
    throughChain(values, {FX_FILTER_ON}, left, right);
    CHECK(left == dryLeft && right == dryRight);
    values = defaults();
    values[FX_FILTER_ON] = 1;
    double plain = fxTailSeconds(values.data(), 0.5);
    values[FX_FILTER_MODEL] = COMB, values[FX_FILTER_RESONANCE] = 100, values[FX_FILTER_CUTOFF] = 50;
    double comb = fxTailSeconds(values.data(), 0.5);
    printf("  filter fx tail: %.2f s, a full-resonance comb at 50 Hz %.2f s\n", plain, comb);
    CHECK(plain == 0.2 && comb > 1 && comb <= 30);
}

// how long the whole chain (every effect On, defaults) takes over 10 s of stereo audio
void testTiming() {
    for (int sampleRate : {48000, 96000}) {
        std::vector<double> values = defaults();
        for (int p = 0; p < FX_PARAMS; p++)
            if (fxInfo(p).kind == ParamInfo::Toggle && std::string(fxInfo(p).key).find("_on") != std::string::npos)
                values[p] = 1;
        std::vector<float> left, right;
        sawBurst(sampleRate, 10.0, left, right);
        for (size_t i = 0; i < left.size(); i++) left[i] += 0.1f * (float)std::sin(i * 0.01), right[i] = left[i];
        auto begin = std::chrono::steady_clock::now();
        Chain chain;
        chain.prepare(values.data(), sampleRate, 0.5);
        chain.process(left.data(), right.data(), (int)left.size());
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
        printf("  timing: the whole chain over 10 s of stereo at %d Hz: %.1f ms (%.0fx real time)\n", sampleRate, ms,
               10000.0 / ms);
        CHECK(ms < 10000);
    }
}


// the controls of test set `config`: 0 every effect On at its defaults, 1 every control at its highest, else every
// control at random with some effects On (6..11: also the distortion On, of type config - 6)
std::vector<double> configValues(int config, std::mt19937& random) {
    std::vector<double> values = defaults();
    for (int p = 0; p < FX_PARAMS; p++) {
        const ParamInfo& info = fxInfo(p);
        if (config == 1) values[p] = info.hi;
        else if (config >= 2) values[p] = std::uniform_real_distribution<double>(info.lo, info.hi)(random);
    }
    for (auto& pair : ON_AND_ORDER)
        if (config == 0 || config >= 2) values[pair[0]] = config == 0 || (config + pair[0]) % 3 != 0;
    if (config >= 6) values[FX_DISTORTION_ON] = 1, values[FX_DISTORTION_TYPE] = config - 6;
    return values;
}

// prepareAll, then update before every block of 512: bit for bit what prepare gives, at 48 and 96 kHz
void testRealtimeMatchesPrepare() {
    std::mt19937 random(11);
    int same = 0;
    for (int config = 0; config < 12; config++) {
        std::vector<double> values = configValues(config, random);
        int sampleRate = config % 2 ? 96000 : 48000;
        std::vector<float> left, right;
        testSignal(left, right);
        std::vector<float> liveLeft = left, liveRight = right;
        Chain offline, live;
        offline.prepare(values.data(), sampleRate, 0.4);
        live.prepareAll(sampleRate, 512);
        for (int done = 0; done < (int)left.size(); done += 512) {
            int count = std::min(512, (int)left.size() - done);
            offline.process(left.data() + done, right.data() + done, count);
            live.update(values.data(), 0.4);
            live.process(liveLeft.data() + done, liveRight.data() + done, count);
        }
        bool identical = left == liveLeft && right == liveRight;
        if (!identical) printf("  real time differs from prepare in set %d: largest %.3g\n", config,
                               std::max(maxDifference(left, liveLeft), maxDifference(right, liveRight)));
        same += identical;
        CHECK(identical);
    }
    printf("  real time (prepareAll + update) as prepare, bit for bit: %d of 12 sets\n", same);
}

// prepareAll, then 10 s in blocks of 256 with every control (On toggles, Orders, types, the filter's model) set at
// random before each block (the last 5 s every effect On), clear() now and then and ringing() each block: nothing
// allocated or freed in update, process, clear or ringing; every sample finite
void testRealtimeAllocatesNothing() {
    const int sampleRate = 48000, block = 256;
    std::mt19937 random(5);
    std::uniform_real_distribution<float> noise(-0.5f, 0.5f);
    Chain chain;
    allocationsCounted = 0;
    countAllocations = true;
    chain.prepareAll(sampleRate, block);
    countAllocations = false;
    CHECK(allocationsCounted > 0);  // (the counting works: prepareAll allocates)
    std::vector<double> values(FX_PARAMS);
    std::vector<float> left(block), right(block);
    bool finite = true;
    double peak = 0;
    int ringingBlocks = 0, blocks = 0;
    allocationsCounted = 0;
    for (int done = 0; done < sampleRate * 10; done += block, blocks++) {
        for (int p = 0; p < FX_PARAMS; p++)
            values[p] = std::uniform_real_distribution<double>(fxInfo(p).lo, fxInfo(p).hi)(random);
        if (done >= sampleRate * 5)
            for (auto& pair : ON_AND_ORDER) values[pair[0]] = 1;
        for (int i = 0; i < block; i++) left[i] = noise(random), right[i] = noise(random);
        countAllocations = true;
        chain.update(values.data(), 0.2 + blocks % 7 * 0.1);
        chain.process(left.data(), right.data(), block);
        if (blocks % 100 == 99) chain.clear();
        ringingBlocks += chain.ringing();
        countAllocations = false;
        double blockPeak = 0;
        finite = allFinite(left, blockPeak) && allFinite(right, blockPeak) && finite;
        peak = std::max(peak, blockPeak);
    }
    printf("  real time, every control at random each block for 10 s: %ld allocations, peak %.2f, ringing in %d of "
           "%d blocks\n", allocationsCounted.load(), peak, ringingBlocks, blocks);
    CHECK(allocationsCounted == 0);
    CHECK(finite && peak < 1000);
    CHECK(ringingBlocks > blocks / 2);
}

// ringing(): never with every effect Off; after sound, until the tail's seconds of silence (fxTailSeconds) have
// passed; clear(): the delay's and reverb's tails silenced at once, not ringing; an effect switched Off and On again
// starts from silence
void testClearAndRinging() {
    const int sampleRate = 48000, block = 512;
    std::vector<double> values = defaults();
    Chain chain;
    chain.prepareAll(sampleRate, block);
    std::vector<float> left(block), right(block);
    // `blocks` blocks of a sine (sound) or of silence through the chain: the last block's peak
    auto run = [&](int blocks, bool sound) {
        double peak = 0;
        for (int b = 0; b < blocks; b++) {
            for (int i = 0; i < block; i++) left[i] = right[i] = sound ? (float)(0.5 * std::sin(i * 0.05)) : 0.0f;
            chain.update(values.data(), 0.5);
            chain.process(left.data(), right.data(), block);
            allFinite(left, peak);
        }
        return peak;
    };
    run(10, true);
    CHECK(!chain.ringing() && !chain.active());
    values[FX_DELAY_ON] = values[FX_REVERB_ON] = 1, values[FX_DELAY_FEEDBACK] = 80;
    run(20, true);
    CHECK(chain.ringing() && chain.active());
    double tailPeak = run(10, false);
    CHECK(tailPeak > 1e-3 && chain.ringing());
    chain.clear();
    CHECK(!chain.ringing());
    double clearedPeak = run(1, false);
    printf("  clear(): the tail's peak %.4f before, %.3g after\n", tailPeak, clearedPeak);
    CHECK(clearedPeak < 1e-9);
    run(20, true);
    int tailBlocks = (int)std::ceil(fxTailSeconds(values.data(), 0.5) * sampleRate / block);
    run(tailBlocks - 2, false);
    CHECK(chain.ringing());
    run(3, false);
    CHECK(!chain.ringing());
    printf("  ringing(): %d blocks of silence (fxTailSeconds %.2f s)\n", tailBlocks, fxTailSeconds(values.data(), 0.5));
    run(20, true);
    values[FX_DELAY_ON] = values[FX_REVERB_ON] = 0;
    run(1, false);
    CHECK(!chain.ringing());
    values[FX_DELAY_ON] = values[FX_REVERB_ON] = 1;
    CHECK(run(1, false) < 1e-9);
    Chain unprepared;  // (update and process before prepareAll: nothing, no harm)
    unprepared.update(values.data(), 0.5);
    unprepared.process(left.data(), right.data(), block);
    unprepared.clear();
    CHECK(!unprepared.active() && !unprepared.ringing());
}

}  // namespace

int main() {
    testTable();
    testOldKeysKept();
    testAllOffPassthrough();
    testEachEffectAlone();
    testTail();
    testDelaySync();
    testPingPong();
    testWholeChainAtMost(44100);
    testWholeChainAtMost(96000);
    testFrameCounts();
    testNotFiniteInput();
    testDefaultOrder();
    testReorder();
    testFilterEffect();
    testTiming();
    testRealtimeMatchesPrepare();
    testRealtimeAllocatesNothing();
    testClearAndRinging();
    TEST_MAIN_END();
}
