// The built-in synth's patch (a MIDI track's Track::synth): a full subtractive / wavetable synth, its ideas taken
// from the Vital synth's design (studied for reference, none of its code used).
//
// TWO VOICES. A track without a patch (Track::synth null, every project made before it existed) plays the CLASSIC
// voice (synth.h: three sine harmonics, untouched, bit for bit). A track with a patch plays this synth:
//   OSCILLATORS (3): a classic wave (sine, triangle, saw, pulse with width) or a WAVETABLE (synth/wavetable.h:
//     basic shapes, harmonic series, pulse width, saw sync, vowels, organ drawbars, FM bell, stepped sine) read at
//     its FRAME; octave, semitones, cents, level, pan; a WARP (sync, formant, bend, squeeze, quantize, mirror,
//     pulse, phase distortion, or FM / RM from another oscillator — a modulator runs even at level 0) and a
//     SPECTRAL MORPH (low- / high-pass, harmonic and inharmonic stretch, smear, random amplitudes, phase disperse,
//     formant shift), each with an amount; where it goes: filter 1, filter 2, both, or past the filters.
//   NOISE (white, pink, brown), going where it is sent. UNISON: 1…16 voices, detuned by `spread` along a curve,
//     stacked (octaves, fifth, chords, harmonics), blended (the middle against the sides), spread across the
//     stereo field (width), each starting at a random phase (phase).
//   FILTERS (2): a model (digital SVF, analog, ladder, diode, comb, formant, phaser: synth/filter_unit.h), low- /
//     high- / band-pass or notch, 12 or 24 dB, cutoff, resonance, drive, key tracking, Env 2's amount, morph, mix;
//     filter 2 switched on, in parallel or in series after filter 1.
//   ENVELOPES (3; Env 1 the level): delay, attack (its curve), hold, decay, sustain, release (their curve).
//   LFOS (3): eight shapes (smooth random and Lorenz chaos among them), free in Hz or synced to the song's beats,
//     retriggered or free-running, phase, fade-in, one shot. MACROS (4): knobs that are only sources.
//   VOICE: glide, mono or poly, drift, output, velocity tracking. EFFECTS after the voices (synth/synth_effects.h,
//     Exbit's own built-in effects): distortion, compressor, EQ, chorus, phaser, flanger, delay, reverb.
// MODULATION: any source — the envelopes, the LFOs, the note's velocity, key and a random value, the macros —
// moves any modulatable knob (ParamInfo::mod) by `depth` (-1…1 of the knob's whole range), as many routings as
// wanted. An old patch (none of the new controls in its file) takes the new controls' defaults, which leave its
// sound bit for bit as it was (tests/test_synth_compat.cpp).
//
// SOUND (synth_voice.cpp). Band-limited oscillators (PolyBLEP for the saw's and pulse's steps,
// PolyBLAMP for the triangle's corners: Välimäki et al.), a zero-delay-feedback state-variable filter
// (Simper's trapezoidal SVF: stable at any cutoff and resonance; drive saturates its input, so it stays
// stable), modulation worked out every CONTROL frames. Wavetables, warps and morphs play from band-limited cycles
// rebuilt from their spectra every SPECTRAL_BLOCK frames by an inverse FFT (no harmonic past Nyquist at the voice's
// pitch and the warp's speed-up) and crossfaded; the effects run over the voices summed (a live note: its own). Notes are rendered ahead of time, as the
// classic voice's are: a clip's on the worker pool (one job per voice, summed in note order: the same,
// bit for bit, however many threads), a live note on the GUI thread (noteRenderer) — nothing is ever
// worked out or allocated on the audio thread. Everything random (unison phases, drift, noise, S&H) is
// seeded by the note, so a clip renders the same every time.
//
// Patches are replaced whole on every change (never changed in place), as SamplerSettings is: undo and
// the audio thread see whole ones. Saved in projects (project_io: "synth", only when set) and as preset
// files: JSON {"format": "exbit-synth", "name", "category", "params": {key: value}, "mods": [{"source",
// "target", "depth"}], and a Drawn synth's "drawn": [WAVE_POINTS numbers]}; keys missing take their defaults. The presets shipped are in the program's data
// (data/presets/synth/<category>/), the user's own in <data>/presets/synth/<category>/ (paths.h).
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "audio/dsp.h"
#include "audio/synth.h"
#include "audio/synth/param_info.h"
#include "audio/synth/synth_effects.h"
#include "core/json.h"

