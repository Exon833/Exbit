// The zones of the multisample sampler (audio/sampler.h MULTISAMPLE) and a Pad Kit pad's layers, edited: in the
// sampler's window (keys: a map of the zones, keys across and velocities up, a list and the selected zone's keys,
// velocities, root, tuning, volume and round robin) and the Pad Kit's (a pad's layers: the same without the keys).
// Buttons: Add samples… (or drop sound files on it; the sampler's own sample becomes the first zone), Remove, Spread keys (each key to the
// nearest root), Velocity layers (0…127 split evenly, in the list's order), Round robin (the zones take turns), and
// in the sampler's window Import SFZ / SF2… (importers/sampler_import.h).
//
// IN THE TERMINAL (exbit --tui) the list is a list, the boxes rows and the buttons buttons (the map, a picture,
// isn't drawn: the list says the same).
#pragma once
#include <functional>
#include <string>
#include <vector>

#include "model/model.h"
#include "ui/toolkit/controls.h"

namespace zone_editor {

class ZoneEditor;

// the zones as boxes on the keys (across, C-1 … G9) and velocities (up): the selected one outlined; a click selects
class ZoneMap : public ui::Widget {
public:
    explicit ZoneMap(ZoneEditor* editor);
    void paint(Painter& p) override;
    bool mousePress(ui::MouseEvent& e) override;

private:
    ZoneEditor* editor_;
};

class ZoneEditor : public ui::Widget {
public:
    // keys: the sampler's (key ranges, roots, the map); else a pad's layers (on the pad's root, every key)
    explicit ZoneEditor(bool keys);
    const bool keys;
    std::vector<SampleZone> zones;
    int selected = -1;
    void show(const SamplerSettings& s);             // its zones (not a change)
    void select(int zone);                            // its values in the boxes
    void apply(std::vector<SampleZone> made);         // the zones replaced: a change
    void addSamples(const std::vector<ClipPtr>& samples);  // after the others (the first: the sound's own sample)
    void chooseSamples();                             // Add samples…: asks for sound files
    // sound files added (those that can't be loaded named in a message); the sampler's zones on no keys yet: each
    // then on the keys nearest its root (Spread keys)
    void addFiles(const std::vector<std::string>& paths);
    void dragEnter(ui::DragEvent& e) override;        // sound files dropped on it: addFiles
    void drop(ui::DragEvent& e) override;
    std::function<void()> changed;                    // zones changed (`zones` holds them)
    std::function<void()> importInstrument;           // Import SFZ / SF2… (the sampler's window sets it)
    static std::string describe(const SampleZone& z, bool keys);  // a list row: "C3–B3  vel 0–127  root C3  piano.wav"

    ZoneMap* map = nullptr;
    ui::ListWidget* list;
    ui::SpinBox *lowKey = nullptr, *highKey = nullptr, *root = nullptr, *lowVelocity, *highVelocity, *tune, *gain,
                *sequencePosition, *sequenceLength;
    ui::Button *addButton, *removeButton, *spreadKeysButton = nullptr, *spreadVelocitiesButton, *roundRobinButton,
        *importButton = nullptr;

private:
    ClipPtr mainSample_;  // the sound's own sample, and its root: the first zone once samples are added
    int mainRoot_ = 60;
    void refresh();       // the list, the map and the boxes as `zones` has them
    void edited();        // a box changed the selected zone
};

}  // namespace zone_editor
