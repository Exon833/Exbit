// exbit --render: a project rendered to an audio file (or its stems to a folder) from the command line, with no
// window (FL Studio's /R): for batches of songs and for checking renders in scripts.
//
//   exbit --render song.json [-o out.wav | -o folder] [--format wav24|wav16|wav32|flac|mp3|ogg] [--rate 44100]
//                            [--mono] [--dither] [--normalize off|peak|-14|-16|-23] [--tail ring|cut|wrap] [--stems]
//                            [--with-effects]
//
// The project opens as it does in the program (its plugins loaded; the toolkit headless, as exbit --tui), and File →
// Render project… or Export stems… does the rest (mix_export.h), with the choices given here instead of its windows.
// Without -o the file goes next to the project ("song (mix).wav"; stems: a folder "song (stems)"). What it did goes
// to stdout; exit code 0 when written, 1 when it couldn't be (said why on stderr), 2 for arguments it doesn't know
// (the usage then).
#pragma once
#include <string>
#include <vector>

namespace render_cli {
std::string usage();
// the arguments after --render; the exit code (the toolkit already made headless: main.cpp)
int run(const std::vector<std::string>& args);
}  // namespace render_cli
