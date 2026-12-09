// The master's own automation (model.h THE MASTER'S AUTOMATION): its Volume and Pan lanes change what is rendered
// (after the master effects, gliding sample by sample as a track's fader does), are saved and loaded (an older
// project: none), and undone; its two lanes are always there.
#include <cmath>
#include <string>
#include <vector>

#include "audio/automation.h"
#include "audio/render.h"
#include "check.h"
#include "core/util.h"
#include "model/history.h"
#include "model/model.h"
#include "model/project_io.h"

namespace {

const int SR = 48000;
const std::string TMP = "build/test-tmp/master_automation";

// a track playing a constant 0.5 on both sides for `seconds`
void addConstantClip(Project& project, double seconds) {
    TrackPtr track = project.addTrack(Kind::Audio);
    auto buffer = std::make_shared<AudioBuffer>();
    buffer->samples.assign((size_t)(seconds * SR) * 2, 0.5f);
    auto clip = std::make_shared<Clip>();
    clip->kind = Kind::Audio;
    clip->name = "constant";
    clip->track = track;
    clip->data = buffer;
    clip->source = buffer;
    clip->sourceSr = SR;
    project.addClip(clip);
}

// the master's lane of that parameter ("Volume" / "Pan")
AutomationPtr masterLane(const Project& project, const std::string& param) {
    for (auto& lane : project.master->automation)
        if (lane->param == param) return lane;
    return nullptr;
}

}  // namespace

static void testAlwaysTwoLanes() {
    Project project;
    CHECK(project.master->automation.size() == 2);
    CHECK(masterLane(project, "Volume") && masterLane(project, "Pan"));
    CHECK(masterLane(project, "Volume")->slot == project.master->controls);
    CHECK(!project.tracks.contains(project.master) && project.allTracks().empty());  // (never a track of the song)
}

static void testRenderedLevel() {
    Project project;
    addConstantClip(project, 1.0);
    auto plain = render::renderMix(project, 0, SR, SR);
    CHECK(plain && plain->size() >= (size_t)SR * 2);
    if (!plain) return;
    CHECK_NEAR((*plain)[(size_t)SR], 0.5, 1e-6);  // (no points: the master as ever)
    // Volume from 0 dB at 0 s down to -20 dB at 1 s: -10 dB half way, gliding sample by sample
    masterLane(project, "Volume")->setPoints({{0.0, automation::volumeValue(0), 0}, {1.0, automation::volumeValue(-20), 0}});
    auto ramped = render::renderMix(project, 0, SR, SR);
    CHECK(ramped && ramped->size() >= (size_t)SR * 2);
    if (!ramped) return;
    double half = (*ramped)[(size_t)SR / 2 * 2], start = (*ramped)[(size_t)SR / 10 * 2];
    std::printf("  at 0.1 s %.4f, at 0.5 s %.4f (-10 dB of 0.5: %.4f)\n", start, half, 0.5 * std::pow(10.0, -0.5));
    CHECK_NEAR(start, 0.5 * std::pow(10.0, -0.1), 2e-3);  // (-2 dB at 0.1 s)
    CHECK_NEAR(half, 0.5 * std::pow(10.0, -0.5), 2e-3);
    float largestStep = 0;  // (sample-accurate: no jumps at the buffers' edges)
    for (size_t i = SR / 10 * 2; i < (size_t)SR * 9 / 10 * 2; i += 2)  // (between the clip's own fades)
        largestStep = std::max(largestStep, std::fabs((*ramped)[i] - (*ramped)[i - 2]));
    CHECK(largestStep < 1e-4);
    std::printf("  the largest step from one sample to the next: %g\n", largestStep);
    // Pan all the way left: the right side silent, the left as loud
    masterLane(project, "Volume")->points = std::vector<AutoPoint>{};
    masterLane(project, "Pan")->setPoints({{0.0, 0.0, 0}});
    auto panned = render::renderMix(project, 0, SR, SR);
    CHECK(panned && panned->size() >= (size_t)SR * 2);
    if (!panned) return;
    CHECK_NEAR((*panned)[(size_t)SR], 0.5, 1e-6);
    CHECK_NEAR((*panned)[(size_t)SR + 1], 0.0, 1e-6);
}

static void testSaveLoad() {
    util::makeDirs(TMP);
    Project project;
    addConstantClip(project, 0.1);
    // an older project (no points): saved as before, without "master_automation"
    CHECK(!project_io::describe(project, SR, {}).has("master_automation"));
    std::vector<AutoPoint> volume = {{0.25, 0.4, 0}, {2.0, 0.9, 0.5}}, pan = {{1.0, 0.2, 0}};
    masterLane(project, "Volume")->setPoints(volume);
    masterLane(project, "Pan")->setPoints(pan);
    std::string error, path = TMP + "/song.json";
    CHECK(project_io::saveProject(path, project, SR, {}, error));
    Project loaded;
    project_io::MasterSettings settings;
    CHECK(project_io::loadProject(path, loaded, SR, settings, error));
    CHECK(loaded.master->automation.size() == 2);
    CHECK(masterLane(loaded, "Volume")->points.copy() == volume);
    CHECK(masterLane(loaded, "Pan")->points.copy() == pan);
    CHECK(masterLane(loaded, "Volume")->slot == loaded.master->controls);
    // opening a project without them (into the same project): none left over
    Project older;
    addConstantClip(older, 0.1);
    std::string olderPath = TMP + "/older.json";
    CHECK(project_io::saveProject(olderPath, older, SR, {}, error));
    CHECK(project_io::loadProject(olderPath, loaded, SR, settings, error));
    CHECK(masterLane(loaded, "Volume")->points.empty() && masterLane(loaded, "Pan")->points.empty());
}

static void testUndo() {
    Project project;
    history::History history(project, SR);
    AutomationPtr volume = masterLane(project, "Volume");
    volume->setPoints({{0.5, 0.3, 0}});
    CHECK(history.check(SR) && history.canUndo());
    CHECK(history.undo(SR));
    CHECK(volume->points.empty() && masterLane(project, "Volume") == volume);  // (the same lane, as before)
    CHECK(history.redo(SR));
    CHECK(volume->points.size() == 1 && volume->points[0].t == 0.5);
}

int main() {
    testAlwaysTwoLanes();
    testRenderedLevel();
    testSaveLoad();
    testUndo();
    TEST_MAIN_END();
}
