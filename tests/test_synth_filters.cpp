// The built-in synth's multi-model filter (audio/synth/filter_unit.h): Digital bit for bit what the voice did before,
// every model bounded at every setting, each model's frequency behaviour, no clicks at control rate, its speed, and
// reserve(): nothing allocated after it, whatever model and rate.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <thread>
#include <vector>

#include "audio/synth/filter_unit.h"
#include "check.h"

using namespace subsynth;

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"  // (GCC sees the replaced new's malloc meet delete's free)
#endif
// every operator new and delete counted while countAllocations is set (this program's replace the library's)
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
constexpr double PI = 3.14159265358979323846;
constexpr int CONTROL_FRAMES = 16;  // the voice's control rate

// a repeatable white noise in -1..1 (xorshift, like the voice's noise oscillator)
struct Noise {
    uint32_t state = 0x9e3779b9u;
    float next() {
        state ^= state << 13, state ^= state >> 17, state ^= state << 5;
        return (float)((double)state * (2.0 / 4294967295.0) - 1.0);
    }
};

FilterSettings settingsOf(int model, int response, bool steep, double cutoffHz, double resonance, double drive,
                          double morph, double sampleRate) {
    FilterSettings settings;
    settings.model = model, settings.response = response, settings.steep = steep, settings.cutoffHz = cutoffHz;
    settings.resonance = resonance, settings.drive = drive, settings.morph = morph, settings.sampleRate = sampleRate;
    return settings;
}

// the filter that src/audio/synth_voice.cpp ran before the filter unit, written out exactly as it was
struct ReferenceSvf {
    double ic1 = 0, ic2 = 0;
    double run(double x, double a1, double a2, double a3, double k, int type) {
        double v3 = x - ic2;
        double v1 = a1 * ic1 + a2 * v3;
        double v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2 * v1 - ic1;
        ic2 = 2 * v2 - ic2;
        return type == RESPONSE_LOWPASS ? v2 : type == RESPONSE_HIGHPASS ? x - k * v1 - v2 : k * v1;
    }
};

// Digital, 12 dB, against the reference formula with the cutoff swept at control rate: equal double for double
void testDigitalIsExact() {
    const double sampleRate = 48000;
    for (int response : {RESPONSE_LOWPASS, RESPONSE_HIGHPASS, RESPONSE_BANDPASS})
        for (double drive : {0.0, 0.6}) {
            FilterUnit unit;
            ReferenceSvf reference;
            Noise noise;
            int mismatches = 0;
            double a1 = 0, a2 = 0, a3 = 0, k = 0, comp = 0, dg = 0, dn = 0, dmix = 0;
            for (int frame = 0; frame < 48000; frame++) {
                if (frame % CONTROL_FRAMES == 0) {
                    double cutoff = 200 * std::exp2(6.0 * frame / 48000), res = 0.7;
                    unit.configure(settingsOf(DIGITAL, response, false, cutoff, res, drive, 0, sampleRate));
                    double fc = std::clamp(cutoff, 20.0, 0.45 * sampleRate);
                    double g = std::tan(PI * fc / sampleRate);
                    k = 2 - 1.96 * res;
                    a1 = 1 / (1 + g * (g + k)), a2 = g * a1, a3 = g * a2;
                    comp = response == RESPONSE_BANDPASS ? 1.0 : 1 / (1 + 1.5 * res);
                    dg = 1 + 9 * drive, dn = 1 / std::tanh(dg), dmix = std::min(1.0, drive * 4);
                }
                double input = noise.next() * 0.8;
                double x = input;
                if (drive > 0) x += (std::tanh(dg * x) * dn - x) * dmix;
                double expected = reference.run(x, a1, a2, a3, k, response) * comp;
                if (unit.process(input) != expected) mismatches++;
            }
            CHECK(mismatches == 0);
        }
}

struct Bounds {
    bool finite = true;
    double peak = 0;
};

// 2 s of a signal (noise or an impulse) through one setting, configured at control rate like the voice
Bounds runFor(const FilterSettings& settings, bool impulse) {
    FilterUnit unit;
    Noise noise;
    Bounds bounds;
    int frames = (int)(2 * settings.sampleRate);
    for (int frame = 0; frame < frames; frame++) {
        if (frame % CONTROL_FRAMES == 0) unit.configure(settings);
        float input = impulse ? (frame == 0 ? 1.0f : 0.0f) : noise.next();
        double output = unit.process(input);
        if (!std::isfinite(output)) bounds.finite = false;
        bounds.peak = std::max(bounds.peak, (double)std::fabs(output));
    }
    return bounds;
}

