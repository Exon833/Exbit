// The built-in synth's spectral wavetable core (audio/synth/wavetable.h): the classic waves match the voice's own
// shapes, cycles are band-limited, every table is finite and peak-normalised, every morph and warp is the identity
// at amount 0 and does something at 0.5, warpSpeed bounds the real phase speed, positions sweep smoothly, bad input
// is survived, and the per-block calls are fast.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

#include "audio/synth/wavetable.h"
#include "check.h"

using namespace subsynth::wavetable;

namespace {
constexpr double PI = 3.14159265358979323846;

// the voice's naive shapes (synth_voice.cpp oscillate()), the reference the cycles must match
double naiveShape(int wave, double phase, double width) {
    switch (wave) {
    case 0: return std::sin(2 * PI * phase);
    case 1: return phase < 0.5 ? 4 * phase - 1 : 3 - 4 * phase;
    case 2: return 2 * phase - 1;
    default: return (phase < width ? 1.0 : -1.0) - (2 * width - 1);
    }
}

// the largest absolute sample of a cycle's CYCLE samples, or infinity when one is not finite
double cyclePeak(const std::vector<float>& cycle) {
    double peak = 0;
    for (int i = 0; i < CYCLE; i++) {
        if (!std::isfinite(cycle[(size_t)i])) return std::numeric_limits<double>::infinity();
        peak = std::max(peak, (double)std::fabs(cycle[(size_t)i]));
    }
    return peak;
}

// the summed distance between two spectra
double spectrumDistance(const Spectrum& first, const Spectrum& second) {
    double distance = 0;
    for (size_t k = 0; k < first.size() && k < second.size(); k++) distance += std::abs(first[k] - second[k]);
    return distance;
}

// the summed size of a spectrum's bins
double spectrumSize(const Spectrum& spectrum) {
    double size = 0;
    for (auto& bin : spectrum) size += std::abs(bin);
    return size;
}

// microseconds per call of `work`, over `calls` calls
template <typename Work>
double microsecondsPerCall(int calls, Work work) {
    auto started = std::chrono::steady_clock::now();
    for (int i = 0; i < calls; i++) work(i);
    auto elapsed = std::chrono::steady_clock::now() - started;
    return std::chrono::duration<double, std::micro>(elapsed).count() / calls;
}

// cycles from classicSpectrum match the naive shapes away from their jumps and corners
void testClassicShapesMatchTheVoice() {
    const double widths[] = {0.5, 0.25, 0.1, 0.8};
    std::vector<float> cycle;
    Spectrum spectrum;
    for (int wave = 0; wave < 4; wave++)
        for (double width : widths) {
            if (wave < 3 && width != 0.5) continue;
            classicSpectrum(wave, width, spectrum);
            CHECK((int)spectrum.size() == HARMONICS + 1);
            bandLimitedCycle(spectrum, HARMONICS - 1, cycle);
            CHECK((int)cycle.size() == CYCLE + 3);
            double worstSampleError = 0, worstReadError = 0;
            for (int step = 0; step < 1000; step++) {
                double phase = (step + 0.37) / 1000.0;
                auto near = [&](double edge) { return std::fabs(phase - edge) < 0.02; };
                if (near(0) || near(1) || near(0.5) || (wave == 3 && near(width))) continue;
                worstReadError = std::max(worstReadError,
                                          std::fabs(readCycle(cycle.data(), phase) - naiveShape(wave, phase, width)));
                int sample = (int)(phase * CYCLE);
                worstSampleError = std::max(worstSampleError,
                                            std::fabs(cycle[(size_t)sample] - naiveShape(wave, (double)sample / CYCLE,
                                                                                         width)));
            }
            printf("classic wave %d width %.2f: worst sample error %.4f, read error %.4f\n", wave, width,
                   worstSampleError, worstReadError);
            CHECK(worstSampleError < 0.02);
            CHECK(worstReadError < 0.02);
            for (int i = 0; i < 3; i++) CHECK(cycle[(size_t)(CYCLE + i)] == cycle[(size_t)i]);
        }
}

// no energy above maxHarmonic, and the harmonics below it kept
void testBandLimiting() {
    Spectrum spectrum;
    std::vector<float> cycle;
    classicSpectrum(2, 0.5, spectrum);
    for (int maxHarmonic : {1, 7, 50, 300}) {
        bandLimitedCycle(spectrum, maxHarmonic, cycle);
        std::vector<fft::cd> bins(CYCLE);
        for (int i = 0; i < CYCLE; i++) bins[(size_t)i] = cycle[(size_t)i];
        detail::cyclePlan().forward(bins.data());
        double kept = 0, above = 0;
        for (int k = 0; k <= HARMONICS; k++) (k <= maxHarmonic ? kept : above) += std::norm(bins[(size_t)k]);
        double expectedTop = 2.0 / (PI * maxHarmonic) * CYCLE / 2;  // the saw's top harmonic, in FFT units
        CHECK(above < kept * 1e-9);
        CHECK_NEAR(std::abs(bins[(size_t)maxHarmonic]), expectedTop, expectedTop * 1e-3);
        CHECK(std::abs(bins[0]) < 1e-3);  // DC removed
    }
}

// every table at several positions: finite, peak about 1 at the loudest frame and never much above
void testTablesAreFiniteAndNormalised() {
    Spectrum spectrum;
    std::vector<float> cycle;
    for (int table = 0; table < TABLES; table++) {
        CHECK(frameCount(table) >= 2);
        double loudestFrame = 0, quietestPosition = 1e9;
        for (int frame = 0; frame < frameCount(table); frame++) {
            tableSpectrum(table, (double)frame / (frameCount(table) - 1), spectrum);
            bandLimitedCycle(spectrum, HARMONICS - 1, cycle);
            loudestFrame = std::max(loudestFrame, cyclePeak(cycle));
        }
        for (double position : {0.0, 0.13, 0.37, 0.5, 0.71, 0.93, 1.0}) {
            tableSpectrum(table, position, spectrum);
            for (int maxHarmonic : {HARMONICS - 1, 64}) {
                bandLimitedCycle(spectrum, maxHarmonic, cycle);
                double peak = cyclePeak(cycle);
                CHECK(peak <= (maxHarmonic == 64 ? 1.12 : 1.05));
                quietestPosition = std::min(quietestPosition, peak);
            }
        }
        printf("table %-16s %3d frames: loudest frame %.3f, quietest position %.3f\n", tableName(table),
               frameCount(table), loudestFrame, quietestPosition);
        CHECK(loudestFrame > 0.95 && loudestFrame <= 1.05);
        CHECK(quietestPosition > 0.1);
    }
}

// BASIC_SHAPES starts on a sine and ends on a saw (in sine phase: a falling saw)
void testBasicShapesEnds() {
    Spectrum spectrum;
    tableSpectrum(BASIC_SHAPES, 0, spectrum);
    double others = spectrumSize(spectrum) - std::abs(spectrum[1]);
    CHECK(others < 1e-3 * std::abs(spectrum[1]));
    tableSpectrum(BASIC_SHAPES, 1, spectrum);
    for (int k : {1, 2, 3, 10}) CHECK_NEAR(std::abs(spectrum[(size_t)k]) * k, std::abs(spectrum[1]), 1e-3);
}

// amount 0 leaves every morph and warp as they were; 0.5 changes each one
void testIdentityAndEffect() {
    Spectrum original, morphed;
    tableSpectrum(BASIC_SHAPES, 0.85, original);  // between the narrow pulse and the saw: every harmonic present
    for (int morph = 0; morph < MORPHS; morph++) {
        morphed = original;
        morphSpectrum(morph, 0.0, morphed);
        CHECK(spectrumDistance(morphed, original) == 0);
        morphed = original;
        morphSpectrum(morph, 0.5, morphed);
        double change = spectrumDistance(morphed, original) / spectrumSize(original);
        printf("morph %-20s at 0.5 changes the spectrum by %.3f\n", morphName(morph), change);
        if (morph == MORPH_NONE) CHECK(change == 0);
        else CHECK(change > 0.01);
        for (auto& bin : morphed) CHECK(std::isfinite(bin.real()) && std::isfinite(bin.imag()));
    }
    for (int warp = 0; warp < PHASE_WARPS; warp++) {
        double largestMove = 0;
        bool identity = true;
        for (int step = 0; step < 1000; step++) {
            double phase = step / 1000.0, gain = -1;
            double same = warpPhase(warp, 0.0, phase, gain);
            if (same != phase || gain != 1.0) identity = false;
            double warped = warpPhase(warp, 0.5, phase, gain);
            CHECK(warped >= 0 && warped < 1 && std::isfinite(gain));
            largestMove = std::max({largestMove, std::fabs(warped - phase), std::fabs(gain - 1)});
        }
        CHECK(identity);
        CHECK_NEAR(warpSpeed(warp, 0.0), 1.0, 1e-12);
        printf("warp %-15s at 0.5 moves the phase or gain by up to %.3f, speed %.2f\n", warpName(warp), largestMove,
               warpSpeed(warp, 0.5));
        if (warp == WARP_NONE) CHECK(largestMove == 0);
        else CHECK(largestMove > 0.01);
    }
}

// warpSpeed is at least the steepest the warped phase ever moves (quantize's steps are jumps, not speed)
void testWarpSpeedBoundsThePhase() {
    for (int warp = 0; warp < PHASE_WARPS; warp++) {
        if (warp == WARP_QUANTIZE) continue;
        for (double amount : {0.1, 0.25, 0.5, 0.75, 1.0}) {
            double steepest = 0, gain;
            const double step = 1e-6;
            for (int i = 0; i < 20000; i++) {
                double phase = (i + 0.5) / 20000.0 * (1 - step);
                double move = warpPhase(warp, amount, phase + step, gain) - warpPhase(warp, amount, phase, gain);
                move -= std::round(move);  // (a wrap from 1 back to 0 is not a speed)
                steepest = std::max(steepest, std::fabs(move) / step);
            }
            CHECK(warpSpeed(warp, amount) * 1.001 >= steepest);
            if (warpSpeed(warp, amount) * 1.001 < steepest)
                printf("  warp %s at %.2f: speed %.3f < measured %.3f\n", warpName(warp), amount,
                       warpSpeed(warp, amount), steepest);
        }
    }
}

// small position steps give small changes in the cycle (a jump between frames would stay large however small)
void testPositionSweepIsSmooth() {
    Spectrum here, next;
    std::vector<float> cycleHere, cycleNext;
    for (int table = 0; table < TABLES; table++) {
        double worstCycleJump = 0;
        tableSpectrum(table, 0, here);
        bandLimitedCycle(here, HARMONICS - 1, cycleHere);
        for (int step = 1; step <= 10000; step++) {
            tableSpectrum(table, step / 10000.0, next);
            bandLimitedCycle(next, HARMONICS - 1, cycleNext);
            for (int i = 0; i < CYCLE; i++)
                worstCycleJump = std::max(worstCycleJump,
                                          (double)std::fabs(cycleNext[(size_t)i] - cycleHere[(size_t)i]));
            std::swap(here, next);
            std::swap(cycleHere, cycleNext);
        }
        printf("table %-16s: worst sample change per 0.0001 of position %.4f\n", tableName(table), worstCycleJump);
        CHECK(worstCycleJump < 0.02);
    }
}

// bad indices fall back, bad amounts count as 0, bad numbers never come out
void testFailSafes() {
    const double notANumber = std::numeric_limits<double>::quiet_NaN();
    const double infinite = std::numeric_limits<double>::infinity();
    CHECK(std::strcmp(tableName(-1), tableName(0)) == 0 && std::strcmp(tableName(TABLES), tableName(0)) == 0);
    CHECK(std::strcmp(morphName(99), morphName(MORPH_NONE)) == 0);
    CHECK(std::strcmp(warpName(-5), warpName(WARP_NONE)) == 0);
    CHECK(frameCount(1234) == frameCount(0));
    Spectrum fallback, first;
    tableSpectrum(77, 0.4, fallback);
    tableSpectrum(0, 0.4, first);
    CHECK(spectrumDistance(fallback, first) == 0);
    tableSpectrum(0, notANumber, fallback);
    tableSpectrum(0, 0, first);
    CHECK(spectrumDistance(fallback, first) == 0);
    tableSpectrum(0, 7.0, fallback);
    tableSpectrum(0, 1, first);
    CHECK(spectrumDistance(fallback, first) == 0);
    Spectrum morphed = first;
    morphSpectrum(MORPH_SMEAR, notANumber, morphed);
    morphSpectrum(42, 0.5, morphed);
    CHECK(spectrumDistance(morphed, first) == 0);
    for (int morph = 0; morph < MORPHS; morph++) {
        morphed = first;
        morphSpectrum(morph, infinite, morphed);
        CHECK(spectrumDistance(morphed, first) == 0);
        morphed = first;
        morphSpectrum(morph, 5.0, morphed);  // (clamped to 1)
        for (auto& bin : morphed) CHECK(std::isfinite(bin.real()) && std::isfinite(bin.imag()));
    }
    Spectrum shortSpectrum(3, {0.f, -1.f});
    morphSpectrum(MORPH_INHARMONIC_STRETCH, 0.7, shortSpectrum);
    morphSpectrum(MORPH_FORMANT_SHIFT, 0.7, shortSpectrum);
    for (int warp = 0; warp < PHASE_WARPS + 2; warp++) {
        double gain = 0;
        double phase = warpPhase(warp, notANumber, 0.3, gain);
        CHECK(phase == 0.3 && gain == 1);
        phase = warpPhase(warp, 0.6, notANumber, gain);
        CHECK(phase >= 0 && phase < 1 && std::isfinite(gain));
        phase = warpPhase(warp, 1.0, 1.0, gain);  // (exactly 1 is the next period's 0)
        CHECK(phase >= 0 && phase < 1 && std::isfinite(gain));
        CHECK(std::isfinite(warpSpeed(warp, 1.0)) && warpSpeed(warp, notANumber) == 1.0);
    }
    Spectrum broken = first;
    broken[5] = {(float)notANumber, 1.f};
    broken[9] = {(float)infinite, 0.f};
    std::vector<float> cycle;
    bandLimitedCycle(broken, 100000, cycle);
    CHECK(std::isfinite(cyclePeak(cycle)));
    bandLimitedCycle(Spectrum(), -3, cycle);
    CHECK((int)cycle.size() == CYCLE + 3 && cyclePeak(cycle) == 0);
    classicSpectrum(99, notANumber, fallback);
    classicSpectrum(0, 0.5, first);
    CHECK(spectrumDistance(fallback, first) == 0);
    classicSpectrum(3, 0.0, fallback);  // (clamped to 0.05)
    classicSpectrum(3, 0.05, first);
    CHECK(spectrumDistance(fallback, first) == 0);
    CHECK(readCycle(cycle.data(), notANumber) == 0 && std::isfinite(readCycle(cycle.data(), -1e300)));
}

// the per-block calls each take well under 50 microseconds
void testTiming() {
    Spectrum spectrum;
    std::vector<float> cycle;
    tableSpectrum(VOWELS, 0.3, spectrum);
    bandLimitedCycle(spectrum, HARMONICS - 1, cycle);
    double cycleTime = microsecondsPerCall(3000, [&](int i) { bandLimitedCycle(spectrum, 200 + i % 800, cycle); });
    double tableTime = microsecondsPerCall(3000, [&](int i) { tableSpectrum(i % TABLES, (i % 97) / 96.0, spectrum); });
    printf("bandLimitedCycle %.2f us, tableSpectrum %.2f us\n", cycleTime, tableTime);
    CHECK(cycleTime < 50);
    CHECK(tableTime < 50);
    for (int morph = 1; morph < MORPHS; morph++) {
        double morphTime = microsecondsPerCall(2000, [&](int i) {
            tableSpectrum(SAW_SYNC, 0.5, spectrum);
            morphSpectrum(morph, (i % 100) / 100.0, spectrum);
        }) - tableTime;
        printf("morph %-20s %.2f us\n", morphName(morph), morphTime);
        CHECK(morphTime < 50);
    }
}
}  // namespace

int main() {
    auto started = std::chrono::steady_clock::now();
    Spectrum warmUp;
    tableSpectrum(0, 0, warmUp);  // (builds every table once)
    printf("tables built in %.1f ms\n",
           std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
    testClassicShapesMatchTheVoice();
    testBandLimiting();
    testTablesAreFiniteAndNormalised();
    testBasicShapesEnds();
    testIdentityAndEffect();
    testWarpSpeedBoundsThePhase();
    testPositionSweepIsSmooth();
    testFailSafes();
    testTiming();
    TEST_MAIN_END();
}
