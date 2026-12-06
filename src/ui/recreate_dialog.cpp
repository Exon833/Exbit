// The "Recreate with AI" window (recreate_dialog.h).
#include "ui/recreate_dialog.h"

#include <cmath>
#include <cstdio>

#include "audio/padkit.h"
#include "core/util.h"
#include "ui/toolkit/layout.h"

namespace recreate_dialog {

const int BUDGET_SECONDS[5] = {10, 30, 60, 120, 300};

namespace {
// "30 s", "2 min"
std::string budgetText(int seconds) { return seconds < 60 ? std::to_string(seconds) + " s" : std::to_string(seconds / 60) + " min"; }
// why the CPU does the work (no GPU here, or Vulkan switched off)
std::string noGpuNote() { return "No GPU: " + gpu::unavailableReason() + ". Running on the CPU. "; }
}  // namespace

// the rows of the window (recreate_dialog.h); the clip's sound kept for the A/B
RecreateDialog::RecreateDialog(ui::Window* parent, ClipPtr clip_, audio::Engine& engine_)
    : ui::Dialog(parent, "Recreate with AI", 560, 360), clip(std::move(clip_)), engine(engine_) {
    deleteOnClose = true;
    setStyleType("RecreateDialog");
    ui::VBox* col = ui::styleRoom(ui::vbox(this, 12, 8), computedStyle());
    ui::Label* what = add<ui::Label>("Recreates the note in " + clip->name + " with the built-in synth: a new MIDI track "
                                     "playing a patch found by listening, guessing and refining.");
    what->setWordWrap(true);
    col->addWidget(what);
    auto form = std::make_unique<ui::FormLayout>();  // (Device and Time budget: their boxes in one column)
    device = add<ui::ComboBox>();
    std::vector<gpu::DeviceDescription> gpus = gpu::availableDevices();
    for (const gpu::DeviceDescription& d : gpus) device->addItem("GPU: " + d.name);
    device->addItem(gpus.empty() ? "CPU (no GPU)" : "CPU");
    if (gpu::Device* chosen = gpu::Device::shared())
        for (const gpu::DeviceDescription& d : gpus)
            if (d.name == chosen->name()) device->setCurrentIndexSilently(d.index);
    device->setToolTip(gpus.empty() ? "No GPU: " + gpu::unavailableReason() + ". The CPU does the work (slower)."
                                    : "Where the network runs and the sounds are compared (the synth renders on the CPU)");
    form->addRow(add<ui::Label>("Device"), device);
    budget = add<ui::ComboBox>();
    for (int s : BUDGET_SECONDS) budget->addItem(budgetText(s));
    budget->setCurrentIndexSilently(DEFAULT_BUDGET);
    budget->setToolTip("How long to search: longer finds closer patches (it stops sooner once it can't do better)");
    form->addRow(add<ui::Label>("Time budget"), budget);
    col->addLayout(std::move(form));
    progress = add<ui::Label>("Press Start to listen to the clip.");
    progress->setWordWrap(true);  // ("Done in … on <the GPU's long name>…" and errors: never wider than the window)
    col->addWidget(progress);
    score = add<ui::Label>("Closeness: –");
    score->setToolTip("How close the recreation sounds: 100 is the same sound (spectra at three resolutions and the "
                      "loudness over time compared)");
    col->addWidget(score);
    notes = add<ui::Label>(gpus.empty() ? noGpuNote() : "");
    notes->setWordWrap(true);
    notes->setProperty("hint", "true");
    col->addWidget(notes);
    col->addStretch(1);
    col->addSpacing(6);  // (the buttons apart from the last line of text at the smallest size)
    auto buttons = std::make_unique<ui::HBox>();
    buttons->setSpacing(8);
    startButton = ui::pushButton(this, "Start", [this] { startOrCancel(); });
    startButton->setDefault(true);  // (until there is a result: then Keep)
    buttons->addWidget(startButton);
    playOriginal = ui::pushButton(this, "Play original", [this] { engine.preview(original_); });
    playRecreation = ui::pushButton(this, "Play recreation", [this] {
        if (recreated_) engine.preview(recreated_);
    });
    playRecreation->setEnabled(false);
    buttons->addWidget(playOriginal);
    buttons->addWidget(playRecreation);
    buttons->addStretch(1);
    keepButton = ui::pushButton(this, "Keep", [this] { accept(); });
    keepButton->setToolTip("A new MIDI track playing the recreation (one undo step)");
    keepButton->setEnabled(false);
    buttons->addWidget(keepButton);
    buttons->addWidget(ui::pushButton(this, "Discard", [this] { reject(); }));
    col->addLayout(std::move(buttons));
    auto sound = std::make_shared<AudioBuffer>();
    sound->samples = padkit::clipSound(*clip);
    original_ = sound;
    playOriginal->setEnabled(sound->frames() > 0);
    startButton->setEnabled(sound->frames() > 0);
    startButton->setFocus();
}

RecreateDialog::~RecreateDialog() { stopWorker(); }

// cancel the work and wait for it (it keeps the best so far, and returns within a population's renders)
void RecreateDialog::stopWorker() {
    cancel_ = true;
    if (worker_.joinable()) worker_.join();
    if (timer_ >= 0) ui::App::get().cancelTimer(timer_), timer_ = -1;
}

// Start: the work on its own thread, on the device and budget chosen; Cancel: stop it (the best so far is shown)
void RecreateDialog::startOrCancel() {
    if (working()) {
        cancel_ = true;
        progress->setText("Stopping…");
        return;
    }
    stopWorker();
    cancel_ = false, finished_ = false;
    ai::RecreationSettings settings;
    settings.secondsBudget = BUDGET_SECONDS[std::clamp(budget->currentIndex(), 0, 4)];
    std::vector<gpu::DeviceDescription> gpus = gpu::availableDevices();
    settings.useGpu = device->currentIndex() < (int)gpus.size();
    if (settings.useGpu) gpu::Device::setPreferredDevice(gpus[(size_t)device->currentIndex()].name);
    settings.cancel = &cancel_;
    settings.progress = [this](const ai::RecreationProgress& p) {
        std::lock_guard<std::mutex> lock(progressMutex_);
        latest_ = p;
    };
    util::debugf("recreate: %s on %s for %.0f s\n", clip->name.c_str(), device->currentText().c_str(), settings.secondsBudget);
    AudioPtr sound = original_;
    const int sr = engine.sr;
    worker_ = std::thread([this, sound, sr, settings] {
        ai::RecreationResult made = ai::recreateNote(*sound, sr, settings);
        {
            std::lock_guard<std::mutex> lock(progressMutex_);
            finishedResult_ = std::move(made);
        }
        finished_ = true;
    });
    startButton->setText("Cancel"), startButton->setDefault(true), keepButton->setDefault(false);
    keepButton->setEnabled(false), playRecreation->setEnabled(false), device->setEnabled(false), budget->setEnabled(false);
    progress->setText("Listening…");
    timer_ = ui::App::get().every(100, [this] { poll(); });
}

// the latest progress as text; once finished, the result
void RecreateDialog::poll() {
    if (finished_) return showResult();
    ai::RecreationProgress p;
    {
        std::lock_guard<std::mutex> lock(progressMutex_);
        p = latest_;
    }
    char text[160];
    snprintf(text, sizeof text, "%s… %d %%, %d renders%s", p.stage.empty() ? "Starting" : p.stage.c_str(), (int)std::lround(p.fraction * 100),
             p.evaluations, cancel_ ? " (stopping)" : "");
    progress->setText(text);
    snprintf(text, sizeof text, "Closeness so far: %.1f / 100", p.bestScore);
    if (p.bestScore > 0) score->setText(text);
}

// the score, the fallbacks taken, the recreation rendered at the engine's rate for the A/B, Keep enabled
void RecreateDialog::showResult() {
    if (worker_.joinable()) worker_.join();
    if (timer_ >= 0) ui::App::get().cancelTimer(timer_), timer_ = -1;
    {
        std::lock_guard<std::mutex> lock(progressMutex_);
        result = finishedResult_;
    }
    startButton->setText("Start"), device->setEnabled(true), budget->setEnabled(true);
    if (!result.ok) {
        progress->setText("Could not recreate it: " + result.error);
        return;
    }
    char text[200];
    snprintf(text, sizeof text, "Done in %.1f s on %s, %d renders%s.", result.seconds, result.device.c_str(), result.evaluations,
             cancel_ ? " (cancelled: the best found so far)" : "");
    progress->setText(text);
    snprintf(text, sizeof text, "Closeness %.1f / 100 (first guess %.1f)", result.score, result.guessScore);
    score->setText(text);
    notes->setText((gpu::availableDevices().empty() ? noGpuNote() : "") + result.notes + "The patch: " + ai::describeNoteVector(result.settings) + ".");
    Note note;
    note.start = result.onsetSeconds, note.end = result.onsetSeconds + result.note.lengthSeconds;
    note.pitch = result.note.pitch, note.velocity = result.note.velocity;
    auto rendered = std::make_shared<AudioBuffer>(*subsynth::render(result.note.patch, {note}, engine.sr, note.end));
    const float gain = (float)std::pow(10.0, result.gainDb / 20);
    for (float& v : rendered->samples) v *= gain;
    recreated_ = rendered;
    playRecreation->setEnabled(true), keepButton->setEnabled(true);
    startButton->setDefault(false), keepButton->setDefault(true);  // (the next step: Keep)
    keepButton->setFocus();
}

// (tests) the worker joined and its result shown
void RecreateDialog::waitUntilDone() {
    if (worker_.joinable()) worker_.join();
    showResult();
}

// closing: the work stopped, the A/B silenced
void RecreateDialog::done(int r) {
    stopWorker();
    engine.stopPreview();
    ui::Dialog::done(r);
}

}  // namespace recreate_dialog