// every model × response × slope × resonance × drive × morph × cutoff × rate: finite and under 8, one thread a model
void testAllSettingsBounded() {
    std::vector<int> failuresPerModel(FILTER_MODELS, 0);
    std::vector<double> peakPerModel(FILTER_MODELS, 0);
    std::vector<std::thread> workers;
    for (int model = 0; model < FILTER_MODELS; model++)
        workers.emplace_back([&, model] {
            for (double sampleRate : {44100.0, 96000.0})
                for (int response = 0; response < RESPONSES; response++)
                    for (bool steep : {false, true})
                        for (double resonance : {0.0, 0.5, 1.0})
                            for (double drive : {0.0, 1.0})
                                for (double morph : {0.0, 1.0})
                                    for (double cutoff : {20.0, 1000.0, 0.45 * sampleRate})
                                        for (bool impulse : {false, true}) {
                                            Bounds bounds = runFor(settingsOf(model, response, steep, cutoff,
                                                                              resonance, drive, morph, sampleRate),
                                                                   impulse);
                                            peakPerModel[model] = std::max(peakPerModel[model], bounds.peak);
                                            if (!bounds.finite || bounds.peak >= 8) {
                                                failuresPerModel[model]++;
                                                fprintf(stderr, "unbounded: %s resp %d steep %d res %g drive %g "
                                                        "morph %g cutoff %g sr %g impulse %d peak %g\n",
                                                        filterModelName(model), response, steep, resonance, drive,
                                                        morph, cutoff, sampleRate, impulse, bounds.peak);
                                            }
                                        }
        });
    for (auto& worker : workers) worker.join();
    for (int model = 0; model < FILTER_MODELS; model++) {
        printf("  %-8s highest peak %.3f\n", filterModelName(model), peakPerModel[model]);
        CHECK(failuresPerModel[model] == 0);
    }
}

// the steady-state gain of a quiet sine through a setting (RMS out / RMS in over the last half of 0.5 s)
double sineGain(const FilterSettings& settings, double frequencyHz) {
    FilterUnit unit;
    unit.configure(settings);
    int frames = (int)(settings.sampleRate / 2);
    double sumIn = 0, sumOut = 0;
    for (int frame = 0; frame < frames; frame++) {
        if (frame % CONTROL_FRAMES == 0) unit.configure(settings);
        float input = (float)(0.1 * std::sin(2 * PI * frequencyHz * frame / settings.sampleRate));
        double output = unit.process(input);
        if (frame >= frames / 2) sumIn += (double)input * input, sumOut += (double)output * output;
    }
    return std::sqrt(sumOut / sumIn);
}

// low-pass, high-pass, band-pass and notch where the model has them, at a 1 kHz cutoff
void testFrequencyResponses() {
    const double sampleRate = 48000;
    for (int model : {DIGITAL, ANALOG, LADDER, DIODE})
        for (bool steep : {false, true}) {
            auto at = [&](int response, double resonance, double frequency) {
                return sineGain(settingsOf(model, response, steep, 1000, resonance, 0, 0, sampleRate), frequency);
            };
            CHECK(at(RESPONSE_LOWPASS, 0.3, 100) > 10 * at(RESPONSE_LOWPASS, 0.3, 10000));
            CHECK(at(RESPONSE_HIGHPASS, 0.3, 10000) > 10 * at(RESPONSE_HIGHPASS, 0.3, 100));
            if (model == DIODE) continue;  // (the diode ladder is low-pass and high-pass only)
            double bandMiddle = at(RESPONSE_BANDPASS, 0.5, 1000);
            CHECK(bandMiddle > 2 * at(RESPONSE_BANDPASS, 0.5, 100));
            CHECK(bandMiddle > 2 * at(RESPONSE_BANDPASS, 0.5, 10000));
            double notchMiddle = at(RESPONSE_NOTCH, 0, 1000);
            CHECK(notchMiddle < 0.2 * at(RESPONSE_NOTCH, 0, 100));
            CHECK(notchMiddle < 0.2 * at(RESPONSE_NOTCH, 0, 10000));
            // 24 dB cuts deeper than 12 dB
            double steepTop = sineGain(settingsOf(model, RESPONSE_LOWPASS, true, 1000, 0.3, 0, 0, sampleRate), 8000);
            double gentleTop = sineGain(settingsOf(model, RESPONSE_LOWPASS, false, 1000, 0.3, 0, 0, sampleRate), 8000);
            CHECK(steepTop < 0.5 * gentleTop);
        }
    // a resonant ladder near full resonance rings on (self-oscillates) after an impulse, yet stays bounded
    {
        FilterUnit unit;
        unit.configure(settingsOf(LADDER, RESPONSE_LOWPASS, true, 1000, 1.0, 0, 0, sampleRate));
        double latePeak = 0;
        for (int frame = 0; frame < 96000; frame++) {
            double output = unit.process(frame == 0 ? 1.0 : 0.0);
            if (frame > 90000) latePeak = std::max(latePeak, (double)std::fabs(output));
        }
        printf("  ladder self-oscillation level %.3f\n", latePeak);
        CHECK(latePeak > 0.05);
        CHECK(latePeak < 4);
    }
}

