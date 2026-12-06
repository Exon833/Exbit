// "Recreate with AI…" (ui/recreate_dialog.h, Timeline::recreateWithAi / makeRecreatedTrack): the window offers each
// GPU and the CPU and the time budgets; Start works on a thread and shows progress, then the score; Cancel keeps the
// best so far; the A/B buttons play the clip and the recreation; Keep makes one MIDI track under the clip's (the
// built-in synth with the patch, the note where the clip's note starts, the volume matching), undone in one step;
// Discard leaves the project alone. The same window as text, worked by keys (exbit --tui). Headless; no sound.
// Pictures (Dark, Light, High contrast) go to build/ui-samples/recreate/.
#include <cmath>
#include <fstream>
#include <string>

#include "ai/data/note_patch_space.h"
#include "audio/engine.h"
#include "check.h"
#include "core/util.h"
#include "gfx/image.h"
#include "model/history.h"
#include "tui/screen.h"
#include "tui/window_view.h"
#include "ui/recreate_dialog.h"
#include "ui/sampler_dialog.h"
#include "ui/skin.h"
#include "ui/theme.h"
#include "ui/timeline.h"

using namespace ui;
using recreate_dialog::RecreateDialog;

namespace {
const int SR = 48000;
const std::string OUT = "build/ui-samples/recreate";

struct World {
    Project project;
    audio::Engine engine{project};
    ScrollArea scroll;
    Timeline* tl;
    TrackPtr track;
    ClipPtr clip;
    // a project with one audio track holding the "saw pluck" benchmark note, 0.2 s into a clip at 1 s
    World() {
        sampler_dialog::Host host;
        host.project = &project;
        host.engine = &engine;
        sampler_dialog::setHost(host);
        scroll.resize(900, 300);
        tl = scroll.makeContent<Timeline>(project, engine, &scroll);
        track = project.addTrack(Kind::Audio);
        const ai::BenchmarkNote& b = ai::benchmarkNotes()[0];
        ai::SynthNote note = ai::synthNoteFromVector(b.normalisedValues, b.pitch);
        Note played;
        played.start = 0.2, played.end = 0.2 + note.lengthSeconds, played.pitch = note.pitch, played.velocity = note.velocity;
        clip = makeAudioClip("Pluck.wav", subsynth::render(note.patch, {played}, SR, played.end), SR, SR);
        clip->track = track;
        clip->start = SR;
        project.addClip(clip);
        tl->relayout();
    }
    // the window, from the clip's right-click menu (the command palette's entry too: the same menu)
    RecreateDialog* open() {
        tl->selection.selectOnly(clip);
        ui::Menu menu;
        tl->fillMenu(menu, std::nullopt);
        ui::Action* entry = nullptr;
        for (auto& a : menu.actions())
            if (a->text == "Recreate with AI…") entry = a.get();
        CHECK(entry && entry->enabled && !entry->tooltip.empty());
        if (entry) ui::Menu::activate(entry);
        RecreateDialog* d = nullptr;
        for (Window* window : App::get().windows())
            if (auto* found = dynamic_cast<RecreateDialog*>(window)) d = found;
        if (d) d->resize(560, 360), App::get().doLayouts();
        return d;
    }
};

tui::Key key(int k, int mods = 0, std::string text = "") { return tui::Key{k, mods, std::move(text)}; }

// the window's picture on a skin
void savePicture(RecreateDialog& d, const std::string& name) {
    d.showWindow();
    App::get().doLayouts();
    d.update();
    App::get().tick();
    savePng(OUT + "/" + name + ".png", d.framebuffer());
}
}  // namespace

