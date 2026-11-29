// The built-in synth played in real time (one per track that plays it): note events in, sound out, block by block
// on the audio thread, from the patch as it is NOW — a knob turned while a note sounds is heard in it at once.
//
// The voices are synth_voice.cpp's, the same code the offline render (subsynth::render: freezing, tests, the old
// renders) drives: each works in CONTROL-frame steps from its own start, whatever size of block the host asks for
// (frames it worked out past a block's end are kept for the next). Events land on their frame (a release on the
// next CONTROL step of its voice). Voices are taken as the patch says: poly (a new voice per note, glide from the
// note before, a sliding note taking over the voice it slides from), mono (one voice, legato while keys are held,
// the note before coming back when its key is let go), the polyphony limit (a new note takes over a sounding
// voice, faded out over CUT_FADE). The effects run over the voices summed, and keep ringing after the last note.
// Pitch bend (by the track's bend range), the mod wheel, aftertouch and timbre (CC 74) reach every voice (also as
// modulation sources). MPE (the patch's MPE on; the MPE spec, MMA RP-053): a Lower Zone of member channels 2–16
// with manager channel 1 until an MPE Configuration Message (RPN 6 on channel 1 or 16) sets the zones (stopping the
// notes, the spec's rule); a note on a member channel has its own bend (by MPE bend, or what RPN 0 on a member
// channel sets), pressure (the larger of its own and the zone's) and timbre (its own, moved by the zone's from 64),
// each channel's last values starting its next note, and none moving it after its Note Off; the manager channel's,
// and any other channel's, reach every note as without MPE. A Note Off lets go of the note on its own channel. Automation (synth_lanes.h) sets controls, the mod wheel, bend and aftertouch for a block: the patch is
// then played from a copy of it with those values in (two copies, made at prepare(), taking turns).
//
// THREADS. prepare() (main thread) allocates everything: the voices, their buffers, the effects. render() (audio
// thread) never allocates, locks or frees: a patch it is given is kept (a new one replaces it at the start of a
// block), and the ones it stops using wait in a small list until idle() (main thread) lets them go.
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

#include "audio/synth/synth_lanes.h"
#include "audio/synth_patch.h"

namespace subsynth {

// one thing that happens in a block, at its frame (from the block's start)
struct NoteEvent {
    enum Kind : uint8_t { On, Off, AllOff, Bend, ModWheel, Pressure, Control };
    Kind kind = On;
    int frame = 0;
    int key = 60;           // On / Off: the MIDI note (Off lets go of the voice playing it)
    double fine = 0;        // On: the note's own tuning, cents (-100…100)
    double velocity = 100;  // On: 1…127
    double pan = 0;         // On: the note's own pan, -1…1
    bool slide = false;     // On: glides from the note before (poly: taking over its voice)
    double value = 0;       // Bend: -1…1; ModWheel, Pressure: 0…1; Control: 0…127 (`key`: its number)
    int channel = 0;        // its MIDI channel, 0…15 (with MPE: which note's, or the zone's; else unused)
};

// a control an automation lane sets for a block: `what` a parameter or LANE_MODWHEEL / LANE_BEND / LANE_PRESSURE,
// `value` 0…1 of its range (synth_lanes.h)
struct Automated {
    int what = 0;
    double value = 0;
};

class LiveSynth {
public:
    static constexpr int MAX_VOICES = 64;  // sounding at once at most (Unlimited polyphony: this many)
    LiveSynth();
    ~LiveSynth();
    LiveSynth(const LiveSynth&) = delete;
    LiveSynth& operator=(const LiveSynth&) = delete;

    // (main thread) for this sample rate and largest block: every voice, buffer and effect allocated
    void prepare(int sampleRate, int maxBlock);
    // (audio thread) `frames` frames added into left / right: `events` (sorted by frame) played on the patch;
    // beatSeconds: the song's beat (synced LFOs, delays); bendRange: semitones at full bend; `automated`: the
    // controls automation sets over this block (none: the patch as it is)
    void render(const PatchPtr& patch, const NoteEvent* events, int count, float* left, float* right, int frames,
                double beatSeconds, double bendRange, const Automated* automated = nullptr, int automatedCount = 0);
    // (audio thread) every note let go (now: silent at once, effects' tails cleared too)
    void allNotesOff(bool now);
    // (audio thread) anything still sounding: a voice, or an effect's tail
    bool sounding() const;
    // (main thread, now and then) the patches render() stopped using, let go here
    void idle();
    int sampleRate() const { return sampleRate_; }

    struct Impl;  // (synth_voice.cpp)

private:
    std::unique_ptr<Impl> impl_;
    int sampleRate_ = 48000;
};

}  // namespace subsynth
