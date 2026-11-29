// The built-in synth's controls automated (audio/synth/synth_lanes.h): a lane on the track's own controls, named as
// the window names the control ("Filter 1 Cutoff"), or the mod wheel, pitch bend and aftertouch, moves it while the
// song plays: block by block on the live synth, the same when frozen or exported; the patch's own value when stopped
// or while the lane is being written; nothing allocated on the audio thread.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <new>
#include <set>

#include "audio/automation.h"
#include "audio/live_synth_tracks.h"
#include "audio/mixer.h"
#include "audio/render.h"
#include "audio/synth/live_synth.h"
#include "audio/synth/synth_lanes.h"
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

// a patch of one sine through an open filter
PatchPtr sinePatch() {
    Patch p;
    p.v[O1_WAVE] = SINE, p.v[CUTOFF] = 20000;
    return std::make_shared<const Patch>(p);
}

// a lane on the track's own controls named `name`, with the points (seconds, 0…1)
AutomationPtr addLane(Track& track, const std::string& name, std::vector<AutoPoint> points) {
    auto lane = std::make_shared<Automation>();
    lane->slot = track.controls;
    lane->param = name;
    lane->setPoints(std::move(points));
    std::vector<AutomationPtr> lanes(track.automation.begin(), track.automation.end());
    lanes.push_back(lane);
    track.automation = lanes;
    return lane;
}

// a MIDI track playing `patch`, a note of `pitch` held over the first two seconds, its LiveSynth made
TrackPtr synthTrack(Project& project, PatchPtr patch, std::vector<std::shared_ptr<const void>>& kept,
                    std::vector<std::weak_ptr<Track>>& given, int pitch = 69) {
    TrackPtr track = project.addTrack(Kind::Midi);
    track->needsInstrument = false;
    std::atomic_store(&track->synth, patch);
    ClipPtr clip = makeMidiClip("notes", {{0.0, 2.0, (double)pitch, 100}}, 2.0, SR);
    clip->track = track;
    clip->prepare(SR);
    project.addClip(clip);
    live_synth::update(project, SR, given, [&](std::shared_ptr<const void> p) { kept.push_back(std::move(p)); });
    return track;
}

