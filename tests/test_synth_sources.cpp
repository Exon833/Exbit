// The built-in synth's sound sources (audio/synth/custom_wavetable.h, sample_oscillator.h): wavetables made from a
// sound (pitched: phase-aligned single cycles; unpitched: fixed slices) or from two drawn cycles, saved and read back,
// sanitised; and the sample oscillator's mipmapped, cubic, looping / bouncing playback at any rate, always finite.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <limits>
#include <random>
#include <vector>

#include "audio/synth/custom_wavetable.h"
#include "audio/synth/sample_oscillator.h"
#include "check.h"
#include "model/model.h"

using namespace subsynth;

namespace {
constexpr double PI = 3.14159265358979323846;

// the level of frequency `hz` in `signal` (a single-bin DFT with a Hann window), 1 for a full-scale sine
double levelAt(const std::vector<float>& signal, double hz, int sampleRate) {
    std::complex<double> sum = 0;
    double windowSum = 0;
    for (size_t i = 0; i < signal.size(); i++) {
        double window = 0.5 - 0.5 * std::cos(2 * PI * i / (signal.size() - 1));
        sum += window * (double)signal[i] * std::polar(1.0, -2 * PI * hz * i / sampleRate);
        windowSum += window;
    }
    return 2 * std::abs(sum) / windowSum;
}

// every value finite
bool allFinite(const std::vector<float>& values) {
    return std::all_of(values.begin(), values.end(), [](float v) { return std::isfinite(v); });
}

// how much of a spectrum's energy is in harmonic 1
double fundamentalShare(const wavetable::Spectrum& spectrum) {
    double total = 0;
    for (size_t k = 1; k < spectrum.size(); k++) total += std::norm(spectrum[k]);
    return total > 0 ? std::norm(spectrum[1]) / total : 0;
}

// a clip holding stereo (or the same in both sides) audio
ClipPtr clipOf(const std::vector<float>& left, const std::vector<float>& right, int sampleRate) {
    auto buffer = std::make_shared<AudioBuffer>();
    for (size_t i = 0; i < left.size(); i++) {
        buffer->samples.push_back(left[i]);
        buffer->samples.push_back(right[i]);
    }
    auto clip = std::make_shared<Clip>();
    clip->source = buffer;
    clip->sourceSr = sampleRate;
    return clip;
}

// a sine of `hz` lasting `frames` frames
std::vector<float> sine(double hz, int frames, int sampleRate) {
    std::vector<float> out((size_t)frames);
    for (int i = 0; i < frames; i++) out[(size_t)i] = (float)std::sin(2 * PI * hz * i / sampleRate);
    return out;
}

// n frames of the player's output (left side)
std::vector<float> play(SamplePlayer& player, const SampleSource& source, double rate, bool loop, bool bounce, int n) {
    std::vector<float> left((size_t)n, 0.0f), right((size_t)n, 0.0f);
    player.render(source, rate, loop, bounce, 1.0f, 1.0f, left.data(), right.data(), n);
    return left;
}

void testSineSound() {
    std::vector<float> sound = sine(220, 44100, 44100);
    CustomTable table;
    std::string error;
    CHECK(customTableFromSound(sound, 44100, 16, table, error));
    CHECK(error.empty());
    CHECK(table.frames.size() == 16);
    CHECK(table.spectra.size() == 16);
    double period = soundPeriod(sound, 44100);
    CHECK_NEAR(period, 44100.0 / 220, 0.05);
    for (const auto& spectrum : table.spectra) CHECK(fundamentalShare(spectrum) > 0.99);
    // phase-aligned: every frame starts at the same point of the cycle (frames nearly equal)
    double largestDifference = 0;
    for (size_t f = 1; f < table.frames.size(); f++)
        for (int i = 0; i < CUSTOM_FRAME_POINTS; i++)
            largestDifference = std::max(largestDifference,
                                         (double)std::fabs(table.frames[f][(size_t)i] - table.frames[0][(size_t)i]));
    printf("sine table: period %.3f, largest frame difference %.4f\n", period, largestDifference);
    CHECK(largestDifference < 0.05);
}

void testSweepSound() {
    // a saw morphing into a square over 2 s at 110 Hz (band-limited additive)
    const int sampleRate = 44100, frames = 2 * sampleRate;
    std::vector<float> sound((size_t)frames);
    for (int i = 0; i < frames; i++) {
        double mix = (double)i / frames, sum = 0;
        for (int k = 1; k < 40; k++) {
            double saw = 1.0 / k, square = (k % 2) ? 1.0 / k : 0.0;
            sum += (saw * (1 - mix) + square * mix) * std::sin(2 * PI * 110 * k * i / sampleRate);
        }
        sound[(size_t)i] = (float)(0.5 * sum);
    }
    CustomTable table;
    std::string error;
    CHECK(customTableFromSound(sound, sampleRate, 32, table, error));
    CHECK(table.frames.size() == 32);
    // gradual: neighbouring frames close, first and last far apart; harmonic 2 fades from saw's level to none
    double largestStep = 0, endToEnd = 0;
    for (size_t f = 1; f < table.frames.size(); f++) {
        double step = 0;
        for (int i = 0; i < CUSTOM_FRAME_POINTS; i++)
            step = std::max(step, (double)std::fabs(table.frames[f][(size_t)i] - table.frames[f - 1][(size_t)i]));
        largestStep = std::max(largestStep, step);
    }
    for (int i = 0; i < CUSTOM_FRAME_POINTS; i++)
        endToEnd = std::max(endToEnd, (double)std::fabs(table.frames.back()[(size_t)i] - table.frames[0][(size_t)i]));
    double secondFirst = std::abs(table.spectra.front()[2]) / std::abs(table.spectra.front()[1]);
    double secondLast = std::abs(table.spectra.back()[2]) / std::abs(table.spectra.back()[1]);
    printf("sweep table: largest step %.4f, end to end %.4f, h2/h1 %.3f -> %.3f\n", largestStep, endToEnd, secondFirst,
           secondLast);
    CHECK(largestStep < 0.25);
    CHECK(endToEnd > 0.3);
    CHECK(secondFirst > 0.4);
    CHECK(secondLast < 0.1);
}

void testNoiseSound() {
    std::mt19937 random(7);
    std::uniform_real_distribution<float> uniform(-1, 1);
    std::vector<float> noise(30000);
    for (float& v : noise) v = uniform(random);
    CHECK(soundPeriod(noise, 44100) == 0);
    CustomTable table;
    std::string error;
    CHECK(customTableFromSound(noise, 44100, 8, table, error));
    CHECK(table.frames.size() == 8);
    for (const auto& frame : table.frames) CHECK(allFinite(frame) && frame.size() == (size_t)CUSTOM_FRAME_POINTS);
    // a sound shorter than one slice still gives a table; nothing, or a bad rate, gives an error
    std::vector<float> shortNoise(noise.begin(), noise.begin() + 100);
    CHECK(customTableFromSound(shortNoise, 44100, 4, table, error));
    CHECK(!customTableFromSound({}, 44100, 4, table, error) && !error.empty());
    CHECK(!customTableFromSound(noise, 0, 4, table, error));
    std::vector<float> broken(5000, std::numeric_limits<float>::quiet_NaN());
    CHECK(customTableFromSound(broken, 44100, 4, table, error));  // (silence: a silent table)
    for (const auto& frame : table.frames) CHECK(allFinite(frame));
}

void testBetweenAndJson() {
    std::vector<float> first((size_t)CUSTOM_FRAME_POINTS), last((size_t)CUSTOM_FRAME_POINTS);
    for (int i = 0; i < CUSTOM_FRAME_POINTS; i++) {
        first[(size_t)i] = (float)std::sin(2 * PI * i / CUSTOM_FRAME_POINTS);
        last[(size_t)i] = i < CUSTOM_FRAME_POINTS / 2 ? 0.8f : -0.8f;
    }
    CustomTable table = customTableBetween(first, last, 9);
    CHECK(table.frames.size() == 9 && table.spectra.size() == 9);
    CHECK(table.frames.front() == first);
    CHECK(table.frames.back() == last);
    CHECK_NEAR(table.frames[4][10], (first[10] + last[10]) / 2, 1e-6);
    CHECK(fundamentalShare(table.spectra.front()) > 0.999);

    Json saved = customTableToJson(table);
    CustomTablePtr loaded = customTableFromJson(Json::parse(saved.dump()));
    CHECK(loaded != nullptr);
    if (loaded) {
        CHECK(loaded->frames.size() == table.frames.size());
        CHECK(loaded->name == table.name);
        double largest = 0;
        for (size_t f = 0; f < table.frames.size(); f++)
            for (int i = 0; i < CUSTOM_FRAME_POINTS; i++)
                largest = std::max(largest, (double)std::fabs(loaded->frames[f][(size_t)i] - table.frames[f][(size_t)i]));
        CHECK(largest <= 0.00005 + 1e-7);
    }
    printf("JSON of 9 frames: %zu characters\n", saved.dump().size());
    // damaged: not an object, no frames, a frame of the wrong length, a frame not numbers
    CHECK(customTableFromJson(Json()) == nullptr);
    CHECK(customTableFromJson(Json::parse("{\"name\": \"x\"}")) == nullptr);
    CHECK(customTableFromJson(Json::parse("{\"frames\": [[0, 1, 2]]}")) == nullptr);
    CHECK(customTableFromJson(Json::parse("{\"frames\": \"no\"}")) == nullptr);
    Json wrongValues = saved;
    wrongValues["frames"].at(0).at(3) = Json("text");
    CHECK(customTableFromJson(wrongValues) == nullptr);
}

void testSanitize() {
    CustomTable none;
    finishCustomTable(none);
    CHECK(none.frames.size() == 1 && none.spectra.size() == 1);
    CustomTable broken;
    broken.frames.assign(3, std::vector<float>((size_t)CUSTOM_FRAME_POINTS, std::numeric_limits<float>::quiet_NaN()));
    broken.frames[1].assign(10, 5.0f);  // too short, too loud
    finishCustomTable(broken);
    CHECK(broken.frames.size() == 3);
    for (const auto& frame : broken.frames) {
        CHECK(frame.size() == (size_t)CUSTOM_FRAME_POINTS && allFinite(frame));
        CHECK(*std::max_element(frame.begin(), frame.end()) <= 1.0f);
    }
    CustomTable many;
    many.frames.assign(1000, sine(1, CUSTOM_FRAME_POINTS, CUSTOM_FRAME_POINTS));
    finishCustomTable(many);
    CHECK(many.frames.size() == (size_t)MAX_CUSTOM_FRAMES && many.spectra.size() == (size_t)MAX_CUSTOM_FRAMES);
    // customSpectrum: finite at any position, the full size, peak-normalised
    CustomTable table = customTableBetween(sine(1, 256, 256), sine(3, 256, 256), 5);
    wavetable::Spectrum spectrum;
    bool finite = true;
    for (double position : {-1.0, 0.0, 0.1, 0.37, 0.5, 0.99, 1.0, 7.0, std::numeric_limits<double>::quiet_NaN()}) {
        customSpectrum(table, position, spectrum);
        finite = finite && spectrum.size() == (size_t)wavetable::HARMONICS + 1;
        for (auto bin : spectrum) finite = finite && std::isfinite(bin.real()) && std::isfinite(bin.imag());
    }
    CHECK(finite);
    customSpectrum(table, 0.0, spectrum);
    CHECK_NEAR(std::abs(spectrum[1]), 1.0, 0.01);
    CHECK_NEAR(std::abs(spectrum[3]), 0.0, 0.01);
    customSpectrum(table, 0.5, spectrum);  // halfway: frame 2 (sin 1 and sin 3 mixed), its spectrum
    CHECK(std::abs(spectrum[1]) > 0.1 && std::abs(spectrum[3]) > 0.1);
    customSpectrum(CustomTable{}, 0.5, spectrum);  // (an unfinished table: silence)
    CHECK(spectrum.size() == (size_t)wavetable::HARMONICS + 1 && std::abs(spectrum[1]) == 0);
}

void testSamplePlayer() {
    const int sampleRate = 44100;
    CHECK(makeSampleSource(nullptr) == nullptr);
    CHECK(makeSampleSource(std::make_shared<Clip>()) == nullptr);
    // 1 kHz plus a 15 kHz partial (at rate 2 it would fold to 44100 - 30000 = 14100 Hz without the mipmap)
    std::vector<float> tone((size_t)sampleRate);
    for (int i = 0; i < sampleRate; i++)
        tone[(size_t)i] = (float)(0.5 * std::sin(2 * PI * 1000 * i / sampleRate) + 0.3 * std::sin(2 * PI * 15000 * i / sampleRate));
    SampleSourcePtr source = makeSampleSource(clipOf(tone, tone, sampleRate));
    CHECK(source != nullptr);
    if (!source) return;
    CHECK(source->right.empty());  // (mono: one side kept)
    CHECK(source->left.size() > 8);

    SamplePlayer player;
    player.start(0);
    std::vector<float> exact = play(player, *source, 1.0, false, false, 4096);
    double largest = 0;
    for (int i = 0; i < 4096; i++) largest = std::max(largest, (double)std::fabs(exact[(size_t)i] - tone[(size_t)i]));
    CHECK(largest < 1e-6);

    player.start(0);
    std::vector<float> doubled = play(player, *source, 2.0, false, false, 8192);
    double at2k = levelAt(doubled, 2000, sampleRate), alias = levelAt(doubled, 14100, sampleRate);
    printf("rate 2: 2 kHz %.4f, 14.1 kHz alias %.6f\n", at2k, alias);
    CHECK_NEAR(at2k, 0.5, 0.02);
    CHECK(alias < 0.003);

    player.start(0);
    std::vector<float> halved = play(player, *source, 0.5, false, false, 8192);
    CHECK_NEAR(levelAt(halved, 500, sampleRate), 0.5, 0.02);
    CHECK_NEAR(levelAt(halved, 7500, sampleRate), 0.3, 0.06);  // (cubic interpolation droops ~1.6 dB at 0.34 of the rate)

    // a loop whose ends match (a whole number of cycles: 441 frames, ten 1 kHz cycles at 44100): no click at the wrap
    std::vector<float> cycles = sine(1000, 441, sampleRate);
    SampleSourcePtr loopSource = makeSampleSource(clipOf(cycles, cycles, sampleRate));
    player.start(0);
    std::vector<float> looped = play(player, *loopSource, 1.0, true, false, 2000);
    double largestJump = 0;
    for (size_t i = 1; i < looped.size(); i++) largestJump = std::max(largestJump, (double)std::fabs(looped[i] - looped[i - 1]));
    CHECK(largestJump < 0.16);  // (a 1 kHz sine moves at most 2 pi 1000 / 44100 = 0.142 a frame)
    CHECK(std::fabs(looped[1500]) > 0 || std::fabs(looped[1501]) > 0);

    // bounce: forwards, then backwards from the end
    std::vector<float> ramp(100);
    for (int i = 0; i < 100; i++) ramp[(size_t)i] = i / 100.0f;
    SampleSourcePtr rampSource = makeSampleSource(clipOf(ramp, ramp, sampleRate));
    player.start(0);
    std::vector<float> bounced = play(player, *rampSource, 1.0, false, true, 150);
    CHECK_NEAR(bounced[50], 0.5, 1e-5);
    CHECK_NEAR(bounced[99], 0.99, 1e-5);
    CHECK_NEAR(bounced[120], 0.78, 1e-5);  // (99 - 21)
    CHECK(player.direction == -1);

    // past the end: silent, and it stays so
    player = SamplePlayer();
    player.start(90);
    std::vector<float> ending = play(player, *rampSource, 1.0, false, false, 30);
    CHECK_NEAR(ending[5], 0.95, 1e-5);
    CHECK(ending[15] == 0 && ending[29] == 0);

    // stereo stays stereo, gains apply per side
    SampleSourcePtr stereo = makeSampleSource(clipOf(ramp, std::vector<float>(100, -0.5f), sampleRate));
    CHECK(!stereo->right.empty());
    std::vector<float> left(10, 0.0f), right(10, 0.0f);
    player.start(10);
    player.render(*stereo, 1.0, false, false, 0.5f, 2.0f, left.data(), right.data(), 10);
    CHECK_NEAR(left[0], 0.05, 1e-5);
    CHECK_NEAR(right[0], -1.0, 1e-5);

    // extreme or broken rates and positions: finite
    bool finite = true;
    for (double rate : {1e-6, 1000.0, 1e9, 0.0, -3.0, std::numeric_limits<double>::infinity(),
                        std::numeric_limits<double>::quiet_NaN()})
        for (int mode = 0; mode < 3; mode++) {
            player.start(mode == 2 ? 1e12 : 3);
            finite = finite && allFinite(play(player, *source, rate, mode == 0, mode == 1, 512));
            finite = finite && allFinite(play(player, *rampSource, rate, mode == 0, mode == 1, 512));
            finite = finite && std::isfinite(player.position);
        }
    player.start(std::numeric_limits<double>::quiet_NaN());
    finite = finite && allFinite(play(player, *source, 1.0, true, false, 64));
    CHECK(finite);

    // timing: 10 s at rate 3 (the mipmap two octaves down), stereo
    std::vector<float> tenSeconds((size_t)sampleRate * 10);
    for (size_t i = 0; i < tenSeconds.size(); i++) tenSeconds[i] = (float)std::sin(i * 0.01);
    auto buildStart = std::chrono::steady_clock::now();
    SampleSourcePtr longSource = makeSampleSource(clipOf(tenSeconds, tone.size() ? tenSeconds : tone, sampleRate));
    auto buildEnd = std::chrono::steady_clock::now();
    std::vector<float> outLeft(512), outRight(512);
    player.start(0);
    auto renderStart = std::chrono::steady_clock::now();
    for (int block = 0; block < sampleRate * 10 / 512; block++)
        player.render(*longSource, 3.0, true, false, 1.0f, 1.0f, outLeft.data(), outRight.data(), 512);
    auto renderEnd = std::chrono::steady_clock::now();
    printf("10 s source: mipmaps built in %.1f ms; 10 s rendered at rate 3 in %.1f ms\n",
           std::chrono::duration<double, std::milli>(buildEnd - buildStart).count(),
           std::chrono::duration<double, std::milli>(renderEnd - renderStart).count());
}

void testTableTiming() {
    std::vector<float> sound = sine(110, 44100 * 5, 44100);
    CustomTable table;
    std::string error;
    auto start = std::chrono::steady_clock::now();
    CHECK(customTableFromSound(sound, 44100, 64, table, error));
    auto end = std::chrono::steady_clock::now();
    printf("64-frame table from 5 s of sound: %.1f ms\n", std::chrono::duration<double, std::milli>(end - start).count());
}
}  // namespace

int main() {
    testSineSound();
    testSweepSound();
    testNoiseSound();
    testBetweenAndJson();
    testSanitize();
    testSamplePlayer();
    testTableTiming();
    TEST_MAIN_END();
}
