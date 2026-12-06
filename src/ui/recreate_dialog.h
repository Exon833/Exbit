// "Recreate with AI…" (the timeline's right-click menu of an audio clip, and so the command palette; the same window
// in exbit --tui, drawn as text): the clip's note recreated with the built-in synth (ai/recreate/note_recreation.h).
//
//   Device       GPU: NVIDIA GeForce RTX 3060 Ti ▾   (each GPU here, or the CPU; no GPU: "CPU" and why)
//   Time budget  30 s ▾
//   [Start]      (while it works: [Cancel], which keeps the best found so far)
//   Refining… 45 %, 1,230 renders               (the progress)
//   Closeness 92.4 / 100 (first guess 61.0)     (the score: ai/recreate/similarity.h)
//   [Play original] [Play recreation]           (A/B, through the Explorer's preview: Engine::preview)
//   [Keep] [Discard]
//
// The work runs on a thread of its own (never the audio thread); a timer shows its progress. Keep makes a new MIDI
// track under the clip's, its built-in synth playing the patch found and a clip with the note where the clip's note
// starts, its volume matching the clip's level (Timeline::makeRecreatedTrack): one undo step. Discard (or closing)
// leaves the project as it was.
#pragma once
#include <atomic>
#include <memory>
#include <mutex>
#include <thread>

#include "ai/recreate/note_recreation.h"
#include "ai/vulkan/vulkan_runtime.h"
#include "audio/engine.h"
#include "model/model.h"
#include "ui/toolkit/controls.h"
#include "ui/toolkit/dialogs.h"

namespace recreate_dialog {

extern const int BUDGET_SECONDS[5];  // the time budget's choices: 10 s, 30 s, 1 min, 2 min, 5 min
constexpr int DEFAULT_BUDGET = 1;    // (30 s)

class RecreateDialog : public ui::Dialog {
public:
    RecreateDialog(ui::Window* parent, ClipPtr clip, audio::Engine& engine);
    ~RecreateDialog() override;
    ClipPtr clip;
    audio::Engine& engine;
    ai::RecreationResult result;  // (once done: result.ok)
    ui::ComboBox* device;
    ui::ComboBox* budget;
    ui::Button* startButton;      // Start, then Cancel while working
    ui::Label* progress;
    ui::Label* score;
    ui::Label* notes;             // fallbacks taken (no GPU, no clear pitch…)
    ui::Button* playOriginal;
    ui::Button* playRecreation;
    ui::Button* keepButton;

    void startOrCancel();
    bool working() const { return worker_.joinable() && !finished_; }
    void waitUntilDone();          // (tests) the work's end, shown
    void done(int result) override;  // (the work is cancelled, the preview stopped)

private:
    std::thread worker_;
    std::atomic<bool> cancel_{false}, finished_{false};
    std::mutex progressMutex_;
    ai::RecreationProgress latest_;
    ai::RecreationResult finishedResult_;
    int timer_ = -1;
    AudioPtr original_, recreated_;  // stereo at the engine's rate: the A/B
    void poll();                     // the progress shown; the result once finished
    void showResult();
    void stopWorker();
};

}  // namespace recreate_dialog
