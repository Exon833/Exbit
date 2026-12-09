// Summing clips into an output buffer (mixer.py). Runs on the audio thread, so it doesn't allocate
// once its MixState has grown to the buffer size and the number of tracks.
//
// Plugin delay compensation: plugins with look-ahead (limiters, linear-phase EQs) make their track
// come out late. Every track is delayed so that all come out together with the latest one
// (DelayLine); outputs 3 and up are also delayed by the master effects' latency, which only
// outputs 1/2 go through. mixClips returns how far the output lags behind the playhead.
//
// Sidechains (audio/patch.h) can listen to other tracks: a track some sidechain listens to is mixed
// before the tracks (and the master) that listen to it, and its sound after its effects and fader is
// handed to them, as late as it is (before its delay compensation). It is worked out even while it
// is muted or not soloed (then only for the sidechains, not heard): a muted "ghost" kick can still
// make a compressor duck.
//
// A track's delay (Track::delayMs, −500…+500 ms) works through the same compensation: a track to play
// later counts as less late than it is, one to play earlier as later, and the others are held back to
// match.
//
// Return tracks are mixed last: each track's sound after its fader and pan (and its delay compensation)
// is added, at each send's level, into the input of the returns it sends to, which then play it through
// their effects, fader and pan. A muted (or not soloed) track sends nothing; soloing leaves the returns
// playing. A return's own effects' look-ahead isn't made up for (a return is held back only by its own
// positive delay).
//
// Each track's fader and pan (applyFader) come after its effects; automated (automation::mixerValues),
// they go in a straight line from their values at the buffer's start to those at its end. Pan is a
// balance: centre leaves both sides alone; towards one side the other goes down (cos), to silence at ±1.
// The master's own Volume and Pan lanes (model.h THE MASTER'S AUTOMATION) work the same way on outputs 1/2, after
// the master effects, read as late as what comes out is (the returned lateness), in playback and renders alike.
//
// An audio clip's own gain and fades (Clip::level, each fade of its shape: model.h FADE SHAPES) and its gain
// envelope (model/clip_envelope.h, walked forwards a STEP at a time) apply before the track's effects (addClip).
//
// PRE-FADER SENDS (Send::preFader) take the track's sound after its effects but before its fader and pan.
// Only a track that has one keeps that sound (a copy in MixState::preBuf, made before the fader, in
// processing), held back by a delay line of its own exactly as much as its main sound is, so it reaches
// the returns in time with everything else; committing adds it to the return as a post-fader send adds
// the faded sound. No allocation: preBuf grows with the other buffers (MixState::reserve), and the delay
// lines are made on the calling thread before the tracks, like the main ones.
//
// GROUP BUSES AND ROUTING (model/routing.h). Besides the project's tracks, the mixer plays the bus of every group
// the tracks are in (unless fold only). A track's sound goes to its target (routing::target): a group's bus or a
// track it is routed into, summed into that one's input (as a return's: before its effects), or the outputs. A
// target comes after everything feeding it in the feeding order, and is processed in a later WAVE: the tracks of
// one wave are processed in parallel, then committed in order (so its input is whole, summed in the same order
// with or without workers), then the next wave's; what nothing waits for goes in the last wave, alongside the
// outermost buses. A sidechain listening to the bus its own sound plays into hears nothing. A plain bus (routing::isPlain: changes nothing) is skipped, its
// tracks going straight on, so a group that is only a folder sounds exactly as without it. A track reaching the
// outputs through buses plays on the output pair of the outermost bus it passes.
// Delay compensation follows the paths: everything reaching the outputs lines up. A target's input lines up its
// sources (each held back to the latest of them); a bus's effects then make it later, and whatever reaches the
// outputs some other way is held back to match. A track's sends to the returns are held back further when it
// plays into a bus (sendExtra), so they too reach the returns with everything else. (A track routed into another
// track that has clips of its own: those clips aren't held back to its input's lateness.)
// Mute and solo: a muted group mutes its bus; under solo, a bus (or a track routed into) is heard when a heard
// track plays into it, or its group is soloed. A stem (`only`) is that track's sound alone; a bus's stem holds its
// tracks.
//
// PADS ON THEIR OWN TRACKS (model/pad_tracks.h). A Pad Kit's track whose pads play on tracks of their own hands each
// such pad's sound to its track's input (padBuf, before its effects): its clips' sound kept apart for that pad
// (AudioBuffer::pads) and its live voices of that pad's key. A pad track listens to its kit as a sidechain does:
// after it in the feeding order, in the same wave or a later one, waiting for it to be processed; the kit is worked
// out even when muted or not soloed (its pads may be heard), and a frozen kit still hands its pads on. A pad's sound
// whose track isn't there plays in the kit's own. The sums stay in the same order with or without workers.
//
// MONITORING (ui/recording.h RECORDING SEVERAL TRACKS). An audio track that hears its input (hearsInput: monitoring In,
// or Auto while armed) has the device input it records from (Track::inputCh, a pair with inputStereo; a mono one on
// both sides) added to its sound before its effects, so it plays through its effects, fader and pan at its place in
// the mix, playing or not. The engine hands each part's input over (MixState::input); renders have none. A track
// being recorded onto (MixState::recording) has its clips muted meanwhile, as DAWs do.
//
// EXTERNAL SYNTHS (Track::ext, audio/midi_out.h). An External synth track's notes go out as MIDI (the engine's
// midi_out::Out, ahead by its delay); its sound is the device input channels it names, by MONITORING's own path
// (MixState::input: the duplex stream's, or the separate input's ring under PulseAudio and JACK; the engine
// monitors while one is there: usesInput), through its effects, fader and pan as any instrument's. It plays
// whenever it is heard, the transport moving or not (a synth played live). Renders have no inputs: there it is
// silent (freeze or bounce it by recording it on an audio track that hears the same input).
//
// This is the one mixer: playback (Engine::callback) and renders (render.h) both run it, so a render
// is what playback sounds like, sample for sample, when buffers fall the same way.
//
// SEVERAL CORES. With a worker pool (MixState::pool), the tracks of a buffer are worked out at the same
// time on several threads. Each track's work is split in two:
//   - processing: its clips or instruments, its effects, fader and pan, its delay compensation, into a
//     buffer of its own. Tracks share nothing here, so they run in parallel, each waiting only for the
//     tracks its sidechains listen to (which come before it in the feeding order).
//   - committing: adding it into the outputs and into the returns it sends to, keeping its sound for
//     sidechains, and telling the tap. Done by the calling thread alone, track after track in the
//     feeding order, once they're processed.
// So the sums are made in the same order as on one thread, and the sound is the same, bit for bit, with
// or without workers (tests/test_parallel.cpp checks it). The returns are processed after every other
// track is committed (their input is what was sent to them): in parallel among themselves, unless one of
// them sends to, or listens to, another return (then one after the other, as on one thread).
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "audio/live.h"
#include "audio/patch.h"
#include "audio/plugin_audio.h"
#include "audio/synth/live_synth.h"
#include "audio/workers.h"
#include "model/model.h"

