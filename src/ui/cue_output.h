// Options → Cue output: pre-listening on headphones (Live's Cue Out). The Explorer's preview, and if chosen the
// metronome, play on another output pair of the device (Out 3/4…) instead of with the mix on Out 1/2, so what the
// audience (or the recording) hears isn't touched; each at its own level, not the master's volume, never metered
// (audio/engine.h CUE OUTPUT). Remembered between runs (the settings: "options/cue_output", the pair's first output
// 0-based, -1 off; "options/cue_preview", "options/cue_metronome"). A pair the device in use hasn't (a smaller
// device plugged in since): with the mix, as when it is off, until that device is back.
#pragma once
#include "ui/toolkit/menu.h"

namespace audio { class Engine; }

namespace cue_output {
constexpr const char* OUTPUT_KEY = "options/cue_output";
constexpr const char* PREVIEW_KEY = "options/cue_preview";
constexpr const char* METRONOME_KEY = "options/cue_metronome";
// the remembered choice to the engine (at start, and when changed)
void apply(audio::Engine& engine);
// the submenu: Off, each pair of the device beyond 1/2, then what goes there (filled each time it opens)
void fillMenu(ui::Menu* menu, audio::Engine& engine);
}  // namespace cue_output
