// Options → Cue output (cue_output.h): the choice remembered, handed to the engine, shown as a menu.
#include "ui/cue_output.h"

#include <string>

#include "audio/engine.h"
#include "core/util.h"

namespace cue_output {

void apply(audio::Engine& engine) {
    int pair = settings::get(OUTPUT_KEY).toInt(-1);
    if (pair < 0 || pair % 2) pair = -1;  // (a damaged setting: off)
    engine.previewOutput = settings::get(PREVIEW_KEY).toBool(true) ? pair : -1;
    engine.clickOutput = settings::get(METRONOME_KEY).toBool(false) ? pair : -1;
    util::debugf("cue output: pair %d, preview on it %d, metronome on it %d (the device has %d outputs)\n", pair,
                 engine.previewOutput.load(), engine.clickOutput.load(), engine.channels);
}

void fillMenu(ui::Menu* menu, audio::Engine& engine) {
    menu->clear();
    int pair = settings::get(OUTPUT_KEY).toInt(-1);
    auto choose = [&engine](int first) {
        settings::set(OUTPUT_KEY, first);
        apply(engine);
    };
    menu->addCheckable("Off: with the mix on Out 1/2", pair < 0, [choose](bool) { choose(-1); })->tooltip =
        "The Explorer's preview and the metronome play with the mix";
    int pairs = std::max(engine.channels, pair + 2);  // (the one chosen even if this device hasn't it)
    for (int first = 2; first + 1 < pairs; first += 2) {
        std::string name = "Out " + std::to_string(first + 1) + "/" + std::to_string(first + 2);
        bool there = first + 1 < engine.channels;
        ui::Action* a = menu->addCheckable(name + (there ? "" : " (not on this device: with the mix for now)"),
                                           first == pair, [choose, first](bool) { choose(first); });
        a->tooltip = "Pre-listen on " + name + " (headphones), apart from the mix";
    }
    if (engine.channels <= 2)
        menu->addAction("(This device has only Out 1/2)")->setEnabled(false);
    menu->addSeparator();
    menu->addCheckable("Explorer preview on the cue output", settings::get(PREVIEW_KEY).toBool(true), [&engine](bool on) {
        settings::set(PREVIEW_KEY, on);
        apply(engine);
    })->tooltip = "Samples clicked in the Explorer play on the cue output, not in the mix";
    menu->addCheckable("Metronome on the cue output", settings::get(METRONOME_KEY).toBool(false), [&engine](bool on) {
        settings::set(METRONOME_KEY, on);
        apply(engine);
    })->tooltip = "The click plays on the cue output only (a drummer's headphones), never in the mix";
}

}  // namespace cue_output