namespace mixer {

// told every track's sound in each buffer, so the engine can meter it (always on the calling thread)
struct TrackTap {
    virtual ~TrackTap() = default;
    // silent in this buffer (no clips and no plugins that could still ring, muted, or not soloed)
    virtual void silent(const Track* track, int frames) = 0;
    // its sound: `channels` planar channels, on device outputs [first, first + channels)
    virtual void sound(const Track* track, const float* const ch[2], int channels, int first, int frames) = 0;
    // how long working the track out took in this buffer (seconds, on whichever thread did it)
    virtual void work(const Track* /*track*/, double /*seconds*/) {}
};

// What the caller keeps between buffers (the delay compensation's lines) and scratch.
struct MixState {
    bool compensate = true;  // plugin delay compensation (the Python program's delays dict; false = None)
    std::vector<std::pair<const Track*, patch::DelayLine>> delays;
    workers::Pool* pool = nullptr;  // tracks worked out on its threads too (see the top); null = this thread only
    void reserve(int frames, int tracks);  // make room ahead (the engine does when the device opens)
    // MONITORING (see the top; set by the engine for each part it mixes): the device's inputs (inputChannels a
    // frame, interleaved; null: none heard; External synths play them too), and the tracks being recorded onto
    const float* input = nullptr;
    int inputChannels = 0;
    const Track* const* recording = nullptr;
    int recordingCount = 0;
    // THE BUILT-IN SYNTH PLAYED IN REAL TIME (audio/live_synth_tracks.h): each track's own LiveSynth (Track::liveSynth:
    // the engine's); a render's (ownSynths): those in `synths` instead, made by it (a track not there: silent)
    bool ownSynths = false;
    std::vector<std::pair<const Track*, std::shared_ptr<subsynth::LiveSynth>>> synths;

