// The built-in synth played in real time (audio/synth/live_synth.h): the same sound as the offline render, block
// by block whatever the block sizes; a knob turned while a note sounds heard in the next block; pitch bend, the mod
// wheel and aftertouch; mono (legato, back to the note still held), the polyphony limit; the sample's loop region;
// nothing allocated while it plays; the patches it stops using let go on the main thread.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <new>

#include "audio/fft.h"
#include "audio/synth/filter_unit.h"
#include "audio/synth/live_synth.h"
#include "audio/synth/sample_oscillator.h"
#include "audio/synth_patch.h"
#include "check.h"
#include "model/model.h"

using namespace subsynth;

// (every allocation counted while `counting` is set: the audio thread's rule, checked)
// (GCC takes the replaced delete's free() for a mismatch with new: the pair below is malloc / free throughout)
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
static std::atomic<bool> counting{false};
static std::atomic<long> allocations{0};
void* operator new(size_t size) {
    if (counting.load(std::memory_order_relaxed)) allocations.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

namespace {
constexpr int SR = 48000, BLOCK = 512;

// a note's on at `on` and off at `off` (frames), as events for a LiveSynth
struct Played {
    int on, off, key;
    double velocity = 100;
};

// the live synth over `frames` frames, in blocks of sizes from `sizes` (cycled), the patch from `patchAt(frame)`
std::vector<float> playLive(LiveSynth& synth, const std::function<PatchPtr(int)>& patchAt, const std::vector<Played>& notes,
                            int frames, const std::vector<int>& sizes, const std::vector<NoteEvent>& extra = {}) {
    std::vector<float> l((size_t)frames, 0.0f), r((size_t)frames, 0.0f);
    std::vector<NoteEvent> events;
    events.reserve(256);
    int at = 0;
    for (size_t b = 0; at < frames; b++) {
        int n = std::min(sizes[b % sizes.size()], frames - at);
        events.clear();
        for (const Played& p : notes) {
            if (p.off >= at && p.off < at + n) events.push_back({NoteEvent::Off, p.off - at, p.key});
            if (p.on >= at && p.on < at + n) {
                NoteEvent e{NoteEvent::On, p.on - at, p.key};
                e.velocity = p.velocity;
                events.push_back(e);
            }
        }
        for (const NoteEvent& e : extra)
            if (e.frame >= at && e.frame < at + n) {
                NoteEvent moved = e;
                moved.frame -= at;
                events.push_back(moved);
            }
        std::stable_sort(events.begin(), events.end(), [](const NoteEvent& a, const NoteEvent& b) { return a.frame < b.frame; });
        synth.render(patchAt(at), events.data(), (int)events.size(), l.data() + at, r.data() + at, n, 0.5, 2);
        at += n;
    }
    std::vector<float> out((size_t)frames * 2);
    for (int i = 0; i < frames; i++) out[2 * (size_t)i] = l[(size_t)i], out[2 * (size_t)i + 1] = r[(size_t)i];
    return out;
}

// the strongest frequency (Hz) in a mono stretch of an interleaved rendering (a Hann-windowed FFT)
double peakHz(const std::vector<float>& stereo, size_t from, int n = 8192) {
    std::vector<fft::cd> x((size_t)n);
    for (int i = 0; i < n; i++) x[(size_t)i] = stereo[(from + (size_t)i) * 2] * (0.5 - 0.5 * std::cos(2 * M_PI * i / n));
    fft::Plan(n).forward(x.data());
    int best = 1;
    for (int k = 1; k < n / 2; k++)
        if (std::norm(x[(size_t)k]) > std::norm(x[(size_t)best])) best = k;
    return (double)best * SR / n;
}

// the rms of an interleaved rendering's frames from..to
double rmsOf(const std::vector<float>& s, size_t from, size_t to) {
    double sum = 0;
    for (size_t i = from * 2; i < to * 2 && i < s.size(); i++) sum += (double)s[i] * s[i];
    return std::sqrt(sum / (double)std::max<size_t>(1, (to - from) * 2));
}

// a plain patch: a sine, the filter open, a short release
PatchPtr sinePatch() {
    Patch p;
    p.v[O1_WAVE] = SINE, p.v[CUTOFF] = 20000, p.v[E1_R] = 0.05;
    return std::make_shared<const Patch>(p);
}

void testSameAsOffline() {
    // notes, live in blocks of any sizes, at the offline render's level (their randomness seeded apart)
    Patch p;
    p.v[O1_WAVE] = SAW, p.v[O2_LEVEL] = 0.5, p.v[UNISON] = 3, p.v[CUTOFF] = 3000, p.v[RESO] = 0.5, p.v[DRIFT] = 0.4;
    p.setMod(LFO, CUTOFF, 0.3);
    PatchPtr patch = std::make_shared<const Patch>(p);
    std::vector<Played> played = {{0, 9600, 48}, {4800, 14400, 55}, {16000, 24000, 60}};
    std::vector<Note> notes;
    for (const Played& q : played) {
        Note n;
        n.start = (double)q.on / SR, n.end = (double)q.off / SR, n.pitch = q.key, n.velocity = q.velocity;
        notes.push_back(n);
    }
    AudioPtr offline = render(p, notes, SR, 0.5, 0.5);
    for (const std::vector<int>& sizes : std::vector<std::vector<int>>{{512}, {1, 17, 64, 333}, {7}}) {
        LiveSynth synth;
        synth.prepare(SR, BLOCK);
        std::vector<float> live = playLive(synth, [&](int) { return patch; }, played, (int)offline->frames(), sizes);
        double a = rmsOf(offline->samples, 0, (size_t)offline->frames()), b = rmsOf(live, 0, live.size() / 2);
        printf("live vs offline, blocks of %d…: rms %.4f vs %.4f\n", sizes[0], b, a);
        CHECK(std::isfinite(b) && std::fabs(a - b) < 0.1 * a);
    }
    // and with no randomness at all (one voice, no drift, no unison): sample for sample, whatever the blocks
    PatchPtr plain = sinePatch();
    std::vector<Note> one(1);
    one[0].start = 0, one[0].end = 4800.0 / SR, one[0].pitch = 60, one[0].velocity = 100;
    AudioPtr off1 = render(*plain, one, SR, 0.2, 0.5);
    LiveSynth synth;
    synth.prepare(SR, BLOCK);
    std::vector<float> live1 = playLive(synth, [&](int) { return plain; }, {{0, 4800, 60}}, (int)off1->frames(), {37, 512, 3});
    double worst = 0;
    for (size_t i = 0; i < live1.size(); i++) worst = std::max(worst, (double)std::fabs(live1[i] - off1->samples[i]));
    printf("a plain note live vs offline: largest difference %.3g\n", worst);
    CHECK(worst < 1e-6);
}

void testLiveChanges() {
    // a held note, the cutoff closed halfway through: quieter from the very next block on
    Patch open;
    open.v[O1_WAVE] = SAW, open.v[CUTOFF] = 20000;
    Patch closed = open;
    closed.v[CUTOFF] = 200;
    PatchPtr a = std::make_shared<const Patch>(open), b = std::make_shared<const Patch>(closed);
    LiveSynth synth;
    synth.prepare(SR, BLOCK);
    const int half = 24064;  // (a block's start)
    std::vector<float> s = playLive(synth, [&](int at) { return at < half ? a : b; }, {{0, 48000, 60}}, 48000, {BLOCK});
    double before = rmsOf(s, half - 4096, half), after = rmsOf(s, half + BLOCK, half + BLOCK + 4096);
    printf("cutoff closed while the note sounds: rms %.4f before, %.4f after\n", before, after);
    CHECK(after < before * 0.5);
    // the release lengthened while the key is held: the release heard is the new one
    Patch shortRelease = open, longRelease = open;
    shortRelease.v[E1_R] = 0.01, longRelease.v[E1_R] = 0.5;
    PatchPtr shortP = std::make_shared<const Patch>(shortRelease), longP = std::make_shared<const Patch>(longRelease);
    LiveSynth again;
    again.prepare(SR, BLOCK);
    std::vector<float> t = playLive(again, [&](int at) { return at < 4800 ? shortP : longP; }, {{0, 9600, 60}}, 48000, {BLOCK});
    CHECK(rmsOf(t, 9600 + 4800, 9600 + 9600) > 1e-3);  // (still ringing 0.1 s after the key: the long release)
}

void testExpression() {
    PatchPtr sine = sinePatch();
    // pitch bend up a whole range (2 semitones): A4 (440) heard at about B4 (493.9)
    LiveSynth synth;
    synth.prepare(SR, BLOCK);
    NoteEvent bend{NoteEvent::Bend, 0};
    bend.value = 1;
    std::vector<float> bent = playLive(synth, [&](int) { return sine; }, {{0, 40000, 69}}, 40000, {BLOCK}, {bend});
    double hz = peakHz(bent, 20000);
    printf("A4 bent up 2 semitones: %.1f Hz\n", hz);
    CHECK(std::fabs(hz - 493.9) < 8);
    // the mod wheel and aftertouch as sources: each opens the cutoff
    for (int source : {(int)MODWHEEL, (int)PRESSURE}) {
        Patch p;
        p.v[O1_WAVE] = SAW, p.v[CUTOFF] = 200;
        p.setMod(source, CUTOFF, 0.8);
        PatchPtr patch = std::make_shared<const Patch>(p);
        NoteEvent move{source == MODWHEEL ? NoteEvent::ModWheel : NoteEvent::Pressure, 0};
        move.value = 1;
        LiveSynth a, b;
        a.prepare(SR, BLOCK), b.prepare(SR, BLOCK);
        std::vector<float> still = playLive(a, [&](int) { return patch; }, {{0, 24000, 60}}, 24000, {BLOCK});
        std::vector<float> moved = playLive(b, [&](int) { return patch; }, {{0, 24000, 60}}, 24000, {BLOCK}, {move});
        printf("%s up: rms %.4f (without %.4f)\n", sourceName(source), rmsOf(moved, 0, 24000), rmsOf(still, 0, 24000));
        CHECK(rmsOf(moved, 0, 24000) > rmsOf(still, 0, 24000) * 1.5);
    }
}

void testVoices() {
    // mono: C4 held, E4 pressed (legato), E4 let go: back to C4 (still held)
    Patch m;
    m.v[O1_WAVE] = SINE, m.v[CUTOFF] = 20000, m.v[MONO] = 1;
    PatchPtr mono = std::make_shared<const Patch>(m);
    LiveSynth synth;
    synth.prepare(SR, BLOCK);
    std::vector<float> s = playLive(synth, [&](int) { return mono; }, {{0, 48000, 60}, {12000, 24000, 64}}, 48000, {BLOCK});
    double c = peakHz(s, 2000), e = peakHz(s, 14000), back = peakHz(s, 30000);
    printf("mono: %.1f, then %.1f, back to %.1f Hz\n", c, e, back);
    CHECK(std::fabs(c - 261.6) < 6 && std::fabs(e - 329.6) < 6 && std::fabs(back - 261.6) < 6);
    // the polyphony limit: 2 voices, 3 keys held: the oldest taken over
    Patch two;
    two.v[O1_WAVE] = SINE, two.v[CUTOFF] = 20000, two.v[POLYPHONY] = 2;
    PatchPtr twoP = std::make_shared<const Patch>(two);
    LiveSynth limited;
    limited.prepare(SR, BLOCK);
    std::vector<float> l = playLive(limited, [&](int) { return twoP; }, {{0, 48000, 48}, {100, 48000, 64}, {200, 48000, 72}},
                                    48000, {BLOCK});
    CHECK(std::fabs(peakHz(l, 20000) - 130.8) > 20);  // (C3 gone: E4 and C5 left)
    // AllOff lets every voice go
    LiveSynth held;
    held.prepare(SR, BLOCK);
    PatchPtr sine = sinePatch();
    std::vector<float> h = playLive(held, [&](int) { return sine; }, {{0, 48000, 60}}, 48000, {BLOCK},
                                    {NoteEvent{NoteEvent::AllOff, 12000}});
    CHECK(rmsOf(h, 24000, 48000) < 1e-6);
}

void testSampleLoopRegion() {
    // a sound: a 200 Hz sine for its first half, a 1 kHz one for its second; looped over the second half only
    auto clip = std::make_shared<Clip>();
    auto buffer = std::make_shared<AudioBuffer>();
    buffer->samples.resize(48000 * 2);
    for (int i = 0; i < 48000; i++) {
        double hz = i < 24000 ? 200 : 1000;
        buffer->samples[2 * (size_t)i] = buffer->samples[2 * (size_t)i + 1] = (float)std::sin(2 * M_PI * hz * i / SR);
    }
    clip->kind = Kind::Audio, clip->source = buffer, clip->sourceSr = SR;
    Patch p;
    p.v[O1_LEVEL] = 0, p.v[SMP_LEVEL] = 1, p.v[SMP_KEYTRACK] = 0, p.v[SMP_LOOP_START] = 0.5, p.v[CUTOFF] = 20000;
    p.sample = sampleSourceOf(clip);
    PatchPtr patch = std::make_shared<const Patch>(p);
    LiveSynth synth;
    synth.prepare(SR, BLOCK);
    std::vector<float> s = playLive(synth, [&](int) { return patch; }, {{0, 96000, 60}}, 96000, {BLOCK});
    double early = peakHz(s, 4000), late = peakHz(s, 70000);
    printf("sample looped over its second half: %.0f Hz at first, %.0f Hz after a loop\n", early, late);
    CHECK(std::fabs(early - 200) < 15 && std::fabs(late - 1000) < 15);
}

void testRealTimeRules() {
    // a busy patch, notes, bends and a new patch every block: nothing allocated
    Patch p;
    p.v[O1_WAVE] = TABLE_WAVES, p.v[O1_WARP] = 1, p.v[UNISON] = 8, p.v[F2_ON] = 1, p.v[F2_MODEL] = 4, p.v[F_MODEL] = 2;
    p.v[FX_FIRST + fx::FX_REVERB_ON] = 1, p.v[FX_FIRST + fx::FX_DELAY_ON] = 1, p.v[NOISE] = 0.2;
    p.setMod(LFO, CUTOFF, 0.5), p.setMod(ENV3, O1_FRAME, 0.7);
    std::vector<PatchPtr> patches;
    for (int k = 0; k < 8; k++) {
        Patch q = p;
        q.v[CUTOFF] = 300 + 1000 * k, q.v[F_MODEL] = k % FILTER_MODELS, q.v[F2_MODEL] = (k + 3) % FILTER_MODELS;
        patches.push_back(std::make_shared<const Patch>(q));
    }
    LiveSynth synth;
    synth.prepare(SR, BLOCK);
    std::vector<Played> notes;
    for (int k = 0; k < 40; k++) notes.push_back({k * 1200, k * 1200 + 9000, 36 + (k * 7) % 48});
    playLive(synth, [&](int at) { return patches[(size_t)(at / BLOCK) % patches.size()]; }, notes, 48000, {BLOCK});
    std::vector<float> l(BLOCK), r(BLOCK);
    NoteEvent bend{NoteEvent::Bend, 100};
    bend.value = 0.5;
    NoteEvent events[3] = {NoteEvent{NoteEvent::On, 0, 60}, bend, NoteEvent{NoteEvent::Off, 300, 60}};
    allocations = 0;
    counting = true;
    for (int b = 0; b < 400; b++)
        synth.render(patches[(size_t)b % patches.size()], events, 3, l.data(), r.data(), BLOCK, 0.5, 2);
    counting = false;
    printf("400 blocks with notes, bends and a new patch each: %ld allocations\n", allocations.load());
    CHECK(allocations == 0);
    // the patches it stopped using: let go by idle(), on the main thread (which calls it now and then: here once the
    // ring of them is emptied, a last patch played, and idle() again)
    std::weak_ptr<const Patch> first = patches[0];
    synth.idle();
    PatchPtr last = std::make_shared<const Patch>();
    synth.render(last, nullptr, 0, l.data(), r.data(), BLOCK, 0.5, 2);
    patches.clear();
    CHECK(!first.expired());  // (still in its ring: the audio thread never lets a patch go)
    synth.idle();
    CHECK(first.expired());
}
}  // namespace

int main() {
    testSameAsOffline();
    testLiveChanges();
    testExpression();
    testVoices();
    testSampleLoopRegion();
    testRealTimeRules();
    TEST_MAIN_END();
}