// `blocks` blocks of the mix from frame 0 (stereo, interleaved)
std::vector<float> mix(Project& project, int blocks, bool playing = true) {
    mixer::MixState state;
    std::vector<float> out((size_t)blocks * BLOCK * 2, 0.0f);
    for (int b = 0; b < blocks; b++)
        mixer::mixClips(project, out.data() + (size_t)b * BLOCK * 2, 2, BLOCK, playing, (int64_t)b * BLOCK, state, nullptr,
                        SR, b == 0, true, nullptr);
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

// every control (and the mod wheel, bend and aftertouch) has a name of its own that leads back to it
void testNames() {
    std::set<std::string> names;
    bool roundTrip = true;
    for (int what = 0; what < LANES; what++) {
        names.insert(laneName(what));
        roundTrip = roundTrip && laneOf(laneName(what)) == what;
    }
    CHECK(roundTrip);
    CHECK((int)names.size() == LANES);
    CHECK(laneName(CUTOFF) == "Filter 1 Cutoff");
    CHECK(laneName(LANE_BEND) == "Pitch bend");
    CHECK(laneOf(automation::VOLUME) == -1 && laneOf(automation::PAN) == -1);
    CHECK(laneOf("Filter 1 Cutof") == -1 && laneOf("Filter 1 Cutoffs") == -1 && laneOf("") == -1);
    // the lanes' readouts: the window's own
    CHECK(automation::controlText("Filter 1 Cutoff", toNorm(CUTOFF, 1200)) == valueText(CUTOFF, 1200));
    Project project;
    TrackPtr track = project.addTrack(Kind::Midi);
    Patch p;
    p.v[CUTOFF] = 800;
    std::atomic_store(&track->synth, PatchPtr(std::make_shared<const Patch>(p)));
    CHECK_NEAR(automation::controlValue(*track, "Filter 1 Cutoff"), toNorm(CUTOFF, 800), 1e-9);
    CHECK_NEAR(automation::controlValue(*track, "Pitch bend"), 0.5, 1e-9);  // (at rest)
}

// the lanes a block hears: only the synth's, only while playing, not while one is being written
void testGathered() {
    Project project;
    TrackPtr track = project.addTrack(Kind::Midi);
    addLane(*track, automation::VOLUME, {{0, 0.2}});
    addLane(*track, "Filter 1 Cutoff", {{0, 0}, {1, 1}});
    AutomationPtr bend = addLane(*track, "Pitch bend", {{0, 1}});
    addLane(*track, "Osc 2 Level", {});  // (no points: the patch's own)
    Automated out[8];
    int n = live_synth::automated(*track, true, SR / 2, SR, out, 8);
    CHECK(n == 2);
    CHECK(n >= 1 && out[0].what == CUTOFF && std::fabs(out[0].value - 0.5) < 1e-9);
    CHECK(n >= 2 && out[1].what == LANE_BEND && out[1].value == 1);
    CHECK(live_synth::automated(*track, false, SR / 2, SR, out, 8) == 0);  // (stopped)
    CHECK(live_synth::automated(*track, true, SR / 2, SR, out, 1) == 1);   // (no more than room for)
    bend->touched = true;
    CHECK(live_synth::automated(*track, true, SR / 2, SR, out, 8) == 1);
}

// a lane moves the sound while the song plays: level, bend; freezing renders it the same
void testPlayed() {
    std::vector<std::shared_ptr<const void>> kept;
    std::vector<std::weak_ptr<Track>> given;
    Project project;
    TrackPtr track = synthTrack(project, sinePatch(), kept, given);
    std::vector<float> plain = mix(project, SR / BLOCK);
    double loud = rms(plain, SR / 4, SR / 2);
    CHECK(loud > 0.01);
    // Osc 1's level down to nothing from 0.5 s
    addLane(*track, "Osc 1 Level", {{0, toNorm(O1_LEVEL, 1)}, {0.5, toNorm(O1_LEVEL, 1)}, {0.5001, 0}});
    std::vector<float> faded = mix(project, SR / BLOCK);
    printf("Osc 1 Level lane: rms %.4f before 0.5 s, %.5f after (plain %.4f)\n", rms(faded, SR / 4, SR / 2),
           rms(faded, SR * 6 / 10, SR * 9 / 10), loud);
    CHECK_NEAR(rms(faded, SR / 4, SR / 2 - BLOCK), loud, loud * 0.02);
    CHECK(rms(faded, SR * 6 / 10, SR * 9 / 10) < loud * 0.05);
    // frozen: the same as played
    std::optional<render::Rendered> frozen = render::renderTrack(project, track, SR);
    CHECK(frozen && frozen->frames() > SR);
    CHECK(frozen && rms(frozen->audio, SR * 6 / 10, SR * 9 / 10) < loud * 0.05);
    CHECK(frozen && std::fabs(rms(frozen->audio, SR / 4, SR / 2 - BLOCK) - loud) < loud * 0.02);
    // pitch bend all the way up (2 semitones): A4 heard at about B4
    Project bentProject;
    TrackPtr bent = synthTrack(bentProject, sinePatch(), kept, given);
    addLane(*bent, "Pitch bend", {{0, 1}});
    std::vector<float> up = mix(bentProject, SR / BLOCK);
    int count = crossings(up, SR / 4, SR * 3 / 4);
    printf("Pitch bend lane at the top: %d crossings in 0.5 s (B4: %d)\n", count, (int)(493.9 * 2 * 0.5));
    CHECK_NEAR(count, 493.9 * 2 * 0.5, 8);
}

// the live synth given its patch's own values as automation sounds exactly as without; nothing is allocated
// while automation moves every block
void testLiveSynth() {
    Patch p;
    p.v[O1_WAVE] = SAW, p.v[CUTOFF] = 3000, p.v[UNISON] = 4;
    p.setMod(LFO, CUTOFF, 0.3);
    PatchPtr patch = std::make_shared<const Patch>(p);
    LiveSynth a, b;
    a.prepare(SR, BLOCK), b.prepare(SR, BLOCK);
    std::vector<float> la(BLOCK), ra(BLOCK), lb(BLOCK), rb(BLOCK);
    Automated same[2] = {{CUTOFF, toNorm(CUTOFF, 3000)}, {LANE_MODWHEEL, 0}};
    NoteEvent on{NoteEvent::On, 0, 60};
    bool identical = true;
    for (int k = 0; k < 40; k++) {
        std::fill(la.begin(), la.end(), 0.0f), std::fill(ra.begin(), ra.end(), 0.0f);
        std::fill(lb.begin(), lb.end(), 0.0f), std::fill(rb.begin(), rb.end(), 0.0f);
        a.render(patch, &on, k == 0, la.data(), ra.data(), BLOCK, 0.5, 2);
        b.render(patch, &on, k == 0, lb.data(), rb.data(), BLOCK, 0.5, 2, same, 2);
        identical = identical && la == lb && ra == rb;
    }
    CHECK(identical);
    // the cutoff swept by automation, a new patch now and then: no allocation
    std::vector<PatchPtr> patches{patch, std::make_shared<const Patch>(p), sinePatch()};
    allocations = 0;
    counting = true;
    for (int k = 0; k < 400; k++) {
        Automated moving[3] = {{CUTOFF, (k % 50) / 50.0}, {LANE_BEND, (k % 7) / 7.0}, {FX_FIRST, 0.5}};
        b.render(patches[(size_t)(k / 30) % patches.size()], &on, k % 20 == 0, lb.data(), rb.data(), BLOCK, 0.5, 2,
                 moving, 3);
    }
    counting = false;
    printf("400 blocks with the cutoff and bend automated: %ld allocations\n", allocations.load());
    CHECK(allocations == 0);
    b.idle();
}

// a knob jumped while a note sounds (automation, or a turn) glides there over about 10 ms: no click
void testKnobGlides() {
    PatchPtr patch = sinePatch();
    LiveSynth synth;
    synth.prepare(SR, BLOCK);
    std::vector<float> heard;
    std::vector<float> l(BLOCK), r(BLOCK);
    NoteEvent on{NoteEvent::On, 0, 69};
    for (int k = 0; k < 24; k++) {
        std::fill(l.begin(), l.end(), 0.0f), std::fill(r.begin(), r.end(), 0.0f);
        Automated level{O1_LEVEL, k < 20 ? 1.0 : 0.0};
        synth.render(patch, &on, k == 0, l.data(), r.data(), BLOCK, 0.5, 2, &level, 1);
        heard.insert(heard.end(), l.begin(), l.end());
    }
    auto peak = [&](size_t from, size_t to) {
        double p = 0;
        for (size_t i = from; i < to; i++) p = std::max(p, (double)std::fabs(heard[i]));
        return p;
    };
    auto jump = [&](size_t from, size_t to) {
        double j = 0;
        for (size_t i = from + 1; i < to; i++) j = std::max(j, (double)std::fabs(heard[i] - heard[i - 1]));
        return j;
    };
    const size_t at = 20 * BLOCK;
    double before = peak(at - BLOCK, at);
    printf("Osc 1 Level 1 -> 0: peak %.4f before, %.4f in its first 2 ms, %.5f a block on; largest step %.4f (%.4f before)\n",
           before, peak(at, at + 96), peak(at + BLOCK, at + 2 * BLOCK), jump(at, at + BLOCK), jump(at - BLOCK, at));
    CHECK(before > 0.05);
    CHECK(peak(at, at + 96) > before * 0.6);           // (not gone at once…)
    CHECK(peak(at + BLOCK, at + 2 * BLOCK) < before * 0.01);  // (…but within a block)
    CHECK(jump(at, at + BLOCK) < jump(at - BLOCK, at) * 1.5);  // (no click: no step larger than the sine's own)
}
}  // namespace

int main() {
    testNames();
    testGathered();
    testPlayed();
    testLiveSynth();
    testKnobGlides();
    TEST_MAIN_END();
}
