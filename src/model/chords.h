// Harmony for the MIDI editor: a chord's name from its pitches (the toolbar's chord name), chord progressions as
// scale degrees (the Stacks and Riff generators, model/note_tools.h), the chord built on a degree, and voice
// leading (the next chord's inversion that moves least: Stamp ▾'s Voice-led, Stacks). No GUI code.
//
// Naming matches the pitch classes against chord templates with each pitch class tried as the root; the lowest
// note picks between equal matches and, when it isn't the root, is named after a slash ("C/E"). Voice leading
// tries every inversion of the chord, an octave up or down, and keeps the one with the least total movement
// (the sum of each voice's semitones, lowest to lowest: Tymoczko's taxicab measure).
#pragma once
#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace chords {

// the chord's name ("C", "Am7", "G7/B"); "" for fewer than two pitch classes or no known chord
std::string name(const std::vector<int>& pitches);
// `count` scale degrees (0 = I … 6 = VII), from I: likely moves (I → IV, V, vi…), more surprising ones as
// `adventure` goes from 0 to 1; the same `seed`, the same progression
std::vector<int> progression(uint32_t seed, int count, double adventure);
// the chord of `notes` notes stacked in thirds on `degree` of the scale (`key` its root pitch class; `scale` its
// pitch classes, empty: major), its root in the octave from `low`, lowest first
std::vector<int> onDegree(int degree, int key, const std::set<int>& scale, int low, int notes = 3);
// `chord` (any voicing) moved to the inversion and octave nearest `previous` (empty: as it is), lowest first
std::vector<int> voiceLead(const std::vector<int>& previous, std::vector<int> chord);

}  // namespace chords