// comb peaks at multiples of the cutoff (positive feedback) and at odd multiples only (negative feedback)
void testComb() {
    const double sampleRate = 48000;
    auto at = [&](int response, double frequency) {
        return sineGain(settingsOf(COMB, response, false, 500, 0.9, 0, 1, sampleRate), frequency);
    };
    CHECK(at(RESPONSE_LOWPASS, 1000) > 3 * at(RESPONSE_LOWPASS, 750));
    CHECK(at(RESPONSE_LOWPASS, 1500) > 3 * at(RESPONSE_LOWPASS, 1250));
    CHECK(at(RESPONSE_HIGHPASS, 1500) > 3 * at(RESPONSE_HIGHPASS, 1000));
    CHECK(at(RESPONSE_HIGHPASS, 500) > 3 * at(RESPONSE_HIGHPASS, 1000));
    CHECK(at(RESPONSE_NOTCH, 1000) < 0.3 * at(RESPONSE_NOTCH, 750));
    // morph darkens the loop: a high harmonic rings less when dark
    double darkHigh = sineGain(settingsOf(COMB, RESPONSE_LOWPASS, false, 500, 0.9, 0, 0, sampleRate), 6000);
    double brightHigh = sineGain(settingsOf(COMB, RESPONSE_LOWPASS, false, 500, 0.9, 0, 1, sampleRate), 6000);
    CHECK(darkHigh < 0.7 * brightHigh);
}

// formant morph moves the spectrum: "A" is strong near 730 Hz, "I" near 2290 Hz, "U" near 300 Hz
void testFormant() {
    const double sampleRate = 48000;
    auto at = [&](double morph, double frequency) {
        return sineGain(settingsOf(FORMANT, RESPONSE_LOWPASS, false, 1000, 0.5, 0, morph, sampleRate), frequency);
    };
    CHECK(at(0.0, 730) > 2 * at(0.0, 2290));
    CHECK(at(0.5, 2290) > 2 * at(0.5, 730));
    CHECK(at(1.0, 300) > 2 * at(1.0, 2290));
    // the cutoff shifts every formant: at 2000 Hz the "A" first formant sits near 1460 Hz
    double shifted = sineGain(settingsOf(FORMANT, RESPONSE_LOWPASS, false, 2000, 0.5, 0, 0, sampleRate), 1460);
    CHECK(shifted > 2 * at(0.0, 1460));
}

// four allpass stages at 1 kHz notch where each turns by 45 and 135 degrees, and pass 1 kHz itself
void testPhaser() {
    const double sampleRate = 48000;
    double g = std::tan(PI * 1000 / sampleRate);
    double lowNotch = std::atan(g * std::tan(PI / 8)) * sampleRate / PI;
    double highNotch = std::atan(g * std::tan(3 * PI / 8)) * sampleRate / PI;
    auto at = [&](double frequency) {
        return sineGain(settingsOf(PHASER, RESPONSE_LOWPASS, false, 1000, 0, 0, 0.2, sampleRate), frequency);
    };
    CHECK(at(lowNotch) < 0.05);
    CHECK(at(highNotch) < 0.05);
    CHECK(at(1000) > 0.9);
    // positive feedback deepens the resonance between notches
    double withFeedback = sineGain(settingsOf(PHASER, RESPONSE_LOWPASS, false, 1000, 0.8, 0, 0.2, sampleRate), 1000);
    CHECK(withFeedback > at(1000));
}

// a fast sweep configured every 16 frames stays close to the same sweep configured every frame: no steps, no clicks
void testControlRateSweepIsSmooth() {
    const double sampleRate = 48000;
    for (int model = 0; model < FILTER_MODELS; model++) {
        FilterUnit stepped, everyFrame;
        double worstDifference = 0, peak = 0;
        int frames = 24000;
        for (int frame = 0; frame < frames; frame++) {
            double progress = (double)frame / frames;
            FilterSettings settings = settingsOf(model, RESPONSE_LOWPASS, false, 300 * std::pow(10.0, progress),
                                                 0.5, 0, progress, sampleRate);
            if (frame % CONTROL_FRAMES == 0) stepped.configure(settings);
            everyFrame.configure(settings);
            float input = (float)(0.5 * std::sin(2 * PI * 220 * frame / sampleRate));
            double a = stepped.process(input), b = everyFrame.process(input);
            worstDifference = std::max(worstDifference, (double)std::fabs(a - b));
            peak = std::max(peak, (double)std::fabs(b));
        }
        printf("  %-8s sweep: control-rate difference %.4f of peak %.3f\n", filterModelName(model), worstDifference,
               peak);
        CHECK(worstDifference < 0.05 * std::max(peak, 0.1));
    }
}

