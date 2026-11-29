// MPE (MIDI Polyphonic Expression) on the built-in synth played in real time (Voice: MPE on): each note on a member
// channel of the zone (Lower Zone by default: channels 2–16, its manager channel 1) has its own pitch bend (MPE
// bend: ±48 semitones), pressure and timbre (CC 74, a modulation source; 64 at rest); values sent before a Note On
// set up the coming note; control ends at its Note Off; the manager channel's bend (the track's range), pressure
// and timbre reach every note; an MPE Configuration Message (RPN 6) sets the zones, RPN 0 on a member channel its
// bend range. MPE off: every channel as before. The channel kept from the MIDI keyboard to the synth; nothing
// allocated on the audio thread.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>

#include "audio/engine.h"
#include "audio/fft.h"
#include "audio/live.h"
#include "audio/live_synth_tracks.h"
#include "audio/midi_cc.h"
#include "audio/synth/live_synth.h"
#include "audio/synth/synth_lanes.h"
#include "audio/synth_patch.h"
#include "check.h"
#include "model/model.h"
#include "ui/midi_input.h"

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
constexpr int SR = 48000, BLOCK = 512, N = 16384;

double hzOf(double pitch) { return 440.0 * std::pow(2.0, (pitch - 69) / 12); }

// a sine through an open filter, MPE on (or off), with `mods`
PatchPtr mpePatch(bool on, std::vector<Mod> mods = {}) {
    Patch p;
    p.v[O1_WAVE] = SINE, p.v[CUTOFF] = 20000, p.v[E1_R] = 0.01, p.v[MPE] = on ? 1 : 0;
    p.mods = std::move(mods);
    return std::make_shared<const Patch>(p);
}

NoteEvent on(int key, int channel) {
    NoteEvent e{NoteEvent::On, 0, key};
    e.channel = channel;
    return e;
}
NoteEvent off(int key, int channel) {
    NoteEvent e{NoteEvent::Off, 0, key};
    e.channel = channel;
    return e;
}
NoteEvent expression(NoteEvent::Kind kind, double value, int channel) {
    NoteEvent e{kind, 0};
    e.value = value, e.channel = channel;
    return e;
}
NoteEvent control(int number, int value, int channel) {
    NoteEvent e{NoteEvent::Control, 0, number};
    e.value = value, e.channel = channel;
    return e;
}

// a LiveSynth fed events (all at the block's start), then played for N frames; the mono left channel
struct Played {
    LiveSynth synth;
    PatchPtr patch;
    explicit Played(PatchPtr p) : patch(std::move(p)) { synth.prepare(SR, BLOCK); }
    std::vector<float> play(std::vector<NoteEvent> events, int frames = N) {
        std::vector<float> l((size_t)frames, 0.0f), r((size_t)frames, 0.0f);
        for (int at = 0; at < frames; at += BLOCK) {
            const int n = std::min(BLOCK, frames - at);
            synth.render(patch, events.data(), at == 0 ? (int)events.size() : 0, l.data() + at, r.data() + at, n, 0.5, 2);
        }
        return l;
    }
};

// how strong the sound is at `hz` (a Hann-windowed DFT bin's magnitude, normalised: a full-scale sine ≈ 0.5)
double at(const std::vector<float>& s, double hz) {
    double re = 0, im = 0;
    const size_t n = s.size();
    for (size_t i = 0; i < n; i++) {
        const double w = 0.5 - 0.5 * std::cos(2 * M_PI * (double)i / (double)n);
        re += s[i] * w * std::cos(2 * M_PI * hz * (double)i / SR), im -= s[i] * w * std::sin(2 * M_PI * hz * (double)i / SR);
    }
    return 2 * std::sqrt(re * re + im * im) / (double)n;
}

