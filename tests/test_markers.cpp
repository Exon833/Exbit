// Markers you can jump to (model/markers.h): next / previous, the Start marker, FL-style actions (Loop, Skip,
// Pause) honoured by the transport (Engine::advance), and their actions saved and read back.
#include <string>
#include <vector>

#include "audio/engine.h"
#include "check.h"
#include "core/util.h"
#include "model/markers.h"
#include "model/project_io.h"

static std::vector<Marker> threeMarkers() {
    return {Marker{1.0, "Intro"}, Marker{2.0, "Verse"}, Marker{4.0, "Chorus"}};
}

static void testNavigation() {
    auto ms = threeMarkers();
    CHECK(markers::nextIndex(ms, 0.0) == 0);
    CHECK(markers::nextIndex(ms, 1.0) == 1);  // (one at the place itself: the one after it)
    CHECK(markers::nextIndex(ms, 4.0) == -1);
    CHECK(markers::previousIndex(ms, 4.5) == 2);
    CHECK(markers::previousIndex(ms, 4.0) == 1);
    CHECK(markers::previousIndex(ms, 4.3, 0.5) == 1);  // (just past one while playing: the one before it)
    CHECK(markers::previousIndex(ms, 0.5) == -1);
    CHECK(markers::startSeconds(ms) == 0.0);
    ms[1].action = MarkerAction::Start;
    CHECK(markers::startSeconds(ms) == 2.0);
    CHECK(markers::flagText(ms[1]) == "Verse [start]");
    CHECK(markers::flagText(ms[0]) == "Intro");
    for (MarkerAction a : markers::ACTIONS) CHECK(markers::actionFromName(markers::actionName(a)) == a);
    CHECK(markers::actionFromName("anything else") == MarkerAction::None);
}

static void testJumps() {
    const int sr = 1000;
    auto ms = threeMarkers();  // at frames 1000, 2000, 4000
    markers::Jump j;
    CHECK(!markers::jumpIn(ms, 0, 5000, sr, j));  // plain markers do nothing
    ms[1].action = MarkerAction::Skip;  // Verse skipped: at 2000 on to 4000
    CHECK(markers::jumpIn(ms, 1500, 2100, sr, j) && j.at == 2000 && j.to == 4000 && !j.pause);
    CHECK(!markers::jumpIn(ms, 2000, 2100, sr, j));  // (starting on it: played)
    ms[1].action = MarkerAction::Loop;  // Verse loops: at Chorus back to Verse
    CHECK(markers::jumpIn(ms, 3900, 4100, sr, j) && j.at == 4000 && j.to == 2000);
    ms[2].action = MarkerAction::Pause;  // (a pause right after a loop marker: the loop wins, as in FL)
    CHECK(markers::jumpIn(ms, 3900, 4100, sr, j) && j.to == 2000 && !j.pause);
    ms[1].action = MarkerAction::None;
    CHECK(markers::jumpIn(ms, 3900, 4100, sr, j) && j.at == 4000 && j.pause);
    ms[2].action = MarkerAction::Loop;  // fail-safe: a Loop marker with none after it, a Skip with none after it
    CHECK(!markers::jumpIn(ms, 0, 9000, sr, j));
    ms[2].action = MarkerAction::Skip;
    CHECK(!markers::jumpIn(ms, 0, 9000, sr, j));
}

static void testTransport() {
    Project p;
    audio::Engine e(p);
    e.offline = true;
    const int sr = e.sr;
    std::vector<Marker> ms = {Marker{1.0, "A"}, Marker{2.0, "B", MarkerAction::Skip}, Marker{3.0, "C"},
                              Marker{4.0, "D", MarkerAction::Pause}};
    p.setMarkers(ms);
    std::vector<audio::Engine::Part> parts;
    e.seek(2 * sr - 100);
    e.play();
    e.advance(256, parts);  // B skipped: 100 frames, then on from C
    CHECK(parts.size() == 2 && parts[0].frames == 100 && parts[1].start == 3 * sr && parts[1].offset == 100);
    CHECK(e.pos == 3 * sr + 156);
    e.seek(4 * sr - 56);
    e.advance(256, parts);  // D pauses: playing up to it, then stopped there
    CHECK(parts.size() == 2 && parts[0].frames == 56 && parts[1].offset == 56 && !parts[1].hasStart);
    CHECK(!e.playing && e.pos == 4 * sr);
    e.play();  // played again from the pause marker: on past it
    e.advance(256, parts);
    CHECK(e.playing && parts.size() == 1 && parts[0].start == 4 * sr);
    e.stop();
    // a section that loops: from A at B (B plain now)
    ms[0].action = MarkerAction::Loop;
    ms[1].action = MarkerAction::None;
    p.setMarkers(ms);
    e.seek(2 * sr - 10);
    e.play();
    e.advance(256, parts);
    CHECK(parts.size() == 2 && parts[1].start == sr && e.pos == sr + 246);
    // while recording MIDI the markers' actions are left alone (as the loop is)
    e.recordingMidi = true;
    e.seek(2 * sr - 10);
    e.advance(256, parts);
    CHECK(parts.size() == 1 && e.pos == 2 * sr + 246);
    e.recordingMidi = false;
    e.stop();
}

static void testSaved() {
    const std::string dir = "build/test-tmp/markers";
    util::makeDirs(dir);
    Project p;
    p.setMarkers({Marker{1.0, "Intro", MarkerAction::Start}, Marker{2.0, "Verse"}, Marker{3.0, "Bridge", MarkerAction::Skip}});
    project_io::MasterSettings master;
    std::string path = dir + "/Markers.json", error;
    CHECK(project_io::saveProject(path, p, 48000, master, error));
    // the markers stay [seconds, name] (older versions read them as before); the actions beside them
    std::string text;
    CHECK(util::readFile(path, text) && text.find("marker_actions") != std::string::npos);
    Project q;
    CHECK(project_io::loadProject(path, q, 48000, master, error));
    CHECK(q.markers.size() == 3 && q.markers[0].action == MarkerAction::Start && q.markers[1].action == MarkerAction::None &&
          q.markers[2].action == MarkerAction::Skip && q.markers[2].name == "Bridge");
    // no actions: nothing more is saved
    p.setMarkers({Marker{1.0, "Intro"}});
    CHECK(project_io::saveProject(path, p, 48000, master, error));
    CHECK(util::readFile(path, text) && text.find("marker_actions") == std::string::npos);
}

int main() {
    testNavigation();
    testJumps();
    testTransport();
    testSaved();
    TEST_MAIN_END();
}
