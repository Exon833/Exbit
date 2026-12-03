// The main window's whole-song time commands: Edit → Cut time and Paste time (model/song_time.h), and Edit →
// Markers: adding a marker at the playhead, jumping between markers, looping to the next one (model/markers.h).
// Menu entries, so the window and the terminal (exbit --tui) both have them, as commands to rebind or run from the
// palette.
#include <cmath>
#include <string>

#include "core/util.h"
#include "model/markers.h"
#include "model/song_time.h"
#include "ui/main_window.h"
#include "ui/recording.h"
#include "ui/timeline.h"
#include "ui/transport_bar.h"

namespace {
song_time::HeldTime heldTime;  // what Cut time took (the program's one main window holds it)
}  // namespace

// Cut time and Paste time, then the Markers submenu of the Edit menu
void MainWindow::addMarkerMenu(ui::Menu* edit) {
    edit->addAction("Cut time", [this] { cutTime(); }, "Ctrl+Shift+X")->tooltip =
        "The selected time taken out of the whole song and held (clips, automation, markers): Paste time puts it back";
    edit->addAction("Paste time", [this] { pasteTime(); }, "Ctrl+Shift+V")->tooltip =
        "The time held put in at the cursor, everything after it moving later";
    ui::Menu* menu = edit->addMenu("&Markers");
    menu->addAction("Add a marker at the playhead", [this] {  // (at once, while playing too: renamed by double-click)
        std::vector<Marker> ms = project.markers.copy();
        double seconds = markerReferenceSeconds();
        ms.push_back(Marker{seconds, "Marker " + std::to_string(ms.size() + 1)});
        project.setMarkers(ms);
        timeline->update();
        util::debugf("marker added at %.3f s\n", seconds);
        showStatus("Added " + ms.back().name + " (double-click it on the ruler to rename it)", 3000);
    }, "Ctrl+Shift+M");
    menu->addAction("Previous marker", [this] {
        goToMarker(markers::previousIndex(*project.markers, markerReferenceSeconds(), engine.playing ? 0.5 : 1e-6));
    }, "Alt+Left");
    menu->addAction("Next marker", [this] { goToMarker(markers::nextIndex(*project.markers, markerReferenceSeconds())); },
                    "Alt+Right");
    menu->addAction("Loop to the next marker", [this] { loopToNextMarker(); });
    ui::Menu* go = menu->addMenu("Go to marker");
    for (int number = 1; number <= 9; ++number)
        go->addAction("Marker " + std::to_string(number), [this, number] { goToMarker(number - 1); },
                      "Alt+" + std::to_string(number));
}

// where marker commands count from: the heard playhead while playing, else the selection cursor
double MainWindow::markerReferenceSeconds() const {
    return (double)(engine.playing ? engine.heardPos() : timeline->cursor) / engine.sr;
}

// the cursor, and the playhead while playing, to a marker (out of range: says there is none)
void MainWindow::goToMarker(int index) {
    if (index < 0 || index >= (int)project.markers.size()) {
        showStatus(project.markers.empty() ? "No markers yet: Edit → Markers → Add a marker at the playhead"
                                           : "No marker there",
                   2500);
        return;
    }
    const Marker& marker = project.markers[(size_t)index];
    int64_t frame = std::llround(marker.seconds * engine.sr);
    timeline->setCursor(frame);
    if (engine.playing) timeline->seek(frame);
    util::debugf("marker %d: %s at %.3f s\n", index + 1, marker.name.c_str(), marker.seconds);
    showStatus("Marker " + std::to_string(index + 1) + ": " + markers::flagText(marker), 2500);
}

// the loop: from the marker at or before the cursor (or the song's start) to the next marker, and looping on
void MainWindow::loopToNextMarker() {
    double now = markerReferenceSeconds();
    int next = markers::nextIndex(*project.markers, now);
    if (next < 0) {
        showStatus("No marker after the cursor to loop to", 2500);
        return;
    }
    int from = markers::previousIndex(*project.markers, now + 2e-6);  // (one right at the cursor counts)
    double startSeconds = from >= 0 ? project.markers[(size_t)from].seconds : 0.0;
    timeline->setLoop(std::llround(startSeconds * engine.sr), std::llround(project.markers[(size_t)next].seconds * engine.sr));
    project.timing.looping = true;
    transport->showTiming(project.timing);
    syncLoop();
    timeline->update();
    showStatus("Looping up to " + project.markers[(size_t)next].name, 2500);
}

// playback stopped by itself at a Pause marker: the transport shows it stopped, and Play goes on from the marker
void MainWindow::noticeMarkerPause() {
    if (engine.playing || transport->playAction->text != "Pause" || recording->active()) return;
    timeline->setCursor(engine.pos.load());
    transport->setPlaying(false);
    util::debugf("playback paused at a marker (%.3f s)\n", (double)engine.pos.load() / engine.sr);
    showStatus("Paused at a marker: Play goes on from here", 3000);
}

// the selected time range held, and taken out of the whole song
void MainWindow::cutTime() {
    if (!timeline->selection.range) {
        showStatus("Select a time range first (drag across a lane): Cut time takes it out of the whole song", 4000);
        return;
    }
    TimeRange range = *timeline->selection.range;
    int sr = engine.sr;
    showTimeEdit(timeline->editTime([this, range, sr](std::string& note, std::string& error) {
        return song_time::cutTime(project, range.start, range.end, sr, heldTime, note, error);
    }, util::format("Cut %.2f s of the song: Paste time puts it in at the cursor", (double)(range.end - range.start) / sr)));
    util::debugf("cut time: %.3f-%.3f s held (%zu clips)\n", (double)range.start / sr, (double)range.end / sr,
                 heldTime.clips.size());
}

// the time held, put in at the cursor
void MainWindow::pasteTime() {
    if (heldTime.length <= 0) {
        showStatus("Nothing held yet: select a time range and Cut time first", 4000);
        return;
    }
    int64_t at = timeline->cursor;
    int sr = engine.sr;
    showTimeEdit(timeline->editTime([this, at, sr](std::string& note, std::string& error) {
        return song_time::pasteTime(project, heldTime, at, sr, note, error);
    }, util::format("Pasted %.2f s of time at the cursor", (double)heldTime.length / sr)));
    timeline->lanesChanged();  // (the curves pasted)
    util::debugf("paste time: %.3f s at %.3f s\n", (double)heldTime.length / sr, (double)at / sr);
}