// the window, started from its keys (as the terminal's), a short budget; the result; Keep: the track, one undo step
static void testKeep() {
    World w;
    history::History history(w.project, SR);
    RecreateDialog* d = w.open();
    CHECK(d != nullptr);
    if (!d) return;
    const size_t gpus = gpu::availableDevices().size();
    CHECK(d->device->count() == (int)gpus + 1 && d->budget->count() == 5 && d->budget->currentText() == "30 s");
    CHECK(!d->keepButton->isEnabled() && !d->playRecreation->isEnabled() && d->startButton->isEnabled());
    // Device and Time budget in one form: their boxes start at the same place; Start is the default button
    CHECK(d->device->x() == d->budget->x() && d->startButton->isDefault() && !d->keepButton->isDefault());
    const int narrowest = d->minimumSizeHint().x;
    tui::Screen screen(100, 34);
    tui::drawWindow(screen, *d, 0, 0, 100, 34);
    std::string text = screen.lines();
    CHECK(text.find("Device") != std::string::npos && text.find("Time budget") != std::string::npos &&
          text.find("Start") != std::string::npos && text.find("Keep") != std::string::npos);
    std::ofstream(OUT + "/before.txt") << text;
    d->budget->setCurrentIndex(0);  // (10 s)
    tui::sendKey(*d, key(plat::Key_Return));  // (Start is the default button)
    CHECK(d->working() && d->startButton->text() == "Cancel" && !d->device->isEnabled());
    d->waitUntilDone();
    printf("recreated in the window: score %.1f on %s\n", d->result.score, d->result.device.c_str());
    CHECK(d->result.ok && d->result.score >= 85 && d->startButton->text() == "Start");
    CHECK(d->keepButton->isEnabled() && d->playRecreation->isEnabled());
    CHECK(d->score->text().find("Closeness") == 0);
    // done: Keep is the default button now; the long "Done in … on <GPU>" line wraps (the window no wider); no GPU: why
    CHECK(d->keepButton->isDefault() && !d->startButton->isDefault());
    CHECK(d->minimumSizeHint().x <= narrowest);
    if (gpus == 0) CHECK(d->notes->text().find("Running on the CPU") != std::string::npos);
    CHECK(d->notes->text().find("((") == std::string::npos && d->notes->text().find("))") == std::string::npos);
    App::get().doLayouts();  // (as the terminal's loop does before each frame)
    tui::drawWindow(screen, *d, 0, 0, 100, 34);
    std::ofstream(OUT + "/after.txt") << screen.lines();
    CHECK(screen.lines().find("Closeness") != std::string::npos && screen.lines().find("wave Saw") != std::string::npos);
    // A/B: the clip, then the recreation (as long as its onset and note and tail), on the preview
    d->playOriginal->click();
    auto voice = w.engine.previewVoice();
    CHECK(voice && voice->data && voice->data->frames() == w.clip->frames());
    d->playRecreation->click();
    voice = w.engine.previewVoice();
    CHECK(voice && voice->data && voice->data->frames() > (int64_t)(0.2 * SR));
    // pictures on three skins
    skin::setBuiltinDir("data/skins");
    for (const char* name : {"Dark", "Light", "High contrast"}) {
        CHECK(skin::apply(skin::find(name)).empty());
        savePicture(*d, std::string("done-") + name);
        const Point smallest = d->minimumSizeHint();
        d->resize(smallest.x, smallest.y);
        savePicture(*d, std::string("done-") + name + "-smallest");
        d->resize(560, 360);
    }
    // Keep: one new MIDI track under the clip's, the synth's patch, the note at the clip's note, the level; one undo
    history.check(SR);
    const double onset = d->result.onsetSeconds, pitch = d->result.note.pitch;
    d->keepButton->click();
    CHECK(w.project.tracks.size() == 2);
    TrackPtr made = w.project.tracks.size() == 2 ? w.project.tracks[1] : nullptr;
    CHECK(made && made->kind == Kind::Midi && made->synth && !made->needsInstrument && made->name == "Pluck (AI)");
    std::vector<ClipPtr> clips = made ? w.project.clipsOn(made) : std::vector<ClipPtr>();
    CHECK(clips.size() == 1 && clips[0]->notes->size() == 1);
    if (clips.size() == 1) {
        CHECK(std::llabs(clips[0]->start - (SR + (int64_t)std::llround(onset * SR))) <= 1);
        const Note& n = clips[0]->notes->front();
        CHECK_NEAR(n.pitch + n.fine / 100, pitch, 1e-6);
        CHECK(n.pitch == 57);
    }
    CHECK(history.check(SR));
    CHECK(history.undo(SR) && w.project.tracks.size() == 1);
    App::get().collectGarbage();
}

// Cancel keeps the best so far; Discard changes nothing; with "CPU" chosen it runs on the CPU
static void testCancelAndDiscard() {
    World w;
    RecreateDialog* d = w.open();
    if (!d) return;
    d->device->setCurrentIndex(d->device->count() - 1);  // (the CPU)
    d->startOrCancel();
    d->startOrCancel();  // (Cancel at once)
    d->waitUntilDone();
    CHECK(d->result.ok && d->result.device == "CPU");
    CHECK(d->progress->text().find("cancelled") != std::string::npos);
    d->reject();
    CHECK(w.project.tracks.size() == 1 && !w.engine.previewVoice());
    App::get().collectGarbage();
}

int main() {
    App::get().initHeadless();
    theme::setSkin();
    util::makeDirs(OUT);
    testKeep();
    testCancelAndDiscard();
    App::get().collectGarbage();
    TEST_MAIN_END();
}
