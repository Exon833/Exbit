// Tests of the built-in synth played in real time on its track (audio/live_synth_tracks.h): a track's clips and the
// notes played live are heard through its LiveSynth block by block, a patch changed while a note sounds is heard at
// once, the bend wheel bends it, freezing and exporting render it as it plays, and stopping lets its notes go.
#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <vector>

#include "audio/engine.h"
#include "audio/live.h"
#include "audio/live_synth_tracks.h"
#include "audio/mixer.h"
#include "audio/render.h"
#include "audio/synth/live_synth.h"
#include "check.h"
#include "model/model.h"

namespace {
constexpr int SR = 48000, BLOCK = 512;

// a patch of one sine (Osc 1 at `level`), so its pitch is easy to count
subsynth::PatchPtr sinePatch(double level = 1.0) {
    subsynth::Patch patch;
    patch.v[subsynth::O1_WAVE] = subsynth::SINE;
    patch.v[subsynth::O1_LEVEL] = level;
    return std::make_shared<const subsynth::Patch>(patch);
}

// a MIDI track of the project playing `patch`
TrackPtr synthTrack(Project& project, subsynth::PatchPtr patch) {
    TrackPtr track = project.addTrack(Kind::Midi);
    track->needsInstrument = false;
    std::atomic_store(&track->synth, patch);
    return track;
}

// a clip of `notes` on the track, prepared as the program prepares it
ClipPtr noteClip(Project& project, const TrackPtr& track, std::vector<Note> notes, double lengthS) {
    ClipPtr clip = makeMidiClip("notes", std::move(notes), lengthS, SR);
    clip->track = track;
    clip->prepare(SR);
    project.addClip(clip);
    return clip;
}

// what the engine does now and then: each synth track's LiveSynth made (at SR), the ones replaced kept here
struct Players {
    std::vector<std::weak_ptr<Track>> given;
    std::vector<std::shared_ptr<const void>> kept;
    void update(Project& project, int sr = SR) {
        live_synth::update(project, sr, given, [this](std::shared_ptr<const void> p) { kept.push_back(std::move(p)); });
    }
};

// `blocks` blocks of the mix from timeline frame `from` (stereo, interleaved); the first one restarts playback
std::vector<float> mix(Project& project, mixer::MixState& state, int64_t from, int blocks, bool playing = true,
                       const live::LiveMap* live = nullptr, bool restart = true) {
    std::vector<float> out((size_t)blocks * BLOCK * 2, 0.0f);
    for (int b = 0; b < blocks; b++)
        mixer::mixClips(project, out.data() + (size_t)b * BLOCK * 2, 2, BLOCK, playing, from + (int64_t)b * BLOCK,
                        state, nullptr, SR, restart && b == 0, true, live);
    return out;
}

// the left channel's RMS over frames [from, to)
double rms(const std::vector<float>& stereo, int64_t from, int64_t to) {
    double sum = 0;
    to = std::min<int64_t>(to, (int64_t)stereo.size() / 2);
    for (int64_t i = from; i < to; i++) sum += (double)stereo[(size_t)i * 2] * stereo[(size_t)i * 2];
    return to > from ? std::sqrt(sum / (double)(to - from)) : 0.0;
}

// the left channel's sign changes over frames [from, to) (twice a sine's cycles)
int crossings(const std::vector<float>& stereo, int64_t from, int64_t to) {
    int count = 0;
    for (int64_t i = from + 1; i < to; i++)
        if ((stereo[(size_t)(i - 1) * 2] < 0) != (stereo[(size_t)i * 2] < 0)) count++;
    return count;
}

// the MIDI messages become the synth's events, sorted by frame, with each note's own pan, tuning and slide
void testEvents() {
    using plugin_audio::MidiMsg;
    std::vector<MidiMsg> messages(8);
    messages[0].type = MidiMsg::NoteOn, messages[0].frame = 10, messages[0].pitch = 64, messages[0].velocity = 90;
    messages[0].pan = 0.5, messages[0].fine = 20, messages[0].slide = true;
    messages[1].type = MidiMsg::NoteOff, messages[1].frame = 5, messages[1].pitch = 60;
    messages[2].type = MidiMsg::PitchBend, messages[2].value = 8191;
    messages[3].type = MidiMsg::PitchBend, messages[3].value = -8192, messages[3].frame = 3;
    messages[4].type = MidiMsg::Control, messages[4].pitch = 1, messages[4].value = 127;  // the mod wheel
    messages[5].type = MidiMsg::Pressure, messages[5].value = 127, messages[5].frame = 9999;  // (past the block)
    messages[6].type = MidiMsg::AllOff;
    messages[7].type = MidiMsg::Control, messages[7].pitch = 7, messages[7].value = 10;  // (no other control)
    std::vector<subsynth::NoteEvent> events;
    events.reserve(16);
    live_synth::toEvents(messages.data(), messages.size(), 256, events);
    CHECK(events.size() == 7);
    for (size_t i = 1; i < events.size(); i++) CHECK(events[i - 1].frame <= events[i].frame);
    auto find = [&](subsynth::NoteEvent::Kind kind) -> const subsynth::NoteEvent* {
        for (auto& e : events)
            if (e.kind == kind) return &e;
        return nullptr;
    };
    const subsynth::NoteEvent* on = find(subsynth::NoteEvent::On);
    CHECK(on && on->frame == 10 && on->key == 64 && on->velocity == 90 && on->pan == 0.5 && on->fine == 20 && on->slide);
    const subsynth::NoteEvent* off = find(subsynth::NoteEvent::Off);
    CHECK(off && off->frame == 5 && off->key == 60);
    CHECK(events[0].kind == subsynth::NoteEvent::Bend && events[0].value > 0.999);  // (frame 0, in its order)
    const subsynth::NoteEvent* wheel = find(subsynth::NoteEvent::ModWheel);
    CHECK(wheel && wheel->value == 1.0);
    const subsynth::NoteEvent* pressure = find(subsynth::NoteEvent::Pressure);
    CHECK(pressure && pressure->value == 1.0 && pressure->frame == 255);
    CHECK(find(subsynth::NoteEvent::AllOff));
    bool down = false;
    for (auto& e : events) down = down || (e.kind == subsynth::NoteEvent::Bend && e.value == -1.0 && e.frame == 3);
    CHECK(down);
    // a VST track's notes keep their old values (the new fields at their defaults)
    MidiMsg plain;
    CHECK(plain.pan == 0 && plain.fine == 0 && !plain.slide);
}

// a clip's notes are heard through the LiveSynth (not rendered ahead), at their pitch; the note's tail dies away
void testClipPlays() {
    Project project;
    TrackPtr track = synthTrack(project, sinePatch());
    ClipPtr clip = noteClip(project, track, {{0.0, 0.5, 69, 100}}, 0.5);
    AudioPtr data = std::atomic_load(&clip->data);
    CHECK(data && data->frames() > SR / 2);  // (as long as its rendering would be: the clip keeps its length)
    CHECK(data && std::all_of(data->samples.begin(), data->samples.end(), [](float v) { return v == 0.0f; }));
    CHECK(clip->events && clip->events->size() == 1);
    mixer::MixState state;
    std::vector<float> before = mix(project, state, 0, 8);  // (no LiveSynth yet: silent, no crash)
    CHECK(rms(before, 0, 8 * BLOCK) == 0.0);
    Players players;
    players.update(project);
    auto synth = std::atomic_load(&track->liveSynth);
    CHECK(synth && synth->sampleRate() == SR);
    std::vector<float> out = mix(project, state, 0, 2 * SR / BLOCK);
    CHECK(rms(out, SR / 20, SR / 2) > 0.01);
    CHECK_NEAR(crossings(out, SR / 10, SR * 3 / 10), 440 * 0.2 * 2, 8);
    CHECK(rms(out, SR * 7 / 4, 2 * SR - BLOCK) < rms(out, SR / 20, SR / 2) / 100);  // (let go at the clip's end)
    players.update(project);  // (the same rate: the same one)
    CHECK(std::atomic_load(&track->liveSynth) == synth && players.kept.empty());
}

// a patch replaced while a note sounds is heard in the very next block
void testReactsLive() {
    Project project;
    TrackPtr track = synthTrack(project, sinePatch());
    noteClip(project, track, {{0.0, 2.0, 60, 100}}, 2.0);
    Players players;
    players.update(project);
    mixer::MixState state;
    std::vector<float> first = mix(project, state, 0, 20);
    double loud = rms(first, 19 * BLOCK, 20 * BLOCK);
    CHECK(loud > 0.01);
    std::atomic_store(&track->synth, sinePatch(0.0));  // (Osc 1 down to nothing)
    std::vector<float> next = mix(project, state, 20 * BLOCK, 1, true, nullptr, false);
    CHECK(rms(next, BLOCK - 32, BLOCK) < loud * 0.1);  // (there by the block's end: the level glides over 10 ms)
    std::atomic_store(&track->synth, sinePatch(1.0));
    std::vector<float> again = mix(project, state, 21 * BLOCK, 2, true, nullptr, false);
    CHECK(rms(again, BLOCK, 2 * BLOCK) > loud * 0.5);
    players.update(project);  // (it lets go of the patches it stopped using: no crash)
}

// a note played live is heard (stopped, as when playing the keys), the bend wheel raises it, letting go ends it
void testLiveNote() {
    Project project;
    TrackPtr track = synthTrack(project, sinePatch());
    Players players;
    players.update(project);
    auto notes = std::make_shared<live::LiveNotes>();
    live::LiveMap map{{track.get(), notes}};
    mixer::MixState state;
    CHECK(notes->noteOn(69, 100, SR, false));
    std::vector<float> held = mix(project, state, 0, 40, false, &map);
    CHECK(rms(held, SR / 20, 40 * BLOCK) > 0.01);
    int straight = crossings(held, 20 * BLOCK, 40 * BLOCK);
    CHECK_NEAR(straight, 440.0 * 20 * BLOCK / SR * 2, 6);
    CHECK(notes->pitchBend(8191, live::bendSemitones(8191, 2)));
    CHECK(notes->control(1, 100));  // (the mod wheel and aftertouch reach it: no crash)
    CHECK(notes->pressure(90));
    std::vector<float> bent = mix(project, state, 0, 40, false, &map, false);
    double ratio = (double)crossings(bent, 20 * BLOCK, 40 * BLOCK) / std::max(1, straight);
    CHECK(ratio > 1.09 && ratio < 1.16);  // (2 semitones up: 1.122)
    CHECK(notes->pitchBend(0, 0.0));
    CHECK(notes->noteOff(69));
    std::vector<float> after = mix(project, state, 0, 4 * SR / BLOCK, false, &map, false);
    CHECK(rms(after, 3 * SR, 4 * SR) < 1e-4);
    CHECK(!std::atomic_load(&track->liveSynth)->sounding());
}

// the engine's own buffers (stopped, no plugin anywhere): a held note sounds all the time it is held, and its
// release rings out (the engine mixes while a track's synth sounds, not only while notes arrive)
void testEngineHoldsNote() {
    Project project;
    audio::Engine engine{project};
    TrackPtr track = synthTrack(project, sinePatch());
    engine.idle();  // (its LiveSynth made, as the GUI thread does)
    CHECK(std::atomic_load(&track->liveSynth) != nullptr);
    const int n = 256, channels = engine.channels;
    std::vector<float> out((size_t)n * channels);
    auto level = [&](int buffers) {  // (the quietest buffer's peak among the next `buffers`)
        double quietest = 1e9;
        for (int b = 0; b < buffers; b++) {
            engine.callback(nullptr, out.data(), n);
            double peak = 0;
            for (float v : out) peak = std::max(peak, (double)std::fabs(v));
            quietest = std::min(quietest, peak);
        }
        return quietest;
    };
    CHECK(engine.liveNotes(track.get())->noteOn(60, 100, engine.sr, false));
    double held = level(80);
    printf("a note held through the engine's buffers: the quietest buffer peaks at %.4f\n", held);
    CHECK(held > 0.05);
    CHECK(engine.liveNotes(track.get())->noteOff(60));
    engine.callback(nullptr, out.data(), n);
    double releasing = level(1);
    printf("its release, a buffer on: %.4f\n", releasing);
    CHECK(releasing > 0.01);
}

// freezing (renderTrack) and exporting (renderMix) render the notes as they play
void testFreezeAndExport() {
    Project project;
    TrackPtr track = synthTrack(project, sinePatch());
    noteClip(project, track, {{0.0, 0.3, 69, 100}, {0.1, 0.4, 76, 80}}, 0.5);
    Players players;
    players.update(project);
    mixer::MixState state;
    std::vector<float> played = mix(project, state, 0, SR / BLOCK);
    std::optional<render::Rendered> frozen = render::renderTrack(project, track, SR);
    CHECK(frozen && frozen->start == 0 && frozen->frames() > SR / 2);
    double worst = 0;
    for (int64_t i = 0; frozen && i < std::min<int64_t>(frozen->frames(), SR); i++)
        worst = std::max(worst, (double)std::fabs(frozen->audio[(size_t)i * 2] - played[(size_t)i * 2]));
    CHECK(worst < 1e-3);
    CHECK(frozen && rms(frozen->audio, SR / 20, SR * 3 / 10) > 0.01);
    std::optional<std::vector<float>> exported = render::renderMix(project, 0, SR / 2, SR);
    CHECK(exported && rms(*exported, SR / 20, SR * 3 / 10) > 0.01);
    CHECK_NEAR(exported ? rms(*exported, SR / 20, SR * 3 / 10) : 0, rms(played, SR / 20, SR * 3 / 10), 1e-3);
}

// stopping lets every note go (its tail dies away), even one that would have played on
void testStopLetsGo() {
    Project project;
    TrackPtr track = synthTrack(project, sinePatch());
    noteClip(project, track, {{0.0, 4.0, 60, 100}}, 4.0);
    Players players;
    players.update(project);
    mixer::MixState state;
    std::vector<float> playing = mix(project, state, 0, 20);
    CHECK(rms(playing, 10 * BLOCK, 20 * BLOCK) > 0.01);
    std::vector<float> stopped = mix(project, state, 0, 3 * SR / BLOCK, false);  // (restarts: all notes off)
    CHECK(rms(stopped, 2 * SR, 3 * SR - BLOCK) < 1e-4);
    CHECK(!std::atomic_load(&track->liveSynth)->sounding());
}

// tracks without a patch play as ever (rendered ahead); the LiveSynth goes when the patch, the track or the rate does
void testOtherTracks() {
    Project project;
    TrackPtr classic = project.addTrack(Kind::Midi);
    classic->needsInstrument = false;
    ClipPtr clip = noteClip(project, classic, {{0.0, 0.3, 69, 100}}, 0.3);
    AudioPtr data = std::atomic_load(&clip->data);
    CHECK(data && std::any_of(data->samples.begin(), data->samples.end(), [](float v) { return v != 0.0f; }));
    Players players;
    players.update(project);
    CHECK(!std::atomic_load(&classic->liveSynth));
    mixer::MixState state;
    CHECK(rms(mix(project, state, 0, 10), BLOCK, 10 * BLOCK) > 0.01);
    TrackPtr synth = synthTrack(project, sinePatch());
    players.update(project);
    auto made = std::atomic_load(&synth->liveSynth);
    CHECK(made);
    players.update(project, 44100);  // (the rate changed: made again, the old one kept)
    CHECK(std::atomic_load(&synth->liveSynth) != made && std::atomic_load(&synth->liveSynth)->sampleRate() == 44100);
    CHECK(players.kept.size() == 1);
    std::atomic_store(&synth->synth, subsynth::PatchPtr());  // (back to the classic voice: let go)
    players.update(project, 44100);
    CHECK(!std::atomic_load(&synth->liveSynth) && players.kept.size() == 2);
    std::atomic_store(&synth->synth, sinePatch());
    players.update(project, 44100);
    CHECK(std::atomic_load(&synth->liveSynth));
    project.removeTrack(synth);  // (deleted: let go, though undo still holds the track)
    players.update(project, 44100);
    CHECK(!std::atomic_load(&synth->liveSynth) && players.kept.size() == 3);
    std::vector<float> none = mix(project, state, 0, 4);  // (nothing left playing the synth: no crash)
    CHECK(none.size() == 4 * BLOCK * 2);
}
}  // namespace

int main() {
    testEvents();
    testClipPlays();
    testReactsLive();
    testLiveNote();
    testEngineHoldsNote();
    testFreezeAndExport();
    testStopLetsGo();
    testOtherTracks();
    TEST_MAIN_END();
}
