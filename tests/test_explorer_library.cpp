// The Explorer as a library, headless: tags and favourites kept with the settings, search with OR / -word / NOT /
// tag: / type:, the list places (★ Favourites, This project, a tag's collection) and searching inside them, a
// file's right-click menu, keys from file names and acid chunks, previews at the song's tempo and key (♩ Sync),
// similar sounds (sound_features.h) told apart by kind. Pictures of it, narrow and wide, go to
// build/ui-samples/explorer_library/. No sound: the engine is never opened.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>

#include "audio/engine.h"
#include "audio/file_io.h"
#include "audio/key_detect.h"
#include "audio/sound_features.h"
#include "audio/sound_file.h"
#include "audio/tempo_detect.h"
#include "check.h"
#include "core/util.h"
#include "gfx/image.h"
#include "model/model.h"
#include "ui/explorer.h"
#include "ui/explorer_tags.h"
#include "ui/toolkit/layout.h"
#include "ui/toolkit/menu.h"
#include "ui/toolkit/widget.h"

using namespace ui;

namespace {

const std::string ROOT = util::absolutePath("build/test-explorer-library");

// a sound as a WAV file: fn(t) for `seconds` at 44.1 kHz, mono in both channels
template <class F>
void writeSound(const std::string& path, double seconds, F fn) {
    int sr = 44100;
    size_t n = (size_t)(seconds * sr);
    std::vector<float> samples(n * 2);
    for (size_t i = 0; i < n; ++i) samples[i * 2] = samples[i * 2 + 1] = (float)fn((double)i / sr);
    std::string error;
    writeWav(path, samples.data(), n, 2, sr, SampleFormat::Pcm16, error);
}

// an acid chunk added to a WAV file: its flags, root note and tempo
void addAcid(const std::string& path, uint32_t flags, int rootNote, float bpm) {
    std::string data;
    util::readFile(path, data);
    std::string chunk = "acid";
    auto le = [&](uint32_t v, int bytes) {
        for (int b = 0; b < bytes; ++b) chunk += (char)(v >> (8 * b));
    };
    le(24, 4);
    le(flags, 4);
    le((uint32_t)rootNote, 2);
    le(0, 2);
    le(0, 4);
    le(8, 4);  // beats
    le(4, 2);
    le(4, 2);
    uint32_t bits;
    std::memcpy(&bits, &bpm, 4);
    le(bits, 4);
    data += chunk;
    uint32_t riff = (uint32_t)data.size() - 8;
    for (int b = 0; b < 4; ++b) data[4 + b] = (char)(riff >> (8 * b));
    util::writeFile(path, data);
}

double noise() {
    static std::mt19937 rng(7);
    return std::uniform_real_distribution<double>(-1, 1)(rng);
}

// four kinds of drum and synth sounds, three of each a little different
void writeKinds(const std::string& dir) {
    util::makeDirs(dir);
    for (int v = 0; v < 3; ++v) {
        double phase = 0, start = 140 + 25 * v, decay = 8 + 3 * v;
        writeSound(dir + "/kick" + std::to_string(v) + ".wav", 0.4 + 0.05 * v, [&](double t) {
            phase += 2 * M_PI * (45 + start * std::exp(-t * 30)) / 44100;
            return 0.9 * std::sin(phase) * std::exp(-t * decay);
        });
        double wires = 0;  // (a snare's wires: noise below about 5 kHz, over the drum's body)
        writeSound(dir + "/snare" + std::to_string(v) + ".wav", 0.25, [&](double t) {
            wires += 0.5 * (noise() - wires);
            return (0.6 * wires + 0.4 * std::sin(2 * M_PI * (180 + 20 * v) * t)) * std::exp(-t * (18 + 4 * v));
        });
        double d1 = 0, d2 = 0, d3 = 0;  // (a hi-hat: noise high-passed three times over, its energy above 8 kHz)
        writeSound(dir + "/hat" + std::to_string(v) + ".wav", 0.08 + 0.03 * v, [&](double t) {
            double n = noise(), a = n - d1, b = a - d2, c = b - d3;
            d1 = n, d2 = a, d3 = b;
            return 0.2 * c * std::exp(-t * (40 - 5 * v));
        });
        writeSound(dir + "/pad" + std::to_string(v) + ".wav", 2.0, [&](double t) {
            double f = 220 * std::pow(2, v / 12.0), sum = 0;
            for (double ratio : {1.0, 1.25, 1.5})
                for (int h = 1; h <= 6; ++h) sum += std::sin(2 * M_PI * f * ratio * h * t) / h;
            return 0.15 * sum * std::min(1.0, t * 3);
        });
    }
}

template <class F>
bool waitFor(F done, double seconds = 20) {
    double until = plat::now() + seconds;
    while (!done() && plat::now() < until) plat::processEvents(10);
    return done();
}

void savePicture(Window& w, const std::string& name) {
    std::string dir = "build/ui-samples/explorer_library";
    util::makeDirs(dir);
    w.update();
    App::get().tick();
    savePng(dir + "/" + name + ".png", w.framebuffer());
}

std::vector<std::string> rows(FileView* view) {
    std::vector<std::string> names;
    for (int i = 0; i < view->rowCount(); ++i) names.push_back(view->itemAtRow(i)->name);
    return names;
}

}  // namespace

