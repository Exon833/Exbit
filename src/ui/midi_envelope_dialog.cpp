// Right-click a MIDI clip → MIDI envelopes… (model/midi_envelopes.h).
#include "ui/midi_envelope_dialog.h"

#include <algorithm>
#include <cmath>

#include "core/util.h"
#include "model/midi_envelopes.h"
#include "ui/toolkit/layout.h"

std::function<bool(MidiEnvelopeDialog&)> MidiEnvelopeDialog::testRun;

MidiEnvelopeDialog::MidiEnvelopeDialog(ui::Window* parent, const Clip& clip)
    : ui::Dialog(parent, "MIDI envelopes: " + clip.name, 400, 460) {
    if (auto had = std::atomic_load(&clip.midiEnvelopes))
        for (const MidiEnvelope& e : *had) edited_[e.controller] = e;
    auto* col = ui::styleRoom(ui::vbox(this, 10, 6), computedStyle());
    auto* hint = add<ui::Label>("Its own curves, sent with its notes to the instrument (s from the clip's start):");
    hint->setProperty("hint", "true");
    col->addWidget(hint);
    auto formLayout = std::make_unique<ui::FormLayout>();
    ui::FormLayout* form = formLayout.get();
    col->addLayout(std::move(formLayout));
    controller = add<ui::SpinBox>();
    controller->setRange(0, midi_envelopes::PITCH_BEND);
    controller->textFromValue = [](double v) { return midi_envelopes::controllerName((int)v); };
    controller->setValueSilently(edited_.empty() ? 1 : edited_.begin()->first);
    controller->setToolTip("A control change 0…127 (1 modulation, 11 expression, 74 brightness…), or Pitch bend above 127");
    controller->valueChanged.connect([this](double) { showController(); });
    form->addRow("Controller", controller);
    ownLength = add<ui::SpinBox>();
    ownLength->setRange(0, 3600);
    ownLength->setDecimals(3);
    ownLength->setSuffix(" s");
    ownLength->textFromValue = [](double s) { return s <= 0 ? std::string("follows the clip") : util::format("%.3f s", s); };
    ownLength->setToolTip("Unlinked: it repeats on this length of its own (a 4-bar sweep over a 1-bar loop); 0 follows the clip");
    ownLength->valueChanged.connect([this](double s) { current().loopS = s; });
    form->addRow("Own length", ownLength);
    list = add<ui::ListWidget>();
    list->setSizePolicy(ui::SizePolicy::Expanding, ui::SizePolicy::Expanding);
    list->currentRowChanged.connect([this](int row) {
        const auto& points = current().points;
        if (row < 0 || row >= (int)points.size()) return;
        time->setValueSilently(points[(size_t)row].t);
        value->setValueSilently(midi_envelopes::messageValue(current().controller, points[(size_t)row].v));
    });
    col->addWidget(list, 1);
    auto pointLayout = std::make_unique<ui::FormLayout>();
    ui::FormLayout* pointForm = pointLayout.get();
    col->addLayout(std::move(pointLayout));
    time = add<ui::SpinBox>();
    time->setRange(0, 24 * 3600.0);
    time->setDecimals(3);
    time->setSingleStep(0.1);
    time->setSuffix(" s");
    pointForm->addRow("Time", time);
    value = add<ui::SpinBox>();
    pointForm->addRow("Value", value);
    auto row = std::make_unique<ui::HBox>();
    row->setSpacing(6);
    addButton = add<ui::Button>("Add");
    addButton->setToolTip("A point at this time and value (one at that very time: changed)");
    addButton->clicked.connect([this] { addPoint(); });
    removeButton = add<ui::Button>("Remove");
    removeButton->clicked.connect([this] { removePoint(); });
    row->addWidget(addButton);
    row->addWidget(removeButton);
    col->addLayout(std::move(row));
    auto* buttons = add<ui::ButtonBox>(ui::ButtonBox::Ok | ui::ButtonBox::Cancel);
    buttons->accepted.connect([this] { accept(); });
    buttons->rejected.connect([this] { reject(); });
    col->addWidget(buttons);
    // (Return in the fields adds the point typed: type a time, Tab, a value, Return; OK when done)
    if (ui::Button* ok = buttons->button(ui::ButtonBox::Ok)) ok->setDefault(false);
    addButton->setDefault(true);
    showController();
    time->setFocus();
}