struct Track;
namespace live { struct NoteRender; }

namespace subsynth {

enum Param : int {
    // each oscillator's controls, in the order OscParams lists them (an index, then +1 for the next control)
    O1_WAVE, O1_OCT, O1_SEMI, O1_FINE, O1_LEVEL, O1_WIDTH, O1_FRAME, O1_WARP, O1_WARP_AMOUNT, O1_MORPH,
    O1_MORPH_AMOUNT, O1_PAN, O1_DEST,
    O2_WAVE, O2_OCT, O2_SEMI, O2_FINE, O2_LEVEL, O2_WIDTH, O2_FRAME, O2_WARP, O2_WARP_AMOUNT, O2_MORPH,
    O2_MORPH_AMOUNT, O2_PAN, O2_DEST,
    O3_WAVE, O3_OCT, O3_SEMI, O3_FINE, O3_LEVEL, O3_WIDTH, O3_FRAME, O3_WARP, O3_WARP_AMOUNT, O3_MORPH,
    O3_MORPH_AMOUNT, O3_PAN, O3_DEST,
    NOISE, NOISE_COLOR, NOISE_DEST,
    UNISON, SPREAD, UNISON_SHAPE, UNISON_STACK, UNISON_BLEND, UNISON_WIDTH, UNISON_PHASE,
    F_TYPE, CUTOFF, RESO, DRIVE, KEYTRACK, F_ENV, F_MODEL, F_SLOPE, F_MORPH, F_MIX,
    F2_ON, F2_TYPE, F2_CUTOFF, F2_RESO, F2_DRIVE, F2_KEYTRACK, F2_ENV, F2_MODEL, F2_SLOPE, F2_MORPH, F2_MIX, F_ROUTING,
    E1_A, E1_D, E1_S, E1_R, E1_DELAY, E1_HOLD, E1_ATTACK_CURVE, E1_CURVE,
    E2_A, E2_D, E2_S, E2_R, E2_DELAY, E2_HOLD, E2_ATTACK_CURVE, E2_CURVE,
    E3_A, E3_D, E3_S, E3_R, E3_DELAY, E3_HOLD, E3_ATTACK_CURVE, E3_CURVE,
    LFO_SHAPE, LFO_RATE, LFO_SYNC, LFO_RETRIG, LFO_PHASE, LFO_FADE, LFO_ONESHOT,
    LFO2_SHAPE, LFO2_RATE, LFO2_SYNC, LFO2_RETRIG, LFO2_PHASE, LFO2_FADE, LFO2_ONESHOT,
    LFO3_SHAPE, LFO3_RATE, LFO3_SYNC, LFO3_RETRIG, LFO3_PHASE, LFO3_FADE, LFO3_ONESHOT,
    MACRO1, MACRO2, MACRO3, MACRO4,
    GLIDE, MONO, DRIFT, OUTPUT, VELOCITY_TRACK,
    FX_FIRST,  // the effects' controls (synth/synth_effects.h's FxParam, in its order)
    PARAMS = FX_FIRST + fx::FX_PARAMS
};
// the classic waves (PolyBLEP), then the wavetables (synth/wavetable.h's Table, from TABLE_WAVES on)
enum Wave : int { SINE, TRIANGLE, SAW, PULSE, TABLE_WAVES };
enum FilterType : int { LOWPASS, HIGHPASS, BANDPASS, NOTCH };
enum Destination : int { TO_FILTER1, TO_FILTER2, TO_BOTH, TO_DIRECT };  // where an oscillator (or the noise) goes
enum Source : int {
    ENV1, ENV2, LFO, ENV3, LFO2, LFO3, VELOCITY, KEY, RANDOM, MACRO1_SOURCE, MACRO2_SOURCE, MACRO3_SOURCE,
    MACRO4_SOURCE, SOURCES
};
constexpr int OSCILLATORS = 3, FILTERS = 2, ENVELOPES = 3, LFOS = 3, MACROS = 4;
constexpr int MAX_UNISON = 16;
constexpr int CONTROL = 16;            // frames between modulation updates
constexpr double MAX_TAIL_S = 30.0;    // a release never rings longer
constexpr double OUT_GAIN = 0.2;       // a note's level at velocity 127, one oscillator at full level, 0 dB
constexpr const char* FORMAT = "exbit-synth";
constexpr int WAVE_POINTS = 256;       // a drawn wave's points across its one cycle (Patch::drawn)

// each block's controls by name (the enum lists them in this order)
struct OscParams { int wave, octave, semi, fine, level, width, frame, warp, warpAmount, morph, morphAmount, pan, dest; };
constexpr OscParams OSC[OSCILLATORS] = {
    {O1_WAVE, O1_OCT, O1_SEMI, O1_FINE, O1_LEVEL, O1_WIDTH, O1_FRAME, O1_WARP, O1_WARP_AMOUNT, O1_MORPH, O1_MORPH_AMOUNT, O1_PAN, O1_DEST},
    {O2_WAVE, O2_OCT, O2_SEMI, O2_FINE, O2_LEVEL, O2_WIDTH, O2_FRAME, O2_WARP, O2_WARP_AMOUNT, O2_MORPH, O2_MORPH_AMOUNT, O2_PAN, O2_DEST},
    {O3_WAVE, O3_OCT, O3_SEMI, O3_FINE, O3_LEVEL, O3_WIDTH, O3_FRAME, O3_WARP, O3_WARP_AMOUNT, O3_MORPH, O3_MORPH_AMOUNT, O3_PAN, O3_DEST}};
struct FilterParams { int on, type, cutoff, reso, drive, keytrack, env, model, slope, morph, mix; };
constexpr FilterParams FILTER[FILTERS] = {
    {-1, F_TYPE, CUTOFF, RESO, DRIVE, KEYTRACK, F_ENV, F_MODEL, F_SLOPE, F_MORPH, F_MIX},  // (filter 1 is always on)
    {F2_ON, F2_TYPE, F2_CUTOFF, F2_RESO, F2_DRIVE, F2_KEYTRACK, F2_ENV, F2_MODEL, F2_SLOPE, F2_MORPH, F2_MIX}};
struct EnvParams { int attack, decay, sustain, release, delay, hold, attackCurve, curve; };
constexpr EnvParams ENV[ENVELOPES] = {{E1_A, E1_D, E1_S, E1_R, E1_DELAY, E1_HOLD, E1_ATTACK_CURVE, E1_CURVE},
                                      {E2_A, E2_D, E2_S, E2_R, E2_DELAY, E2_HOLD, E2_ATTACK_CURVE, E2_CURVE},
                                      {E3_A, E3_D, E3_S, E3_R, E3_DELAY, E3_HOLD, E3_ATTACK_CURVE, E3_CURVE}};
struct LfoParams { int shape, rate, sync, retrigger, phase, fade, oneShot; };
constexpr LfoParams LFO_PARAMS[LFOS] = {
    {LFO_SHAPE, LFO_RATE, LFO_SYNC, LFO_RETRIG, LFO_PHASE, LFO_FADE, LFO_ONESHOT},
    {LFO2_SHAPE, LFO2_RATE, LFO2_SYNC, LFO2_RETRIG, LFO2_PHASE, LFO2_FADE, LFO2_ONESHOT},
    {LFO3_SHAPE, LFO3_RATE, LFO3_SYNC, LFO3_RETRIG, LFO3_PHASE, LFO3_FADE, LFO3_ONESHOT}};
constexpr int ENV_SOURCE[ENVELOPES] = {ENV1, ENV2, ENV3};  // each envelope's and LFO's place among the sources
constexpr int LFO_SOURCE[LFOS] = {LFO, LFO2, LFO3};

const ParamInfo& info(int p);
int paramOf(const std::string& key);  // -1: none
const char* sourceName(int s);        // "Env 1", "Env 2", "LFO 1"…
const char* sourceKey(int s);         // "env1", "env2", "lfo"…
int sourceOf(const std::string& key); // -1: none
// a value as 0…1 across its range (logarithmic ones by their logarithm) and back (clamped, whole for steps)
double toNorm(int p, double v);
double fromNorm(int p, double n);
double clampValue(int p, double v);
std::string valueText(int p, double v);   // "1.20 kHz", "Saw", "On"
extern const double SYNC_BEATS[];          // LFO_SYNC's choices in beats (0: free)

struct Mod {
    int source = ENV2, target = CUTOFF;
    double depth = 0;  // -1…1 of the target's range
    bool operator==(const Mod& o) const { return source == o.source && target == o.target && depth == o.depth; }
};

struct Patch {
    double v[PARAMS];
    std::vector<Mod> mods;
    std::string name = "Init", category;
    // THE DRAWN SYNTH (Instrument ▾ → Drawn synth…; its window is a canvas, ui/wave_canvas.h): one cycle of a wave
    // drawn by hand, WAVE_POINTS values -1…1, joined by straight lines. Osc 1 plays it in place of its wave,
    // band-limited for each note's pitch and with its DC taken away, at the level drawn: the canvas's top is full
    // scale (0 dBFS at velocity 127), with no filter (synth_voice.cpp); Env 1 (Init's) shapes each note. Replaced
    // whole, as the patch is. Null: an ordinary patch.
    std::shared_ptr<const std::vector<float>> drawn;
    Patch();  // every parameter at its default ("Init": one saw through an open low-pass filter)
    double operator[](int p) const { return v[p]; }
    bool operator==(const Patch& o) const;
    bool operator!=(const Patch& o) const { return !(*this == o); }
    // the routing from source to target (null: none)
    const Mod* modOf(int source, int target) const;
    // set (depth 0: remove) the routing from source to target
    void setMod(int source, int target, double depth);
};
using PatchPtr = std::shared_ptr<const Patch>;
// a Drawn synth's patch: Init's, named "Drawn", its wave a sine to start drawing over
Patch drawnPatch();
// `wave` (any length ≥ 2, read as one cycle) as WAVE_POINTS values, each finite and within -1…1
std::vector<float> fitWave(const std::vector<float>& wave);

// --- files ---
Json toJson(const Patch& p);
// keys missing (or unknown) keep their defaults; values are clamped to their ranges
Patch fromJson(const Json& j);

// --- sound (synth_voice.cpp) ---
// Stereo audio of all notes as synth::render gives (lengthS plus the longest release, at most MAX_TAIL_S).
// beatS: the song's seconds per beat (a synced LFO). Each note's pan and fine tuning are its own; a sliding
// note (note_props) glides into its pitch, carrying the voice it took over on.
AudioPtr render(const Patch& patch, const std::vector<Note>& notes, int sr, double lengthS, double beatS = 0.5);
// one note with its release, stereo interleaved (live notes)
std::vector<float> renderNote(const Patch& patch, int pitch, int velocity, double durationS, int sr, double beatS = 0.5);
// how long a note's release rings (Env 1's release, at most MAX_TAIL_S)
double tailS(const Patch& patch);
// how long the patch's effects ring after its notes (delay echoes, reverb), at most 30 s; 0 with every effect off
double fxTailS(const Patch& patch, double beatS);

// --- a track ---
bool plays(const Track& track);  // does it play its patch (it has one, and nothing else plays)?
// a live note's renderer: the track's patch when it plays one, else its sampler's / Pad Kit's (sampler.h)
live::NoteRender noteRenderer(const Track& track);

// --- presets ---
struct Preset {
    std::string name, category, path;
    bool user = false;  // the user's own (in the data folder), not shipped with the program
};
extern const std::vector<const char*> CATEGORIES;  // "Bass", "Lead", "Pad", "Keys", "Pluck", "FX"
std::string shippedFolder();  // <the program's data>/presets/synth
std::string userFolder();     // <data>/presets/synth
void setShippedFolder(const std::string& dir);  // tests ("" = back to the usual one)
// every preset: the shipped ones, then the user's, each by category and name
std::vector<Preset> presets();
bool load(const std::string& path, Patch& out, std::string& error);
// save as the user's preset `name` in `category` (one of that name is replaced); `path`: where
bool save(const Patch& patch, const std::string& name, const std::string& category, std::string& path,
          std::string& error);

}  // namespace subsynth