static void testTags() {
    std::string kick = ROOT + "/lib/Kick A.wav", snare = ROOT + "/lib/Snare B.wav";
    CHECK((explorer_tags::parse(" Drums, kick ,, drums,") == std::vector<std::string>{"drums", "kick"}));
    CHECK(explorer_tags::join({"drums", "kick"}) == "drums, kick");
    CHECK(explorer_tags::of(kick).empty());
    explorer_tags::set(kick, {"Drums", "punchy", "drums"});
    CHECK((explorer_tags::of(kick) == std::vector<std::string>{"drums", "punchy"}));
    CHECK(!explorer_tags::isFavourite(kick));
    explorer_tags::setFavourite(kick, true);
    CHECK(explorer_tags::isFavourite(kick) && explorer_tags::of(kick).size() == 3);
    CHECK(explorer_tags::shown(kick) == "#drums #punchy");  // (★ is drawn before the name instead)
    explorer_tags::set(snare, {"drums"});
    CHECK((explorer_tags::all() == std::vector<std::string>{"drums", "favourite", "punchy"}));
    CHECK((explorer_tags::files("drums") == std::vector<std::string>{kick, snare}));
    CHECK(explorer_tags::files("favourite") == std::vector<std::string>{kick});
    // kept with the settings, read back
    CHECK(settings::get(explorer_tags::KEY).has(kick));
    explorer_tags::reload();
    CHECK(explorer_tags::isFavourite(kick) && explorer_tags::of(snare).size() == 1);
    // a file left without tags leaves the store; a file that has gone isn't listed
    explorer_tags::set(snare, {});
    CHECK(!settings::get(explorer_tags::KEY).has(snare));
    explorer_tags::set(ROOT + "/lib/gone.wav", {"drums"});
    CHECK(explorer_tags::files("drums") == std::vector<std::string>{kick});
    explorer_tags::set(ROOT + "/lib/gone.wav", {});
}

static void testSearch() {
    std::vector<explorer::Indexed> index = explorer::indexFolders({ROOT + "/lib"});
    CHECK(index.size() == 5);
    size_t total = 0;
    auto names = [&](const std::string& query) {
        std::vector<std::string> found;
        for (auto& path : explorer::search(index, query, 100, total)) found.push_back(util::baseName(path));
        std::sort(found.begin(), found.end());
        return found;
    };
    CHECK((names("kick OR snare") == std::vector<std::string>{"Kick A.wav", "Snare B.wav"}));
    CHECK((names("kick | snare") == std::vector<std::string>{"Kick A.wav", "Snare B.wav"}));
    CHECK((names("loop -120") == std::vector<std::string>{"Loop Dm.wav"}));
    CHECK((names("loop NOT 120") == std::vector<std::string>{"Loop Dm.wav"}));
    CHECK((names("punchy") == std::vector<std::string>{"Kick A.wav"}));  // (a tag, as a word)
    CHECK((names("tag:drums") == std::vector<std::string>{"Kick A.wav"}));
    CHECK(names("tag:drum").empty());  // (tag: is the whole tag)
    CHECK((names("type:midi") == std::vector<std::string>{"Riff.mid"}));
    CHECK(names("type:audio").size() == 4);
    CHECK(names("type:wav").size() == 4);
    CHECK((names("tag:favourite OR type:midi") == std::vector<std::string>{"Kick A.wav", "Riff.mid"}));
    CHECK(names("kick OR").size() == 1);  // (a dangling OR: as without it)
    CHECK(names("").size() == 5);
}

