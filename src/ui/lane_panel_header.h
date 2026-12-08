// THE HEADER (the redesign, Exbit-Style.svg; lane_panel_header.cpp): a track's row is its type icon (waveform:
// audio, sine: MIDI), M S / ● FX (2 × 2), two upright meters with the volume fader across their foot, its name at
// the top right, and automation (show / hide its lanes) and ✕ at the bottom right. The master's row is the same
// without the icon, S and ●; an automation lane's row is its icon, "<Track> - <Parameter>" and ✕. Their icons are
// data/icons' (copied from the design); a missing file: a word instead. What the old rows had and the design leaves
// out is on the row's right-click menu (LanePanel::fillMixerMenu) or in a tooltip (the fader's dB).
#pragma once
#include <memory>
#include <string>

#include "ui/toolkit/controls.h"

namespace header {
struct Parts {  // a row's controls (null: none)
    ui::Widget *icon = nullptr, *buttons[4] = {nullptr, nullptr, nullptr, nullptr};  // [top left, top right, …]
    ui::Widget *meter = nullptr, *slider = nullptr, *name = nullptr, *automation = nullptr, *remove = nullptr;
    ui::Widget* groupBar = nullptr;
    ui::Widget* wide = nullptr;  // (across the bottom row, from the buttons to automation: "Choose instrument")
    ui::Widget* below = nullptr; // (under the row's 48 px, as wide as it: the master scope while shown)
};
int buttonSize();                                   // --header-button-size (16)
std::string iconSvg(const std::string& name);       // data/icons/<name>.svg ("": missing)
void setIcon(ui::Button* button, const std::string& name, const std::string& fallback);
ui::Widget* typeIcon(ui::Widget* row, const std::string& name, const std::string& tooltip);
void apply(ui::Widget* row, const Parts& parts);    // where the design has them
std::shared_ptr<Parts> place(ui::Widget* row, const Parts& parts);  // apply(), again on every resize
}  // namespace header