// a NaN or infinity in is a silent sample out, and the filter carries on
void testFailSafe() {
    for (int model = 0; model < FILTER_MODELS; model++) {
        FilterUnit unit;
        unit.configure(settingsOf(model, RESPONSE_LOWPASS, true, 1000, 1, 1, 0.5, 48000));
        bool allFinite = true;
        for (int frame = 0; frame < 4800; frame++) {
            double input = frame == 100 ? NAN : frame == 200 ? INFINITY : std::sin(frame * 0.05);
            if (!std::isfinite(unit.process(input))) allFinite = false;
        }
        unit.reset();
        if (!std::isfinite(unit.process(1.0))) allFinite = false;
        CHECK(allFinite);
    }
    CHECK(std::string(filterModelName(DIGITAL)) == "Digital");
    CHECK(std::string(filterModelName(PHASER)) == "Phaser");
    CHECK(std::string(filterModelName(99)) == "Digital");  // (out of range falls back to the first)
}

// nanoseconds a sample for every model at its heaviest (24 dB, resonant, driven, 12 phaser stages)
void testSpeed() {
    for (int model = 0; model < FILTER_MODELS; model++) {
        FilterUnit unit;
        Noise noise;
        FilterSettings settings = settingsOf(model, RESPONSE_LOWPASS, true, 1000, 0.8, 0.5, 1, 48000);
        const int frames = 480000;
        double sink = 0;
        auto start = std::chrono::steady_clock::now();
        for (int frame = 0; frame < frames; frame++) {
            if (frame % CONTROL_FRAMES == 0) unit.configure(settings);
            sink += unit.process(noise.next());
        }
        double nanoseconds =
            std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / frames;
        printf("  %-8s %.1f ns a sample%s\n", filterModelName(model), nanoseconds, std::isfinite(sink) ? "" : " (!)");
        CHECK(nanoseconds < 100);  // (target under 40; the margin keeps a busy machine from failing it)
    }
}

// reserve(96 kHz), then every model and response in turn at 44.1 and 96 kHz, configured every 16 frames: nothing
// allocated or freed; the comb after it bit for bit the comb that allocated its own line (configure alone); and a
// unit never reserved allocates in configure (as before: offline)
void testReserveAllocatesNothing() {
    FilterUnit reserved;
    reserved.reserve(96000);
    Noise noise;
    allocationsCounted = 0;
    double sink = 0;
    for (double sampleRate : {44100.0, 96000.0})
        for (int model = 0; model < FILTER_MODELS; model++)
            for (int response = 0; response < RESPONSES; response++) {
                FilterSettings settings = settingsOf(model, response, response % 2, 300, 0.9, 0.5, 0.5, sampleRate);
                countAllocations = true;
                for (int frame = 0; frame < 2048; frame++) {
                    if (frame % CONTROL_FRAMES == 0) reserved.configure(settings);
                    sink += reserved.process(noise.next());
                }
                reserved.reset();
                countAllocations = false;
            }
    printf("  after reserve(96 kHz), every model at 44.1 and 96 kHz: %ld allocations%s\n", allocationsCounted.load(),
           std::isfinite(sink) ? "" : " (!)");
    CHECK(allocationsCounted == 0 && std::isfinite(sink));
    FilterUnit combReserved, combAlone;
    combReserved.reserve(96000);
    FilterSettings comb = settingsOf(COMB, RESPONSE_LOWPASS, false, 55, 0.95, 0.3, 0.4, 44100);
    bool same = true;
    allocationsCounted = 0;
    countAllocations = true;
    combAlone.configure(comb);
    countAllocations = false;
    CHECK(allocationsCounted > 0);
    for (int frame = 0; frame < 44100; frame++) {
        if (frame % CONTROL_FRAMES == 0) combReserved.configure(comb), combAlone.configure(comb);
        double input = noise.next();
        same = combReserved.process(input) == combAlone.process(input) && same;
    }
    CHECK(same);
}
}  // namespace

int main() {
    testDigitalIsExact();
    testAllSettingsBounded();
    testFrequencyResponses();
    testComb();
    testFormant();
    testPhaser();
    testControlRateSweepIsSmooth();
    testFailSafe();
    testSpeed();
    testReserveAllocatesNothing();
    TEST_MAIN_END();
}