static void testKeys() {
    using key_detect::FileKey;
    auto key = [](const std::string& name) {
        FileKey k = key_detect::nameKey(name);
        return std::to_string(k.key) + "/" + std::to_string(k.minor);
    };
    CHECK(key("Pad_Am_90.wav") == "9/1");
    CHECK(key("Lead C#min 128bpm.wav") == "1/1");
    CHECK(key("keys-F#_minor.wav") == "6/1");
    CHECK(key("Ebmaj chords.wav") == "3/0");
    CHECK(key("Bass Bb.wav") == "10/-1");
    CHECK(key("Dmin.wav") == "2/1");
    CHECK(key("Kick A.wav") == "-1/-1");     // (a lone letter)
    CHECK(key("dance am loop.wav") == "-1/-1");  // (lower case before m)
    CHECK(key("bass.wav") == "-1/-1");
    CHECK(key_detect::semitonesBetween({9, 1}, {0, 0}) == 0);   // A minor is C major's relative
    CHECK(key_detect::semitonesBetween({2, 1}, {0, 0}) == -5);  // D minor (F major) to C major
    CHECK(key_detect::semitonesBetween({0, 0}, {7, 0}) == -5);  // C to G: down a fourth
    CHECK(key_detect::semitonesBetween({0, 0}, {5, -1}) == 5);
    CHECK(key_detect::semitonesBetween({-1, -1}, {5, 0}) == 0);
    // an acid chunk's root note (its "root set" flag), tempo and one-shot flag
    std::string acid = ROOT + "/acid.wav";
    writeSound(acid, 0.5, [](double t) { return 0.5 * std::sin(2 * M_PI * 440 * t); });
    addAcid(acid, 2, 57, 93.5f);
    tempo_detect::Acid a = tempo_detect::acid(acid);
    CHECK(a.rootNote == 9 && !a.oneShot && std::fabs(a.bpm - 93.5) < 1e-3);
    CHECK(key_detect::fileKey(acid).key == 9);
    addAcid(acid, 1, 60, 100);  // (a second chunk: the first one is read)
    CHECK(tempo_detect::acidTempo(acid) > 93);
}

static void testSynced() {
    std::string dir = ROOT + "/sync";
    util::makeDirs(dir);
    int sr = 44100;
    auto load = [&](const std::string& path) {
        AudioPtr audio;
        int rate = 0;
        std::string error;
        file_io::loadAudio(path, audio, rate, error);
        return audio;
    };
    auto clicks = [](double t) { return std::fmod(t, 0.6) < 0.01 ? 0.8 : 0.0; };  // a click every beat at 100 BPM
    std::string beat = dir + "/Beat 100bpm.wav";
    writeSound(beat, 2.4, clicks);
    std::string what;
    AudioPtr source = load(beat);
    AudioPtr played = explorer::synced(beat, source, sr, 120, {}, what);
    CHECK(played && played != source);
    CHECK(played && std::fabs((double)played->frames() / sr - 2.0) < 0.05);  // 4 beats at 120 BPM
    CHECK(what.find("100.0 BPM (file name) at 120.0") != std::string::npos);
    // a key in its name: moved into the song's (D minor, as F major, to C major: 5 down), its length kept
    std::string pad = dir + "/Pad_Dm.wav";
    writeSound(pad, 1.5, [](double t) { return 0.4 * std::sin(2 * M_PI * 293.66 * t); });
    source = load(pad);
    played = explorer::synced(pad, source, sr, 120, {0, 0}, what);
    CHECK(played != source && what.find("-5 semitones") != std::string::npos);
    CHECK(played && std::fabs((double)played->frames() / source->frames() - 1) < 0.05);
    // nothing known: as it is; an acid one-shot isn't stretched; no song tempo: as it is
    std::string hit = dir + "/Hit.wav";
    writeSound(hit, 0.3, [](double t) { return 0.5 * std::sin(2 * M_PI * 100 * t) * std::exp(-t * 10); });
    source = load(hit);
    CHECK(explorer::synced(hit, source, sr, 120, {0, 0}, what) == source && what.find("as it is") != std::string::npos);
    std::string shot = dir + "/Shot 90bpm.wav";
    writeSound(shot, 0.3, [](double t) { return 0.5 * std::sin(2 * M_PI * 100 * t); });
    addAcid(shot, 1, 0, 90);
    source = load(shot);
    CHECK(explorer::synced(shot, source, sr, 120, {}, what) == source);
    CHECK(explorer::synced(beat, load(beat), sr, 0, {}, what) != nullptr);
}