void testPerNoteBend() {
    // two notes on member channels 2 and 3: a bend on channel 2 (+12 of ±48) moves its note alone
    Played p(mpePatch(true));
    p.play({on(60, 1), on(67, 2)});
    std::vector<float> s = p.play({expression(NoteEvent::Bend, 0.25, 1)});
    double c5 = at(s, hzOf(72)), g4 = at(s, hzOf(67)), c4 = at(s, hzOf(60));
    printf("bent on channel 2: C5 %.4f, G4 %.4f, C4 %.4f\n", c5, g4, c4);
    CHECK(c5 > 0.05 && g4 > 0.05 && c4 < c5 * 0.05);
    // the manager channel's bend (the track's range, 2) moves both, on top of their own
    s = p.play({expression(NoteEvent::Bend, 1.0, 0)});
    printf("and the manager's +2: D5 %.4f, A4 %.4f\n", at(s, hzOf(74)), at(s, hzOf(69)));
    CHECK(at(s, hzOf(74)) > 0.05 && at(s, hzOf(69)) > 0.05 && at(s, hzOf(72)) < 0.01);
    // its Note Off: the other note still sounds; the bend on its channel after it moves nothing
    s = p.play({expression(NoteEvent::Bend, 0.0, 0), off(60, 1), expression(NoteEvent::Bend, -0.5, 1)});
    std::vector<float> later(s.begin() + N / 2, s.end());
    CHECK(at(later, hzOf(67)) > 0.05);
    CHECK(at(later, hzOf(48)) < 0.005);  // (no note bent down: control ended at the Note Off)
    // a bend sent before a Note On: the coming note starts there (channel 4: +24)
    Played q(mpePatch(true));
    s = q.play({expression(NoteEvent::Bend, 0.5, 3), on(60, 3)});
    printf("bent before its note: C6 %.4f, C4 %.4f\n", at(s, hzOf(84)), at(s, hzOf(60)));
    CHECK(at(s, hzOf(84)) > 0.05 && at(s, hzOf(60)) < 0.01);
    // the same key on two channels: two notes; the Note Off on one channel lets go of that one only
    Played twice(mpePatch(true));
    twice.play({expression(NoteEvent::Bend, 0.25, 5), on(60, 5), on(60, 6)});
    s = twice.play({off(60, 5)});
    std::vector<float> after(s.begin() + N / 2, s.end());
    printf("one of two C4s let go: C5 %.4f, C4 %.4f\n", at(after, hzOf(72)), at(after, hzOf(60)));
    CHECK(at(after, hzOf(60)) > 0.05 && at(after, hzOf(72)) < 0.005);
}

void testPressureAndTimbre() {
    // pressure and timbre each open Osc 1 (level 0): a note pressed hard is heard, one not pressed isn't
    Patch quiet = *mpePatch(true);
    quiet.v[O1_LEVEL] = 0;
    quiet.setMod(PRESSURE, O1_LEVEL, 1.0);
    Played p(std::make_shared<const Patch>(quiet));
    std::vector<float> s = p.play({on(60, 1), on(67, 2), expression(NoteEvent::Pressure, 1.0, 1)});
    printf("pressure on channel 2 only: C4 %.4f, G4 %.4f\n", at(s, hzOf(60)), at(s, hzOf(67)));
    CHECK(at(s, hzOf(60)) > 0.05 && at(s, hzOf(67)) < 0.005);
    Patch byTimbre = *mpePatch(true);
    byTimbre.v[O1_LEVEL] = 0;
    byTimbre.setMod(TIMBRE, O1_LEVEL, 1.0);
    CHECK(std::string(sourceName(TIMBRE)) == "Timbre" && sourceOf("timbre") == TIMBRE && !isBipolarSource(TIMBRE));
    Played t(std::make_shared<const Patch>(byTimbre));
    // (CC 74 at 0 sent before channel 3's note: silent; channel 2's note at rest: 64, half)
    s = t.play({control(74, 0, 2), on(60, 1), on(67, 2)});
    double rest = at(s, hzOf(60));
    printf("timbre: at rest %.4f, at 0 %.4f\n", rest, at(s, hzOf(67)));
    CHECK(rest > 0.02 && at(s, hzOf(67)) < 0.005);
    s = t.play({control(74, 127, 1)});
    CHECK(at(s, hzOf(60)) > rest * 1.5);
    // MPE off: channels mean nothing, a bend on any channel moves every note (as before)
    Played plain(mpePatch(false));
    plain.play({on(60, 1), on(67, 2)});
    s = plain.play({expression(NoteEvent::Bend, 1.0, 1)});
    CHECK(at(s, hzOf(62)) > 0.05 && at(s, hzOf(69)) > 0.05);
}

void testConfiguration() {
    // RPN 6 on channel 1 (the manager): a Lower Zone of 3 member channels (2–4); channel 6 is then an ordinary
    // channel (its bend moves every note), RPN 0 on a member channel its bend range (24)
    Played p(mpePatch(true));
    auto rpn = [](int number, int value, int channel) {
        return std::vector<NoteEvent>{control(101, 0, channel), control(100, number, channel), control(6, value, channel)};
    };
    p.play(rpn(6, 3, 0));
    std::vector<NoteEvent> range = rpn(0, 24, 1);
    range.push_back(on(60, 1));
    range.push_back(on(67, 5));
    p.play(range);
    std::vector<float> s = p.play({expression(NoteEvent::Bend, 0.5, 1)});
    printf("member bend at 24: C5 %.4f\n", at(s, hzOf(72)));
    CHECK(at(s, hzOf(72)) > 0.05 && at(s, hzOf(67)) > 0.05);
    s = p.play({expression(NoteEvent::Bend, 0.5, 5)});  // (channel 6: not a member: every note, the track's ±2)
    CHECK(at(s, hzOf(73)) > 0.05 && at(s, hzOf(68)) > 0.05);
    // a new configuration stops the notes (the spec's rule) and puts the bend range back (the patch's, 48)
    s = p.play(rpn(6, 15, 0), N);
    std::vector<float> later(s.begin() + N / 2, s.end());
    CHECK(at(later, hzOf(73)) < 0.005 && at(later, hzOf(68)) < 0.005);
    s = p.play({expression(NoteEvent::Bend, 0.25, 9), on(60, 9)});
    CHECK(at(s, hzOf(72)) > 0.05);
}