// the envelope of the controller chosen (made empty the first time)
MidiEnvelope& MidiEnvelopeDialog::current() {
    int number = (int)controller->value();
    MidiEnvelope& envelope = edited_[number];
    envelope.controller = number;
    return envelope;
}

// the value typed, as the envelope's 0…1
double MidiEnvelopeDialog::typedValue() const {
    if ((int)controller->value() != midi_envelopes::PITCH_BEND) return value->value() / 127.0;
    double bend = value->value();
    return 0.5 + (bend < 0 ? bend / 16384.0 : bend / 16382.0);
}

// the list and the fields for the controller chosen
void MidiEnvelopeDialog::showController() {
    bool bend = (int)controller->value() == midi_envelopes::PITCH_BEND;
    value->setRange(bend ? -8192 : 0, bend ? 8191 : 127);
    value->setValueSilently(bend ? 0 : 64);
    const MidiEnvelope& envelope = current();
    ownLength->setValueSilently(envelope.loopS);
    list->clear();
    for (const AutoPoint& p : envelope.points)
        list->addItem(util::format("%9.3f s    %d", p.t, midi_envelopes::messageValue(envelope.controller, p.v)));
    if (envelope.points.empty()) {
        ui::ListWidget::Item none;
        none.text = "(no points: this controller is left alone)";
        none.enabled = false;
        none.selectable = false;
        list->addItem(none);
    }
    removeButton->setEnabled(!envelope.points.empty());
}

// a point at the time and value typed
void MidiEnvelopeDialog::addPoint() {
    std::vector<AutoPoint>& points = current().points;
    AutoPoint p{time->value(), std::min(1.0, std::max(0.0, typedValue())), 0.0};
    auto same = std::find_if(points.begin(), points.end(), [&](const AutoPoint& q) { return q.t == p.t; });
    if (same != points.end())
        same->v = p.v;
    else
        points.insert(std::upper_bound(points.begin(), points.end(), p.t, [](double t, const AutoPoint& q) { return t < q.t; }), p);
    showController();
    for (size_t i = 0; i < points.size(); ++i)
        if (points[i].t == p.t) list->setCurrentRow((int)i);
    util::debugf("MIDI envelope %s: a point at %.3f s, %d (%zu points)\n", midi_envelopes::controllerName(current().controller).c_str(),
                 p.t, midi_envelopes::messageValue(current().controller, p.v), points.size());
}

// the point chosen in the list, gone
void MidiEnvelopeDialog::removePoint() {
    std::vector<AutoPoint>& points = current().points;
    int row = list->currentRow();
    if (row < 0 || row >= (int)points.size()) return;
    points.erase(points.begin() + row);
    showController();
    if (!points.empty()) list->setCurrentRow(std::min(row, (int)points.size() - 1));
}

// the envelopes with points, by controller
std::vector<MidiEnvelope> MidiEnvelopeDialog::envelopes() const {
    std::vector<MidiEnvelope> out;
    for (auto& [number, envelope] : edited_)
        if (!envelope.points.empty()) out.push_back(envelope);
    return out;
}

bool MidiEnvelopeDialog::run() {
    if (testRun) return testRun(*this);
    return exec() == Accepted;
}

namespace midi_envelope_dialog {

// the dialog, and the clip's envelopes replaced on OK
bool edit(ui::Window* parent, const ClipPtr& clip) {
    if (!clip || clip->kind != Kind::Midi) return false;
    MidiEnvelopeDialog dialog(parent, *clip);
    if (!dialog.run()) return false;
    std::vector<MidiEnvelope> made = dialog.envelopes();
    std::atomic_store(&clip->midiEnvelopes, made.empty() ? midi_envelopes::Envelopes()
                                                         : std::make_shared<const std::vector<MidiEnvelope>>(made));
    util::debugf("MIDI envelopes: %zu on \"%s\"\n", made.size(), clip->name.c_str());
    return true;
}

}  // namespace midi_envelope_dialog