    // scratch (no need to touch)
    int capacity = 0, trackCapacity = 0;
    std::vector<int> latency, order;
    std::vector<char> feeder, visit, listens;
    std::vector<Cables::Ptr> cables;
    struct Active {
        const Clip* clip;
        const Track* track;
    };
    std::vector<Active> active;
    std::vector<float> master;
    std::vector<std::vector<float>> feedBuf, sentBuf;
    std::vector<char> sentUsed;
    std::vector<int> mixOrder;
    std::vector<std::pair<const Track*, std::array<uint16_t, 128>>> held;  // the clips' notes each track's instruments (or synth) hold
    std::vector<patch::Feed> feeds;  // committed tracks' sound for sidechains, in the feeding order
    // per track (by its index in the track list)
    struct Result {
        enum Kind : char { Skipped, Unheard, Heard };
        Kind kind = Skipped;
        bool fed = false;  // its sound was kept for sidechains (in feedBuf)
        bool pre = false;  // its sound before its fader was kept for pre-fader sends (in preBuf)
        bool sent = false; // its sound for post-fader sends was held back further (in sendBuf: a bus's track)
        int channels = 0, first = 0;
        int64_t faderAt = 0;  // the timeline frame its fader's curves were read at (its sends' lanes too)
        double seconds = 0;  // how long processing it took
    };
    std::vector<Result> results;
    std::vector<std::vector<float>> trackBuf;  // its sound (2 rows of `capacity`)
    // pre-fader sends (see the top): its sound before the fader (2 rows of `capacity`; only filled when it has
    // such a send), and that sound's delay compensation line (made only for those tracks; null: none)
    std::vector<std::vector<float>> preBuf;
    std::vector<std::pair<const Track*, patch::DelayLine>> preDelays;
    std::vector<patch::DelayLine*> preLines;
    // GROUP BUSES AND ROUTING (see the top): the tracks mixed (the project's, then the buses of their groups), where
    // each one's sound goes (an index; -1: the outputs), its wave, the output pair it reaches, and the delay
    // compensation worked out along the paths (own: its own lateness; needOut: how late it must reach where it
    // goes; inLate: how late its input comes; sendExtra: how much more its sends to the returns are held back)
    std::vector<TrackPtr> all;
    std::vector<int> dest, level, firstOut, own, needOut, inLate, sendExtra, pathLat;
    std::vector<char> plain, hasInput, reachesOnly;
    std::vector<std::vector<float>> sendBuf;  // its sound for its post-fader sends, held back by sendExtra
    // PADS ON THEIR OWN TRACKS (see the top): a kit's track: the track each of its pads plays on (padDest[i * MAX_PADS
    // + pad], -1: the kit), and whether it has any (padsOut); a pad track: its kit (padFrom, -1: none), its input
    // (padBuf, 2 rows of `capacity`) and whether the kit filled it in this buffer (padFilled)
    std::vector<int> padDest, padFrom;
    std::vector<char> padsOut, padFilled;
    std::vector<std::vector<float>> padBuf;
    std::vector<std::pair<const Track*, patch::DelayLine>> sendDelays;
    std::vector<patch::DelayLine*> sendLines;
    std::vector<int> clipFrom;                 // its clips: trackClips[clipFrom[i] … clipFrom[i + 1])
    std::vector<const Clip*> trackClips;
    std::vector<patch::DelayLine*> lines;      // its delay compensation line (null: none)
    std::vector<uint16_t*> heldOf;             // its entry of `held` (tracks playing instrument plugins or the synth)
    std::vector<int> position;                 // its place in `order`
    std::unique_ptr<std::atomic<char>[]> finished;  // processed in this buffer (what sidechain listeners wait for)
    int finishedSize = 0;
    std::vector<int> jobs;                     // the tracks of one parallel run, in order
    // what one track's processing borrows: one per thread that can be processing at once
    struct Scratch {
        std::atomic<bool> busy{false};
        plugin_audio::Messages messages;
        std::vector<plugin_audio::NoteEvent> events;
        std::vector<subsynth::NoteEvent> synthEvents;  // (a track playing the synth: its messages as the synth's)
        std::vector<patch::Feed> feeds;
        std::vector<patch::Feed> pieceFeeds;  // (a modulated track's effects worked out in pieces)
    };
    std::vector<std::unique_ptr<Scratch>> scratch;
};

// is a TrackSource of `track` among these cables (another track's sound into a sidechain)?
bool listensTo(const std::vector<Cable>& cables, const Track* track);
// The tracks (as indices into `tracks`), each after the ones its sidechains listen to (else in their
// own order); and which tracks some sidechain (or the master's) listens to. A loop of tracks
// listening to each other keeps its own order.
void feedingOrder(const plugin_audio::TrackList& tracks, const std::vector<Cable>& masterCables, MixState& st);

// does the track hear its input (MONITORING above): an audio track with an input, monitoring In, or Auto while armed
inline bool hearsInput(const Track& t) {
    return t.kind == Kind::Audio && t.inputCh >= 0 &&
           (t.monitor == Track::Monitor::In || (t.monitor == Track::Monitor::Auto && t.armed));
}
// does the track play the device's input: one that hears it, or an External synth whose sound comes back on it
inline bool usesInput(const Track& t) {
    return hearsInput(t) || (t.kind == Kind::Midi && t.ext.on && !t.needsInstrument && t.ext.input >= 0);
}

// frames a track plays later (its delay), at rate sr
int64_t delayFrames(const Track& track, int sr);
// (left, right) factors of a balance control (dsp.py's pan_gains)
void panGains(double pan, double& left, double& right);
// The track's volume and pan on `channels` planar channels at timeline frame `start` (hasStart false:
// stopped), gliding from their values at the buffer's start to those at its end while automated.
void applyFader(float* const signal[2], int channels, int frames, const Track& track, bool hasStart, int64_t start,
                int sr);

// Add every audible track's sound for frames [start, start + frames) into out (interleaved,
// outChannels per frame).
//
// Each track is summed on its own output pair (track.output): its clips' audio, or, on a MIDI
// track with a VST instrument (or a synth patch, on its LiveSynth: live_synth_tracks.h), the instrument
// playing the clips' notes; then its effects, then its
// volume. A frozen track plays its rendering (track.frozen) instead, without calling its plugins.
// tap (may be null) is told each track's sound. hasStart=false: the transport is stopped, so only the
// plugins run (no clips). `restart`: playback just started, stopped or jumped; instruments get "all
// notes off" first. plugins=false: don't call any plugin (one is being processed elsewhere): tracks
// with a VST instrument are silent and effects are skipped. live: notes played live into tracks,
// heard through each track's instrument and effects, playing or not. Returns the frames the output
// lags behind `start` (0 without compensation).
// only: a track whose own sound alone goes into out (a stem: render::renderMix): the others still play into
// the returns and sidechains they feed, but aren't heard; mute and solo, and the master effects, are left out.
int mixClips(Project& project, float* out, int outChannels, int frames, bool hasStart, int64_t start, MixState& st,
             TrackTap* tap, int sr, bool restart = false, bool plugins = true, const live::LiveMap* live = nullptr,
             const Track* only = nullptr);

// Add the part of clip that falls in buf (`channels` planar channels of bufFrames frames, starting at
// timeline frame `start`), at its gain and fades (Clip::level), with the short fade at the clip's edges so
// cuts don't click. data: played instead of the clip's own (a pad's sound kept apart: AudioBuffer::pads)
void addClip(float* const buf[2], int channels, int64_t bufFrames, const Clip& clip, int64_t start,
             const AudioBuffer* data = nullptr);

}  // namespace mixer