static void testSimilarSounds() {
    std::string dir = ROOT + "/kinds";
    writeKinds(dir);
    std::vector<std::string> paths;
    std::vector<std::vector<float>> features;
    for (const char* kind : {"kick", "snare", "hat", "pad"})
        for (int v = 0; v < 3; ++v) {
            paths.push_back(dir + "/" + kind + std::to_string(v) + ".wav");
            features.push_back(sound_features::ofFile(paths.back()));
            CHECK(features.back().size() == 34);
        }
    // each sound's nearest other sound is one of its own kind
    int right = 0;
    for (size_t i = 0; i < paths.size(); ++i) {
        std::vector<std::vector<float>> others = features;
        others[i].clear();  // (left out)
        std::vector<size_t> order = sound_features::nearest(features[i], others, 2);
        CHECK(order.size() == 2 && order[0] != i);
        bool same = !order.empty() && order[0] / 3 == i / 3;
        right += same;
        if (!same) std::printf("  %s: nearest %s\n", util::baseName(paths[i]).c_str(), util::baseName(paths[order[0]]).c_str());
    }
    CHECK(right == 12);
    // silence and unreadable files: nothing to compare
    AudioBuffer silent;
    silent.samples.assign(44100 * 2, 0.0f);
    CHECK(sound_features::of(silent, 44100).empty());
    CHECK(sound_features::ofFile(dir + "/missing.wav").empty());
    CHECK(sound_features::nearest({}, features, 3).empty());
}

