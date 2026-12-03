// SFZ and SoundFont 2 (.sf2) instruments into the built-in multisample sampler (audio/sampler.h MULTISAMPLE). No
// GUI (the sampler's window: Import SFZ / SF2…; the instrument menu's "Built-in sampler…" opens them too).
//
// SFZ (sfzformat.com): <control> (default_path), <global>, <master>, <group> and <region> headers, each level's
// opcodes the default of the levels below it; comments (// and /* */), #define $NAME value and #include "file".
// Read per region: sample, key, lokey, hikey, pitch_keycenter (numbers or names: c4 = 60), lovel, hivel, tune
// (cents), transpose, volume (dB), offset, end, loop_mode (no_loop, one_shot, loop_continuous, loop_sustain),
// loop_start, loop_end, seq_length, seq_position, trigger (attack only); for the whole instrument the first
// region's ampeg_attack, ampeg_decay, ampeg_sustain, ampeg_release and amp_veltrack. Anything else is listed as
// not used (with how many times), and regions that can't play (a missing file, a generated *sine, a release
// trigger) as skipped.
//
// SF2 (SoundFont 2.04): a preset (by its place in the file: sf2Presets) and its instruments' zones: key and
// velocity ranges (a preset zone's narrowing its instrument's), the sample's root (overridingRootKey, else its own
// pitch) and pitch correction, coarse and fine tuning (the preset's added), initial attenuation, the address
// offsets, sampleModes (looping or not) and, for the whole instrument, the first zone's volume envelope. Stereo
// pairs become one stereo sample. Other generators and every modulator are listed as not used. The samples are
// 16-bit (shortcut: a 24-bit file's sm24 low bytes are left out; upgrade: add them to smpl's values).
//
// A sample's loop end becomes the zone's end (the sampler loops from its loop start to its end), so a looped
// zone's release plays its loop, not the sample's tail after it. Bad files never crash: a message instead.
#pragma once
#include <string>
#include <vector>

#include "model/model.h"

namespace sampler_import {

struct Loaded {
    SamplerPtr settings;               // null: nothing could be played (`error` says why)
    std::vector<std::string> skipped;  // what was left out or not used
    std::string error;
};

// is it an instrument file this reads (.sfz, .sf2)?
bool isInstrumentFile(const std::string& path);
// an .sfz or .sf2 file (preset: an .sf2's, by its place in sf2Presets) as a multisample sampler's settings
Loaded load(const std::string& path, int preset = 0);
// an .sf2 file's presets ("000:001 Grand Piano": bank:program name), in the file's order; empty and `error` if none
std::vector<std::string> sf2Presets(const std::string& path, std::string& error);

}  // namespace sampler_import
