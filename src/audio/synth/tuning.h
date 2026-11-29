// The built-in synth's tuning (Patch::tuning; none: equal temperament): a Scala scale and keyboard map turning each
// key into the pitch it plays. Formats as huygens-fokker.org/scala/scl_format.html and the Scala help's "Keyboard
// mappings" give them:
//   .scl: '!' lines are comments; a description line; the number of pitches; then a pitch a line, cents when it
//     has a period ("408.0"), else a ratio ("5/4", "2" for 2/1), anything after it ignored. 1/1 is implied, the
//     last pitch is the period the scale repeats at.
//   .kbm: map size (0: every key the next degree), first and last key to retune, the middle key (playing the
//     mapping's first entry, degree 0 with no mapping), the reference key, its frequency, the degree a map's
//     repeat moves by (0: the scale's size), then one degree a key from the middle key on ('x': plays nothing).
// No map: key 60 plays 1/1 at 261.6256 Hz (Scala's own default), so a 12-note equal scale is the synth untuned.
// Pitches are MIDI semitones, fractional; bend, glide and key tracking work on them as on any other.
#pragma once
#include <string>
#include <vector>

namespace subsynth {

struct Tuning {
    std::string name;             // what the window shows (its files' names)
    std::string description;      // the scale's own
    std::string scaleText, mapText;  // the files as read (a patch saves these and reads them again)
    std::vector<double> cents = {100, 200, 300, 400, 500, 600, 700, 800, 900, 1000, 1100, 1200};  // degrees 1…n
    int mapSize = 0, middle = 60, referenceKey = 60, octaveDegree = 0;
    double referenceHz = 261.625565300598634;  // (middle C in equal temperament, A 440)
    std::vector<int> mapping;      // a degree a key from the middle on (-1: none; past its end: none)
};

// a .scl file's text into `out` (its scale; its map kept); false and why (`out` untouched) when it can't be read
bool readScale(const std::string& text, Tuning& out, std::string& error);
// a .kbm file's text into `out` (its map; its scale kept); false and why (`out` untouched) when it can't be read
bool readKeyboardMap(const std::string& text, Tuning& out, std::string& error);
// a Scala file's lines that aren't comments ('!'), each trimmed, empty ones kept (tuning_lines.cpp)
std::vector<std::string> scalaLines(const std::string& text);
// the pitch `key` plays, in MIDI semitones (0…140); NaN: the map gives it no note
double tunedPitch(const Tuning& tuning, int key);

}  // namespace subsynth