static void testExplorerLists() {
    explorer::saveFolders({ROOT + "/lib"});
    settings::set(explorer::PREVIEW_KEY, Json(true));
    settings::set(explorer::SYNC_KEY, Json(false));
    Project project;
    audio::Engine engine(project);
    Window host;
    host.resizeWindow(config::EXPLORER_W, 640);
    Explorer* ex = host.add<Explorer>([](const std::string&) {}, engine);
    ex->project = &project;
    vbox(&host)->addWidget(ex);
    host.showWindow();
    CHECK(waitFor([&] { return !ex->indexing; }));
    CHECK(ex->syncButton && !ex->syncButton->isChecked() && ex->filterButton);
    // the folder box: the folder, the presets, ★ Favourites, This project, a collection per tag
    CHECK(ex->folderBox->findData(":favourites") > 0 && ex->folderBox->findData(":project") > 0);
    CHECK(ex->folderBox->findData(":tag:drums") > 0 && ex->folderBox->findData(":tag:punchy") > 0);
    CHECK(ex->folderBox->findData(":tag:favourite") < 0);
    // the tree shows ★ and the tags (a picture); a right-click opens the file's menu
    savePicture(host, "explorer_tree_tags_narrow");
    FileView* tree = ex->tree;
    int kickRow = -1;
    for (int i = 0; i < tree->rowCount(); ++i)
        if (tree->itemAtRow(i)->name == "Snare B.wav") kickRow = i;
    CHECK(kickRow >= 0);
    tree->setCurrent(tree->itemAtRow(kickRow));
    ui::Menu menu;
    ex->fillFileMenu(menu, tree->selectedPaths());
    CHECK(menu.actions().size() == 3);
    CHECK(menu.actions()[0]->checkable && !menu.actions()[0]->checked);
    CHECK(menu.actions()[2]->enabled);  // Find similar sounds
    ui::Menu::activate(menu.actions()[0].get());  // ★
    CHECK(explorer_tags::isFavourite(ROOT + "/lib/Snare B.wav"));
    // ★ Favourites: its files, searched inside it
    ex->folderBox->setCurrentIndex(ex->folderBox->findData(":favourites"));
    CHECK(ex->showingResults() && ex->results->isVisible() && !ex->tree->isVisible());
    CHECK(ex->results->rowCount() == 2);
    ex->searchBox->setText("snare");
    App::get().advanceTimers(0.2);
    CHECK((rows(ex->results) == std::vector<std::string>{"Snare B.wav"}));
    ex->searchBox->setText("");
    App::get().advanceTimers(0.2);
    // a tag's collection
    ex->folderBox->setCurrentIndex(ex->folderBox->findData(":tag:punchy"));
    CHECK((rows(ex->results) == std::vector<std::string>{"Kick A.wav"}));
    // This project: the samples the song uses
    auto clip = std::make_shared<Clip>();
    clip->sourcePath = ROOT + "/lib/Loop 120 Am.wav";
    clip->source = std::make_shared<AudioBuffer>();
    project.clips.append(clip);
    ex->folderBox->setCurrentIndex(ex->folderBox->findData(":project"));
    CHECK((rows(ex->results) == std::vector<std::string>{"Loop 120 Am.wav"}));
    // the filter menu adds to the search
    ex->folderBox->setCurrentIndex(0);
    CHECK(ex->tree->isVisible() && !ex->showingResults());
    ui::Menu filters;
    ex->fillFilterMenu(filters);
    CHECK(filters.actions().size() >= 6);  // audio, MIDI, ★, #drums, #punchy, …, Clear
    ui::Menu::activate(filters.actions()[1].get());
    App::get().advanceTimers(0.2);
    CHECK(ex->searchBox->text() == "type:midi" && (rows(ex->results) == std::vector<std::string>{"Riff.mid"}));
    ex->searchBox->setText("");
    App::get().advanceTimers(0.2);

    // tags edited: the tree shows them, the folder box gets the collection
    explorer_tags::set(ROOT + "/lib/Loop Dm.wav", {"loops", "dark"});
    ex->tagsChanged();
    CHECK(ex->folderBox->findData(":tag:loops") > 0);
    CHECK(ex->folderBox->currentData() == ROOT + "/lib");
    savePicture(host, "explorer_tree_tags_narrow");
    host.resizeWindow(560, 760);
    savePicture(host, "explorer_tree_tags_wide");

    // similar sounds: the kinds folder's sounds like a kick
    ex->addFolderPath(ROOT + "/kinds");
    CHECK(waitFor([&] { return !ex->indexing; }));
    ex->findSimilar(ROOT + "/kinds/kick0.wav");
    CHECK(waitFor([&] { return !ex->listTitle().empty(); }));
    CHECK(util::startsWith(ex->listTitle(), "Sounds like kick0.wav"));
    CHECK(ex->results->rowCount() >= 2 && util::startsWith(ex->results->itemAtRow(0)->name, "kick"));
    CHECK(ex->results->rowCount() >= 2 && util::startsWith(ex->results->itemAtRow(1)->name, "kick"));
    savePicture(host, "explorer_similar_wide");
    host.resizeWindow(config::EXPLORER_W, 640);
    savePicture(host, "explorer_similar_narrow");
    ex->searchBox->setText("x");
    App::get().advanceTimers(0.2);
    CHECK(ex->listTitle().empty());
    ex->searchBox->setText("");
    App::get().advanceTimers(0.2);

    // ♩ Sync: a loop previewed at the song's tempo
    ex->syncButton->click();
    CHECK(settings::value(explorer::SYNC_KEY, Json(false)).toBool());
    project.timing.bpm = 120;
    ex->preview(ROOT + "/lib/Loop 120 Am.wav");
    CHECK(waitFor([&] { return util::baseName(ex->shownPath()) == "Loop 120 Am.wav"; }));
    CHECK(ex->playedAudio() && std::abs(ex->playedAudio()->frames() - ex->shownAudio()->frames()) < engine.sr / 50);  // (at 120 BPM already)
    std::string beat = ROOT + "/lib/Beat 100bpm.wav";
    writeSound(beat, 2.4, [](double t) { return std::fmod(t, 0.6) < 0.01 ? 0.8 : 0.0; });
    App::get().advanceTimers(1.0);
    ex->preview(beat);
    CHECK(waitFor([&] { return ex->shownPath() == beat; }));
    CHECK(ex->playedAudio() != ex->shownAudio());
    CHECK(std::fabs((double)ex->playedAudio()->frames() / engine.sr - 2.0) < 0.05);
    CHECK(engine.previewVoice() && engine.previewVoice()->data == ex->playedAudio());
    CHECK(ex->status->text().find("at 120.0") != std::string::npos);
    savePicture(host, "explorer_sync_narrow");
    ex->stopPreview();
    ex->syncButton->click();
    util::removeFile(beat);
}

int main() {
    App::get().initHeadless();
    util::makeDirs("build/test-explorer-library-settings");
    std::remove("build/test-explorer-library-settings/settings.json");
    settings::setPath("build/test-explorer-library-settings/settings.json");
    explorer_tags::reload();
    std::string lib = ROOT + "/lib";
    std::string cmd = "rm -rf '" + ROOT + "'";
    CHECK(system(cmd.c_str()) == 0);
    util::makeDirs(lib);
    for (const char* name : {"Kick A.wav", "Snare B.wav", "Loop 120 Am.wav", "Loop Dm.wav"})
        writeSound(lib + "/" + name, 0.3, [](double t) { return 0.5 * std::sin(2 * M_PI * 220 * t); });
    util::writeFile(lib + "/Riff.mid", std::string("MThd\0\0\0\6\0\0\0\1\1\xe0MTrk\0\0\0\4\0\xff\x2f\0", 26));
    testTags();
    testSearch();
    testKeys();
    testSynced();
    testSimilarSounds();
    testExplorerLists();
    App::get().collectGarbage();
    TEST_MAIN_END();
}