void testNoAllocation() {
    Played p(mpePatch(true, {{TIMBRE, CUTOFF, -0.5}, {PRESSURE, O1_LEVEL, 0.3}}));
    p.play({on(60, 1)}, BLOCK);
    std::vector<NoteEvent> events = {on(62, 2), expression(NoteEvent::Bend, 0.1, 1), expression(NoteEvent::Pressure, 0.5, 2),
                                     control(74, 30, 1), control(101, 0, 0), control(100, 6, 0), control(6, 8, 0), off(60, 1)};
    std::vector<float> l(BLOCK), r(BLOCK);
    allocations = 0;
    counting = true;
    for (int b = 0; b < 200; b++) {
        for (NoteEvent& e : events) e.value += e.kind == NoteEvent::Bend ? 0.001 : 0.0;
        p.synth.render(p.patch, events.data(), b % 7 == 0 ? (int)events.size() : 0, l.data(), r.data(), BLOCK, 0.5, 2);
    }
    counting = false;
    printf("200 blocks of MPE: %ld allocations\n", allocations.load());
    CHECK(allocations == 0);
}

void testFromMidi() {
    // a MIDI message's channel and CC 74 / RPN controls reach the synth's events
    std::vector<plugin_audio::MidiMsg> in(5);
    in[0].type = plugin_audio::MidiMsg::NoteOn, in[0].pitch = 60, in[0].velocity = 90, in[0].channel = 3;
    in[1].type = plugin_audio::MidiMsg::Control, in[1].pitch = 74, in[1].value = 127, in[1].channel = 3;
    in[2].type = plugin_audio::MidiMsg::Control, in[2].pitch = 101, in[2].value = 0, in[2].channel = 0;
    in[3].type = plugin_audio::MidiMsg::PitchBend, in[3].value = 4096, in[3].channel = 3;
    in[4].type = plugin_audio::MidiMsg::Control, in[4].pitch = 7, in[4].value = 100, in[4].channel = 3;  // (volume: not the synth's)
    std::vector<NoteEvent> out;
    out.reserve(16);
    live_synth::toEvents(in.data(), in.size(), 256, out);
    CHECK(out.size() == 4);
    if (out.size() == 4) {
        CHECK(out[0].kind == NoteEvent::On && out[0].channel == 3);
        CHECK(out[1].kind == NoteEvent::Control && out[1].key == 74 && out[1].value == 127 && out[1].channel == 3);
        CHECK(out[2].kind == NoteEvent::Control && out[2].key == 101 && out[2].channel == 0);
        CHECK(out[3].kind == NoteEvent::Bend && out[3].channel == 3);
    }
    // the timbre lane (automation): the manager channel's timbre
    CHECK(laneOf("Timbre") == LANE_TIMBRE && laneName(LANE_TIMBRE) == "Timbre");

    // the MIDI keyboard: a track playing the synth gets each message's channel; the same key on two channels is
    // two notes, each let go on its own channel
    midi_cc::reset();
    Project project;
    audio::Engine engine{project};
    TrackPtr track = project.addTrack(Kind::Midi);
    track->needsInstrument = false;
    std::atomic_store(&track->synth, mpePatch(true));
    TrackPtr current = track;
    midi_input::MidiInput input(engine, project, [&] { return current; }, nullptr);
    auto taken = [&] {
        plugin_audio::Messages m;
        engine.liveNotes(track.get())->take(256, engine.sr, m);
        return m;
    };
    input.handle(midi_in::Event::noteOn(60, 100, 1));
    input.handle(midi_in::Event::noteOn(60, 90, 2));
    input.handle(midi_in::Event::control(74, 20, 2));
    midi_in::Event bend;
    bend.type = midi_in::Event::PitchBend, bend.bend = 1000, bend.channel = 2;
    input.handle(bend);
    midi_in::Event press;
    press.type = midi_in::Event::Pressure, press.data2 = 80, press.channel = 2;
    input.handle(press);
    input.handle(midi_in::Event::noteOff(60, 1));
    plugin_audio::Messages m = taken();
    std::vector<std::pair<int, int>> got;  // (type, channel)
    for (auto& msg : m) got.push_back({msg.type, msg.channel});
    using M = plugin_audio::MidiMsg;
    CHECK((got == std::vector<std::pair<int, int>>{{M::NoteOn, 1}, {M::NoteOn, 2}, {M::Control, 2}, {M::PitchBend, 2},
                                                   {M::Pressure, 2}, {M::NoteOff, 1}}));
    input.handle(midi_in::Event::noteOff(60, 2));
    m = taken();
    CHECK(m.size() == 1 && m[0].type == M::NoteOff && m[0].channel == 2);
}
}  // namespace

int main() {
    testPerNoteBend();
    testPressureAndTimbre();
    testConfiguration();
    testNoAllocation();
    testFromMidi();
    TEST_MAIN_END();
}
