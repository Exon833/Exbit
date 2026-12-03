// The multisample sampler's zones and a Pad Kit pad's layers, edited (zone_editor.h).
#include "ui/zone_editor.h"

#include <algorithm>
#include <cmath>

#include "audio/file_io.h"
#include "audio/padkit.h"
#include "audio/sampler.h"
#include "core/util.h"
#include "ui/sampler_dialog.h"
#include "ui/theme.h"
#include "ui/toolkit/dialogs.h"
#include "ui/toolkit/layout.h"

namespace zone_editor {

namespace {
// a key's box: "C4 (60)"
ui::SpinBox* keyBox(ui::Widget* owner, const std::string& tip) {
    ui::SpinBox* box = sampler_dialog::SoundControls::number(owner, 0, 127, 0, "", tip);
    box->textFromValue = [](double v) { int k = (int)std::lround(v); return sampler::noteName(k) + " (" + std::to_string(k) + ")"; };
    box->valueFromText = [](const std::string& text, double& v) {
        size_t open = text.rfind('(');
        v = std::atof((open == std::string::npos ? text : text.substr(open + 1)).c_str());
        return true;
    };
    return box;
}
}  // namespace

// --- the map ---

ZoneMap::ZoneMap(ZoneEditor* editor) : editor_(editor) {
    setMinimumSize(256, 96);
    setCursor(ui::Cursor::Hand);
    setToolTip("The zones on the keys (across) and velocities (up): click one to edit it");
}

void ZoneMap::paint(Painter& p) {
    int w = width(), h = height();
    p.fillRect(Rect(0, 0, w, h), theme::c("base"));
    auto box = [&](const SampleZone& z) {
        int x0 = z.lowKey * w / 128, x1 = (z.highKey + 1) * w / 128;
        int y0 = (127 - z.highVelocity) * h / 128, y1 = (128 - z.lowVelocity) * h / 128;
        return Rect(x0, y0, std::max(2, x1 - x0), std::max(2, y1 - y0));
    };
    Color wave = theme::c("sample_wave");
    for (const SampleZone& z : editor_->zones) {
        Rect r = box(z);
        p.fillRect(r, wave.withAlpha(70));
        p.drawRect(r, wave);
        p.fillRect(Rect(std::min(w - 2, z.root * w / 128), r.y + r.h - 8, 2, 8), theme::c("text"));  // (its root: a tick)
    }
    Color line = theme::c("text").withAlpha(64);
    Font font = theme::dimmedFont();
    for (int c = 0; c < 128; c += 12) {  // (each C, over the zones, named every other octave)
        int x = c * w / 128;
        p.fillRect(Rect(x, 0, 1, h), line);
        if (c % 24 == 0) p.drawText(RectF((float)x + 3, 2, 40, 14), AlignLeft | AlignTop, sampler::noteName(c), font, theme::c("text"));
    }
    if (editor_->selected >= 0 && editor_->selected < (int)editor_->zones.size())
        p.drawRect(box(editor_->zones[(size_t)editor_->selected]), theme::c("text"), 2);  // (text on base: readable in every skin)
}

bool ZoneMap::mousePress(ui::MouseEvent& e) {
    int key = e.pos.x * 128 / std::max(1, width()), velocity = 127 - e.pos.y * 128 / std::max(1, height());
    const std::vector<SampleZone>& zones = editor_->zones;
    for (int i = (int)zones.size() - 1; i >= 0; i--)  // (the one drawn on top)
        if (key >= zones[(size_t)i].lowKey && key <= zones[(size_t)i].highKey && velocity >= zones[(size_t)i].lowVelocity &&
            velocity <= zones[(size_t)i].highVelocity) {
            editor_->list->setCurrentRow(i);
            return true;
        }
    return true;
}

// --- the editor ---

ZoneEditor::ZoneEditor(bool keys_) : keys(keys_) {
    ui::VBox* col = ui::vbox(this, 0, 6);
    auto top = std::make_unique<ui::HBox>();
    ui::HBox* row = top.get();
    col->addLayout(std::move(top), 1);
    row->setSpacing(8);
    if (keys) {
        map = add<ZoneMap>(this);
        row->addWidget(map, 2);
    }
    list = add<ui::ListWidget>();
    list->setToolTip(keys ? "The zones: each plays its sample on its keys and velocities" : "The pad's layers: each plays at its velocities");
    row->addWidget(list, 3);
    auto made = std::make_unique<ui::GridLayout>();
    ui::GridLayout* grid = made.get();
    row->addLayout(std::move(made));
    int at = 0;
    auto line = [&](const std::string& label, ui::SpinBox* a, ui::SpinBox* b) {
        grid->addWidget(add<ui::Label>(label), at, 0);
        grid->addWidget(a, at, 1);
        if (b) grid->addWidget(b, at, 2);
        at++;
    };
    if (keys) {
        lowKey = keyBox(this, "The lowest key it plays on");
        highKey = keyBox(this, "The highest key it plays on");
        line("Keys", lowKey, highKey);
    }
    lowVelocity = sampler_dialog::SoundControls::number(this, 0, 127, 0, "", "The softest velocity it plays at");
    highVelocity = sampler_dialog::SoundControls::number(this, 0, 127, 0, "", "The loudest velocity it plays at");
    line("Velocity", lowVelocity, highVelocity);
    tune = sampler_dialog::SoundControls::number(this, -48, 48, 2, " st", "Its tuning, added to the sampler's (semitones)");
    if (keys) {
        root = keyBox(this, "The key that plays its sample as it was recorded");
        line("Root, tune", root, tune);
    } else {
        line("Tune", tune, nullptr);
    }
    gain = sampler_dialog::SoundControls::number(this, -60, 24, 1, " dB", "Its volume, added to the sampler's");
    line("Volume", gain, nullptr);
    sequencePosition = sampler_dialog::SoundControls::number(this, 1, 100, 0, "", "Round robin: the turn it plays on…");
    sequenceLength = sampler_dialog::SoundControls::number(this, 1, 100, 0, "", "…of this many notes (1: every note)");
    sequencePosition->setPrefix("turn ");
    sequenceLength->setPrefix("of ");
    line("Round robin", sequencePosition, sequenceLength);
    grid->setRowStretch(at, 1);  // (the rows together at the top)
    auto buttons = std::make_unique<ui::HBox>();
    ui::HBox* bar = buttons.get();
    col->addLayout(std::move(buttons));
    bar->setSpacing(6);
    addButton = ui::pushButton(this, "Add samples\xe2\x80\xa6", [this] { chooseSamples(); });
    addButton->setToolTip(keys ? "More samples, each a zone (the sampler's own sample becomes the first)"
                               : "More samples on this pad, each a layer (its own sample becomes the first)");
    removeButton = ui::pushButton(this, "Remove", [this] {
        if (selected < 0 || selected >= (int)zones.size()) return;
        std::vector<SampleZone> left = zones;
        left.erase(left.begin() + selected);
        apply(left);
    });
    removeButton->setToolTip(keys ? "Remove the selected zone" : "Remove the selected layer");
    bar->addWidget(addButton);
    bar->addWidget(removeButton);
    if (keys) {
        spreadKeysButton = ui::pushButton(this, "Spread keys", [this] { apply(sampler::spreadKeys(zones)); });
        spreadKeysButton->setToolTip("Each key to the zone with the nearest root (half way between two roots)");
        bar->addWidget(spreadKeysButton);
    }
    spreadVelocitiesButton = ui::pushButton(this, "Velocity layers", [this] { apply(sampler::spreadVelocities(zones)); });
    spreadVelocitiesButton->setToolTip("Split the velocities evenly, in the list's order (the first the softest)");
    roundRobinButton = ui::pushButton(this, "Round robin", [this] { apply(sampler::roundRobin(zones)); });
    roundRobinButton->setToolTip("The zones take turns, note by note, in the list's order");
    bar->addWidget(spreadVelocitiesButton);
    bar->addWidget(roundRobinButton);
    bar->addStretch(1);
    if (keys) {
        importButton = ui::pushButton(this, "Import SFZ / SF2\xe2\x80\xa6", [this] {
            if (importInstrument) importInstrument();
        });
        importButton->setToolTip("An SFZ or SoundFont instrument's zones (replacing these)");
        bar->addWidget(importButton);
    }
    list->currentRowChanged.connect([this](int r) { select(r); });
    for (ui::SpinBox* b : {lowKey, highKey, root, lowVelocity, highVelocity, tune, gain, sequencePosition, sequenceLength})
        if (b) b->valueChanged.connect([this](double) { edited(); });
    refresh();
}

std::string ZoneEditor::describe(const SampleZone& z, bool keys) {
    std::string text;
    if (keys) text = sampler::noteName(z.lowKey) + "\xe2\x80\x93" + sampler::noteName(z.highKey) + "  ";
    text += "vel " + std::to_string(z.lowVelocity) + "\xe2\x80\x93" + std::to_string(z.highVelocity);
    if (keys) text += "  root " + sampler::noteName(z.root);
    if (z.sequenceLength > 1) text += "  turn " + std::to_string(z.sequencePosition) + "/" + std::to_string(z.sequenceLength);
    return text + "  " + (z.sample ? z.sample->name : std::string("(no sample)"));
}

void ZoneEditor::show(const SamplerSettings& s) {
    zones = s.zones;
    mainSample_ = s.sample;
    mainRoot_ = s.root;
    refresh();
}

void ZoneEditor::refresh() {
    int wanted = selected;  // (clearing the list unselects)
    list->clear();
    for (const SampleZone& z : zones) {
        ui::ListWidget::Item item;
        item.text = item.tooltip = describe(z, keys);  // (the whole row, when a long name is cut)
        list->addItem(item);
    }
    selected = zones.empty() ? -1 : std::min(std::max(0, wanted), (int)zones.size() - 1);
    if (selected >= 0) list->setCurrentRow(selected);
    select(selected);
}

void ZoneEditor::select(int zone) {
    selected = zone >= 0 && zone < (int)zones.size() ? zone : -1;
    bool any = selected >= 0;
    SampleZone z = any ? zones[(size_t)selected] : SampleZone();
    const std::pair<ui::SpinBox*, double> values[] = {
        {lowKey, z.lowKey}, {highKey, z.highKey}, {root, z.root}, {lowVelocity, z.lowVelocity}, {highVelocity, z.highVelocity},
        {tune, z.tune}, {gain, z.gainDb}, {sequencePosition, z.sequencePosition}, {sequenceLength, z.sequenceLength}};
    for (auto& [box, v] : values)
        if (box) box->setValueSilently(v), box->setEnabled(any);
    removeButton->setEnabled(any);
    for (ui::Button* b : {spreadKeysButton, spreadVelocitiesButton, roundRobinButton})
        if (b) b->setEnabled(zones.size() > 1);
    if (map) map->update();
}

void ZoneEditor::edited() {
    if (selected < 0 || selected >= (int)zones.size()) return;
    SampleZone& z = zones[(size_t)selected];
    if (keys) {
        z.lowKey = lowKey->intValue(), z.highKey = std::max(z.lowKey, highKey->intValue()), z.root = root->intValue();
        highKey->setValueSilently(z.highKey);
    }
    z.lowVelocity = lowVelocity->intValue(), z.highVelocity = std::max(z.lowVelocity, highVelocity->intValue());
    highVelocity->setValueSilently(z.highVelocity);
    z.tune = tune->value(), z.gainDb = gain->value();
    z.sequenceLength = sequenceLength->intValue();
    z.sequencePosition = std::min(z.sequenceLength, sequencePosition->intValue());
    sequencePosition->setValueSilently(z.sequencePosition);
    list->setItemText(selected, describe(z, keys));
    if (map) map->update();
    util::debugf("zone editor: zone %d: keys %d-%d, velocities %d-%d, root %d, turn %d of %d", selected + 1, z.lowKey,
                 z.highKey, z.lowVelocity, z.highVelocity, z.root, z.sequencePosition, z.sequenceLength);
    if (changed) changed();
}

void ZoneEditor::apply(std::vector<SampleZone> made) {
    zones = std::move(made);
    refresh();
    if (changed) changed();
}

void ZoneEditor::addSamples(const std::vector<ClipPtr>& samples) {
    std::vector<SampleZone> made = zones;
    if (made.empty() && mainSample_) {  // (the sound's own sample: the first zone)
        SampleZone first = sampler::newZone(mainSample_);
        first.root = mainRoot_;
        made.push_back(first);
    }
    for (const ClipPtr& sample : samples) {
        if (!sample) continue;
        SampleZone z = sampler::newZone(sample);
        if (!keys) z.root = mainRoot_;  // (a pad's layers sound at its own pitch)
        made.push_back(z);
    }
    selected = (int)made.size() - 1;
    apply(made);
}

void ZoneEditor::dragEnter(ui::DragEvent& e) { e.accepted = e.data && !e.data->files.empty(); }

void ZoneEditor::drop(ui::DragEvent& e) {
    if (!e.data || e.data->files.empty()) return;
    e.accepted = true;
    addFiles(e.data->files);
}

void ZoneEditor::chooseSamples() {
    std::string patterns;
    for (const std::string& e : file_io::AUDIO_EXTENSIONS) patterns += (patterns.empty() ? "*" : " *") + e;
    addFiles(ui::files::openFiles(window(), keys ? "Samples for zones" : "Samples for layers", "",
                                  "Audio files (" + patterns + ")"));
}

void ZoneEditor::addFiles(const std::vector<std::string>& paths) {
    std::vector<ClipPtr> samples;
    std::string errors;
    for (const std::string& path : paths) {
        std::string error;
        ClipPtr clip = padkit::loadSample(path, error);
        if (clip) samples.push_back(clip);
        else errors += util::baseName(path) + ": " + error + "\n";
    }
    // (keys not mapped yet, every zone on every key: each on the keys nearest its root, as its file name says)
    bool unmapped = std::all_of(zones.begin(), zones.end(), [](const SampleZone& z) { return z.lowKey == 0 && z.highKey == 127; });
    if (!samples.empty()) addSamples(samples);
    if (!samples.empty() && keys && unmapped && zones.size() > 1) apply(sampler::spreadKeys(zones));
    if (!errors.empty()) ui::msg::warning(window(), "Cannot load file", errors);
}

}  // namespace zone_editor
