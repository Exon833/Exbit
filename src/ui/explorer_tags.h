// The Explorer's tags (FL Studio's and Live's browser tags): words of your own on any file it shows (a sample, a
// MIDI file, a track preset), kept with the program's settings ("explorer/tags": path → its tags). A FAVOURITE (★)
// is a file with the tag "favourite". Each tag is also a COLLECTION: a place in the Explorer's folder box listing
// its files. Search finds files by their tags too (explorer::search: a word, or tag:name).
//
// Tags are lower case, trimmed, never empty and never repeated on one file; a file left without tags leaves the
// store. Files that have gone keep their tags (they come back if the file does) but are left out of the lists.
// GUI thread (read once from the settings, then kept; every change saved at once).
#pragma once
#include <string>
#include <vector>

namespace explorer_tags {

extern const char* const KEY;        // "explorer/tags" (the settings key)
extern const char* const FAVOURITE;  // "favourite"

std::vector<std::string> of(const std::string& path);                 // a file's tags (none: empty)
void set(const std::string& path, const std::vector<std::string>& tags);  // (cleaned as above; none: forgotten)
std::vector<std::string> parse(const std::string& text);              // "Drums, Kick ,, drums" → {"drums", "kick"}
std::string join(const std::vector<std::string>& tags);               // {"drums", "kick"} → "drums, kick"
bool isFavourite(const std::string& path);
void setFavourite(const std::string& path, bool on);
std::string shown(const std::string& path);                          // its tags but ★ as the rows show them: "#drums #kick"
std::vector<std::string> all();                                       // every tag in use, sorted
std::vector<std::string> files(const std::string& tag);               // the files with it that exist, by name
void reload();                                                        // read the settings again (tests)

}  // namespace explorer_tags
