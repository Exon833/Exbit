// exbit --tui: the Explorer as a library by the keyboard alone. * stars the file (★ before its name), / searches
// every folder through the window's own search (words, OR, -word, tag:, type:), Backspace goes back to the folder,
// F2 has the file's menu (★, Tags…, Find similar sounds), Filter the search, Go to (the folders, ★ Favourites, This
// project, a tag's collection) and ♩ Sync; Space hears the file. Pictures of the screen go to build/ui-samples/tui/.
#include <cmath>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#include "audio/sound_file.h"
#include "check.h"
#include "core/util.h"
#include "platform/platform.h"
#include "tui/app.h"
#include "tui/screen.h"
#include "ui/explorer.h"
#include "ui/explorer_tags.h"
#include "ui/main_window.h"
#include "ui/toolkit/widget.h"

using namespace tui;

namespace {

const std::string OUT = "build/ui-samples/tui";
const std::string LIB = util::absolutePath("build/test-tui-explorer/lib");

Key key(int k, int mods = 0, std::string text = "") { return Key{k, mods, std::move(text)}; }

std::vector<Key> typed(const std::string& s) {
    std::vector<Key> out;
    for (char c : s) {
        std::string t(1, c);
        if (c >= 'a' && c <= 'z') out.push_back(key(c - 'a' + 'A', 0, t));
        else if (c >= 'A' && c <= 'Z') out.push_back(key(c, plat::ModShift, t));
        else out.push_back(key(c, 0, t));
    }
    return out;
}

std::vector<Key> operator+(std::vector<Key> a, const std::vector<Key>& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

struct Driver {
    Front* f;
    std::vector<Key> queue;
    size_t at = 0;
    Screen screen{120, 34};
    void step(const std::function<bool()>& done) {
        while (at < queue.size() && !done()) {
            ui::App::get().advanceTimers(0.05);
            ui::App::get().tick();
            f->key(queue[at++]);
        }
    }
    void keys(std::vector<Key> ks) {
        queue = std::move(ks);
        at = 0;
        step([] { return false; });
        for (int i = 0; i < 6; i++) {
            ui::App::get().advanceTimers(0.05);
            ui::App::get().tick();
        }
        f->draw(screen);
    }
    void picture(const std::string& name) {
        f->draw(screen);
        util::makeDirs(OUT);
        std::ofstream(OUT + "/" + name + ".txt") << screen.lines();
    }
    bool shows(const std::string& text) const { return screen.lines().find(text) != std::string::npos; }
};

void writeTone(const std::string& path, double freq) {
    int sr = 44100;
    std::vector<float> s(sr / 4 * 2);
    for (size_t i = 0; i < s.size() / 2; ++i) s[i * 2] = s[i * 2 + 1] = (float)(0.5 * std::sin(2 * M_PI * freq * i / sr));
    std::string error;
    writeWav(path, s.data(), s.size() / 2, 2, sr, SampleFormat::Pcm16, error);
}

int rowOf(Front& f, const std::string& name) {
    for (int i = 0; i < (int)f.entries.size(); i++)
        if (f.entries[(size_t)i].name == name) return i;
    return -1;
}

}  // namespace

static void testTuiExplorer() {
    ui::App& app = ui::App::get();
    app.paintWindows = false;
    util::makeDirs(LIB);
    writeTone(LIB + "/Kick A.wav", 60);
    writeTone(LIB + "/Snare B.wav", 200);
    writeTone(LIB + "/Hat C.wav", 900);
    explorer::saveFolders({LIB});
    auto* w = new MainWindow();
    w->resizeWindow(1280, 800);
    w->showWindow();
    w->askBeforeClosing = false;
    Front f(*w);
    Driver d{&f};
    app.nestedLoop = [&d](const std::function<bool()>& done) { d.step(done); };
    double until = plat::now() + 10;
    while (w->explorer->indexing && plat::now() < until) plat::processEvents(10);
    CHECK(!w->explorer->indexing && w->explorer->index.size() == 3);
    f.showFolder(LIB);
    f.pane = Front::Pane::Explorer;

    // * stars the file: ★ before its name
    f.entry = rowOf(f, "Kick A.wav");
    d.keys({key('*', 0, "*")});
    CHECK(explorer_tags::isFavourite(LIB + "/Kick A.wav"));
    CHECK(d.shows("\xe2\x98\x85 Kick A.wav"));
    d.picture("explorer_favourite");

    // / searches (the window's search box): the results listed, Backspace back to the folder
    d.keys(std::vector<Key>{key('/', 0, "/")} + typed("snare OR hat") + std::vector<Key>{key(plat::Key_Return)});
    CHECK(w->explorer->searchBox->text() == "snare OR hat");
    CHECK(w->explorer->showingResults() && w->explorer->results->rowCount() == 2);
    CHECK(d.shows("Search: snare OR hat") && d.shows("Snare B.wav") && d.shows("Hat C.wav"));
    d.picture("explorer_search");
    d.keys({key(plat::Key_Backspace)});
    CHECK(!w->explorer->showingResults() && w->explorer->searchBox->text().empty());
    CHECK(d.shows("Kick A.wav") && d.shows("Snare B.wav"));

    // F2 → Tags…: typed into the program's own dialog; shown after the name
    f.entry = rowOf(f, "Snare B.wav");
    d.keys(std::vector<Key>{key(plat::Key_F2), key(plat::Key_Down), key(plat::Key_Return), key('A', plat::ModCtrl)} +
           typed("drums, tight") + std::vector<Key>{key(plat::Key_Return)});
    CHECK((explorer_tags::of(LIB + "/Snare B.wav") == std::vector<std::string>{"drums", "tight"}));
    CHECK(d.shows("Snare B.wav  #drums"));  // (the rest past the pane's edge)
    d.picture("explorer_tags");
    CHECK(w->explorer->folderBox->findData(":tag:drums") > 0);

    // F2 → Go to → ★ Favourites: the starred files, from anywhere
    d.keys({key(plat::Key_F2), key(plat::Key_Down), key(plat::Key_Down), key(plat::Key_Down), key(plat::Key_Down),
            key(plat::Key_Right), key(plat::Key_Down), key(plat::Key_Down), key(plat::Key_Return)});
    CHECK(w->explorer->folderBox->currentData() == ":favourites");
    CHECK(w->explorer->showingResults() && w->explorer->results->rowCount() == 1);
    CHECK(d.shows("\xe2\x98\x85 Favourites") && d.shows("\xe2\x98\x85 Kick A.wav"));
    d.picture("explorer_favourites_place");
    // Space hears it (loaded in the background)
    d.keys({key(plat::Key_Space)});
    until = plat::now() + 10;
    while (w->explorer->shownPath() != LIB + "/Kick A.wav" && plat::now() < until) plat::processEvents(10);
    CHECK(w->explorer->shownPath() == LIB + "/Kick A.wav");
    d.keys({key(plat::Key_Backspace)});
    CHECK(!w->explorer->showingResults() && d.shows("Hat C.wav"));

    // F2 still lists the Explorer's controls: the filter, the places (the window's folder list), ♩ Sync and ⟲ Loop
    d.keys({key(plat::Key_F2)});
    CHECK(d.shows("Filter the search") && d.shows("Go to") && d.shows("Sync") && d.shows("Loop"));
    d.keys({key(plat::Key_Escape)});
    // F2 → Previews at the song's tempo and key (♩ Sync), the one before the last
    bool sync = w->explorer->syncButton->isChecked();
    d.keys({key(plat::Key_F2), key(plat::Key_End), key(plat::Key_Up), key(plat::Key_Return)});
    CHECK(w->explorer->syncButton->isChecked() == !sync);
    d.keys({key(plat::Key_F2), key(plat::Key_End), key(plat::Key_Up), key(plat::Key_Return)});
    CHECK(w->explorer->syncButton->isChecked() == sync);
    // F2 → ⟲ Loop, the last entry: the window's Loop switch
    bool loop = w->explorer->loopButton->isChecked();
    d.keys({key(plat::Key_F2), key(plat::Key_End), key(plat::Key_Return)});
    CHECK(w->explorer->loopButton->isChecked() == !loop);
    w->requestClose();
}

int main() {
    ui::App::get().initHeadless();
    util::makeDirs("build/test-tui-explorer");
    std::remove("build/test-tui-explorer/settings.json");
    settings::setPath("build/test-tui-explorer/settings.json");
    explorer_tags::reload();
    testTuiExplorer();
    ui::App::get().collectGarbage();
    TEST_MAIN_END();
}
