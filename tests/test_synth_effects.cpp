// The built-in synth's effects chain (audio/synth/synth_effects.h): its controls' table, all Off a bit-exact
// passthrough, each effect changing the sound, the delay's synced echoes and ping-pong, the tail's length,
// the whole chain at its most for 5 s of noise, any frame count, and how long 10 s of audio takes.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "audio/synth/synth_effects.h"
#include "check.h"

using namespace subsynth;
using namespace subsynth::fx;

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

// the table: keys, sections, defaults Off, nothing modulated, every default within its range
void testTable() {
    std::set<std::string> keys;
    const char* sections[] = {"Distortion", "Compressor", "EQ", "Chorus", "Phaser", "Flanger", "Delay", "Reverb"};
    int sectionIndex = -1, toggles = 0;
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
        CHECK(sectionIndex >= 0 && sectionIndex < 8 && std::string(info.section) == sections[sectionIndex]);
    }
    CHECK(toggles == 8);
    CHECK(std::string(fxInfo(FX_REVERB_MIX).key) == "fx_reverb_mix");
    CHECK(std::string(fxInfo(FX_DELAY_SYNC).choices[DELAY_FREE]) == "Free");
    std::vector<double> values = defaults();
    values[FX_DELAY_MIX] = NAN;
    values[FX_DELAY_FEEDBACK] = 1000;
    CHECK(fxValue(values.data(), FX_DELAY_MIX) == fxInfo(FX_DELAY_MIX).def);
    CHECK(fxValue(values.data(), FX_DELAY_FEEDBACK) == fxInfo(FX_DELAY_FEEDBACK).hi);
    CHECK(fxValue(nullptr, FX_REVERB_ON) == 0);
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

}  // namespace

int main() {
    testTable();
    testAllOffPassthrough();
    testEachEffectAlone();
    testTail();
    testDelaySync();
    testPingPong();
    testWholeChainAtMost(44100);
    testWholeChainAtMost(96000);
    testFrameCounts();
    testNotFiniteInput();
    testTiming();
    TEST_MAIN_END();
}
