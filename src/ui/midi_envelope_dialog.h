// Right-click a MIDI clip → MIDI envelopes… (model/midi_envelopes.h): the clip's own envelopes for a control change
// or pitch bend. Choose the controller (0…127, or Pitch bend above 127), its own length (0: it follows the clip), and
// type its points as a list (time from the clip's start, value as the MIDI message carries it). The window's and the
// terminal's way alike (it reaches the TUI as every dialog does).
#pragma once
#include <functional>
#include <map>
#include <vector>

#include "model/model.h"
#include "ui/toolkit/controls.h"
#include "ui/toolkit/dialogs.h"

class MidiEnvelopeDialog : public ui::Dialog {
public:
    MidiEnvelopeDialog(ui::Window* parent, const Clip& clip);
    std::vector<MidiEnvelope> envelopes() const;  // as edited (those without points left out)
    ui::SpinBox* controller;  // 0…127, PITCH_BEND
    ui::SpinBox* ownLength;   // s; 0: follows the clip
    ui::ListWidget* list;
    ui::SpinBox* time;        // s from the clip's start
    ui::SpinBox* value;       // 0…127 (a control change), -8192…8191 (pitch bend)
    ui::Button *addButton, *removeButton;
    void showController();    // the list and fields for the controller chosen
    void addPoint();          // a point at the time and value typed (replacing one at that very time)
    void removePoint();       // the point chosen in the list
    bool run();               // shown (modal): true on OK
    static std::function<bool(MidiEnvelopeDialog&)> testRun;  // tests: instead of showing it

private:
    std::map<int, MidiEnvelope> edited_;  // by controller
    MidiEnvelope& current();
    double typedValue() const;            // the value typed, as 0…1
};

namespace midi_envelope_dialog {
// the dialog for `clip`; on OK its envelopes are replaced (the audio thread reads them). True if changed.
bool edit(ui::Window* parent, const ClipPtr& clip);
}  // namespace midi_envelope_dialog
