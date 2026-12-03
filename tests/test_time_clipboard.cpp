// Cut time and paste time (model/song_time.h): a span of the whole song taken out (clips, automation, markers) and
// put back somewhere else, everything after it moving to make room.
#include <string>
#include <vector>

#include "audio/automation.h"
#include "check.h"
#include "model/song_time.h"

static const int SR = 1000;

static ClipPtr audioClip(const TrackPtr& track, int64_t start, int64_t frames) {
    auto buffer = std::make_shared<AudioBuffer>();
    buffer->samples.assign((size_t)frames * 2, 0.5f);
    auto clip = std::make_shared<Clip>();
    clip->track = track;
    clip->start = start;
    clip->data = clip->source = buffer;
    clip->sourceSr = SR;
    return clip;
}

static void testCutAndPaste() {
    Project project;
    project.timing.beats = false;  // (seconds: tempo changes stay where they are)
    TrackPtr track = project.addTrack(Kind::Audio);
    project.addClip(audioClip(track, 0, 1000));     // 0…1 s
    project.addClip(audioClip(track, 2000, 1000));  // 2…3 s: the "chorus"
    auto lane = std::make_shared<Automation>();
    lane->slot = track->controls;
    lane->param = automation::VOLUME;
    lane->setPoints({{0, 0.2}, {2.5, 1.0}, {4, 0.2}});
    track->automation = std::vector<AutomationPtr>{lane};
    project.setMarkers({Marker{2.0, "Chorus"}, Marker{4.0, "Outro"}});
    std::string note, error;
    song_time::HeldTime held;
    // the chorus cut out: what follows moves back 1 s
    CHECK(song_time::cutTime(project, 2000, 3000, SR, held, note, error));
    CHECK(held.length == 1000 && held.clips.size() == 1 && held.clips[0]->start == 0);
    CHECK(held.markers.size() == 1 && held.markers[0].name == "Chorus" && held.markers[0].seconds == 0);
    CHECK(project.clips.size() == 1 && project.markers.size() == 1 && project.markers[0].seconds == 3.0);
    // …and pasted at the start: everything moves 1 s later, the chorus is there with its curve and marker
    CHECK(song_time::pasteTime(project, held, 0, SR, note, error));
    CHECK(project.clips.size() == 2);
    bool chorusFirst = false, introAfter = false;
    for (auto& c : project.clips) {
        chorusFirst = chorusFirst || (c->start == 0 && c->frames() == 1000);
        introAfter = introAfter || c->start == 1000;
    }
    CHECK(chorusFirst && introAfter);
    CHECK(project.markers.size() == 2 && project.markers[0].name == "Chorus" && project.markers[0].seconds == 0.0);
    CHECK(held.curves.size() == 1);
    CHECK_NEAR(automation::valueAt(*lane->points, 0.5), 1.0, 1e-6);  // (the chorus's peak, 0.5 s into it)
    CHECK_NEAR(automation::valueAt(*lane->points, 1.2), 0.2 + 0.8 * 0.2 / 2.5, 1e-3);  // (the intro's ramp, 1 s later)
    // pasting twice makes clips of its own each time
    CHECK(song_time::pasteTime(project, held, 0, SR, note, error));
    CHECK(project.clips.size() == 3 && project.clips[1] != project.clips[2]);
    // nothing held: nothing happens
    CHECK(song_time::pasteTime(project, song_time::HeldTime(), 0, SR, note, error) && project.clips.size() == 3);
}

int main() {
    testCutAndPaste();
    TEST_MAIN_END();
}
