// Export and monitoring options (headless): the render options (sample rate by windowed sinc, mono, TPDF dither,
// the tail rung out, cut or wrapped), remembered; stems of the selected tracks only, and with the returns' and
// master's effects; the render and stems windows (pictures in build/ui-samples/export/); rendering from the command
// line (exbit --render); the cue output (the Explorer's preview and the metronome on another output pair); File →
// Save new version's names.
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "audio/engine.h"
#include "audio/sound_file.h"
#include "check.h"
#include "core/util.h"
#include "gfx/image.h"
#include "model/model.h"
#include "model/project_io.h"
#include "ui/autosave.h"
#include "ui/cue_output.h"
#include "ui/mix_export.h"
#include "ui/render_cli.h"
#include "ui/toolkit/menu.h"
#include "ui/toolkit/widget.h"

using namespace mix_export;

namespace {

const std::string OUT = "build/ui-samples/export";
const std::string TMP = "build/ui-samples/export/tmp";

std::vector<float> sine(double hz, double seconds, int sr, double amplitude = 0.5) {
    std::vector<float> out((size_t)(seconds * sr) * 2);
    for (size_t i = 0; i < out.size() / 2; i++) out[i * 2] = out[i * 2 + 1] = (float)(amplitude * std::sin(2 * M_PI * hz * i / sr));
    return out;
}

ClipPtr sineClip(int64_t start, double seconds, double amplitude, int sr, double hz = 440.0) {
    auto src = std::make_shared<AudioBuffer>();
    src->samples = sine(hz, seconds, sr, amplitude);
    ClipPtr c = makeAudioClip("sine", src, sr, sr);
    c->start = start;
    return c;
}

double rms(const std::vector<float>& a, size_t from = 0, size_t to = 0) {
    to = to ? std::min(to, a.size()) : a.size();
    double sum = 0;
    for (size_t i = from; i < to; i++) sum += (double)a[i] * a[i];
    return to > from ? std::sqrt(sum / (to - from)) : 0;
}

double peak(const std::vector<float>& a) {
    double p = 0;
    for (float v : a) p = std::max(p, (double)std::fabs(v));
    return p;
}

void picture(ui::Window& w, const std::string& name) {
    w.showWindow();
    ui::App::get().doLayouts();
    w.update();
    ui::App::get().tick();
    util::makeDirs(OUT);
    savePng(OUT + "/" + name + ".png", w.framebuffer());
    w.hideWindow();
}

// the pieces: resampling (length, pitch kept, what can't be at the new rate filtered out), wrapping, mono, dither
void testPieces() {
    std::vector<float> a = sine(1000, 1.0, 48000);
    std::vector<float> b = resample(a, 48000, 44100);
    CHECK(b.size() / 2 == 44100);
    int crossings = 0;  // (a 1 kHz tone still: 2000 zero crossings a second)
    for (size_t i = 1; i < b.size() / 2; i++) crossings += (b[(i - 1) * 2] < 0) != (b[i * 2] < 0);
    CHECK(std::abs(crossings - 2000) <= 2);
    CHECK_NEAR(rms(b, 2000, b.size() - 2000), rms(a), 0.01);
    std::vector<float> high = sine(30000, 0.5, 96000);  // (over 44.1 kHz's Nyquist: gone, not folded down)
    std::vector<float> down = resample(high, 96000, 44100);
    CHECK(rms(down, 2000, down.size() - 2000) < 0.003);
    CHECK(resample(a, 48000, 48000) == a);
    std::vector<float> up = resample(sine(1000, 0.5, 44100), 44100, 96000);
    CHECK(up.size() / 2 == 48000 && std::fabs(rms(up, 2000, up.size() - 2000) - 0.5 / std::sqrt(2.0)) < 0.01);

    std::vector<float> w = {1, 1, 2, 2, 3, 3, 4, 4, 5, 5};  // 5 frames wrapped to 2: 1+3+5, 2+4
    wrapTail(w, 2);
    CHECK((w == std::vector<float>{9, 9, 6, 6}));
    std::vector<float> m = toMono({1, 0, 0.5f, 0.5f});
    CHECK((m == std::vector<float>{0.5f, 0.5f}));

    std::vector<float> silence(20000, 0.0f);
    dither(silence, 16);
    double lsb = 1.0 / 32768, mean = 0;
    bool within = true, any = false;
    for (float v : silence) within = within && std::fabs(v) <= lsb + 1e-9, any = any || v != 0, mean += v;
    CHECK(within && any && std::fabs(mean / silence.size()) < lsb * 0.05);
    CHECK_NEAR(rms(silence), lsb / std::sqrt(6.0), lsb * 0.05);  // (triangular over ±1 LSB)

    Options o;
    o.sampleRate = 44100, o.mono = true, o.dither = true, o.selectedOnly = true, o.withEffects = true;
    saveOptions(o);
    Options back = savedOptions();
    CHECK(back.sampleRate == 44100 && back.mono && back.dither && back.selectedOnly && back.withEffects);
    settings::set(OPTIONS_KEY, Json::parse("{\"rate\": 12345, \"mono\": 7}"));  // (damaged: the defaults)
    back = savedOptions();
    CHECK(back.sampleRate == 0 && !back.mono);
}

// Render project with options: at 44.1 kHz, mono, dithered 16-bit, its tail wrapped round; the windows
void testRender() {
    Project project;
    audio::Engine engine(project);
    int sr = engine.sr;
    TrackPtr track = project.addTrack(Kind::Audio);
    ClipPtr clip = sineClip(0, 1.0, 0.25, sr);
    clip->track = track;
    project.addClip(clip);
    std::string target = TMP + "/wrapped";
    MixExportHost host;
    Options chosen;
    host.askFormat = [&](std::string& filter, std::string& normalizing) {
        filter = formats()[1].filter;  // (WAV 16-bit)
        normalizing = normalizeChoices()[0].text;
        return true;
    };
    host.askOptions = [&](Options& o) { return o = chosen, true; };
    host.askFile = [&](std::string& path, std::string& filter) { return path = target, filter.clear(), true; };
    MixExporter x(host, engine);
    chosen.sampleRate = 44100, chosen.mono = true, chosen.dither = true, chosen.tail = Tail::Wrap;
    std::string path = x.renderProject();
    CHECK(path == target + ".wav");
    SoundData d;
    std::string error;
    CHECK(readSoundFile(path, d, error) && d.channels == 1 && d.sampleRate == 44100);
    CHECK(std::abs((long)d.frames() - 44100) <= 1);  // (exactly the song: the tail wrapped into it)
    CHECK(std::fabs(peak(d.samples) - 0.25) < 0.01);
    // cut: the selection's length exactly
    chosen = Options();
    chosen.tail = Tail::Cut;
    target = TMP + "/cut";
    path = x.renderProject();
    CHECK(readSoundFile(path, d, error) && d.channels == 2 && d.sampleRate == sr && d.frames() == (size_t)sr);

    // the windows: their choices, as shown and given back
    Options shown;
    shown.sampleRate = 96000, shown.dither = true, shown.tail = Tail::Wrap, shown.mono = true;
    RenderDialog r(nullptr, formats()[1].filter, normalizeChoices()[1].text, shown);
    Options got = r.options();
    CHECK(got.sampleRate == 96000 && got.dither && got.tail == Tail::Wrap && got.mono);
    CHECK(r.rate->count() == (int)sampleRates().size() && !r.dither->toolTip().empty());
    picture(r, "render-dialog");
    StemsDialog s(nullptr, formats()[0].filter, shown, false);
    CHECK(!s.selectedOnly->isEnabled() && !s.options().selectedOnly);
    s.withEffects->setChecked(true);
    CHECK(s.options().withEffects && s.options().sampleRate == 96000);
    picture(s, "stems-dialog");
}

// stems: the selected tracks only; with the returns' and master's effects (the master volume here, a send to a
// return), each sounds as in the mix, and the returns aren't stems of their own then
void testStems() {
    Project project;
    audio::Engine engine(project);
    int sr = engine.sr;
    TrackPtr a = project.addTrack(Kind::Audio), b = project.addTrack(Kind::Audio);
    a->name = "Lead", b->name = "Pad";
    TrackPtr ret = project.addTrack(Kind::Return);
    ret->name = "Reverb";
    a->sends = std::vector<Send>{Send{ret, 0.0, false}};
    a->muted = true;  // (mute and solo don't matter to stems)
    ClipPtr ca = sineClip(0, 1.0, 0.2, sr), cb = sineClip(0, 1.0, 0.2, sr, 220);
    ca->track = a, cb->track = b;
    project.addClip(ca);
    project.addClip(cb);
    std::string folder = TMP + "/stems";
    util::makeDirs(folder);
    for (auto& e : util::listDir(folder)) util::removeFile(util::joinPath(folder, e.name));
    MixExportHost host;
    Options chosen;
    host.askFolder = [&] { return folder; };
    host.askOptions = [&](Options& o) { return o = chosen, true; };
    host.selectedTracks = [&] { return std::vector<TrackPtr>{a}; };
    host.masterDb = [] { return -6.0; };
    MixExporter x(host, engine);
    std::vector<std::string> plain = x.exportStems();
    CHECK(plain.size() == 3);  // Lead, Pad, Reverb (what Lead sends it)
    chosen.selectedOnly = true;
    std::vector<std::string> only = x.exportStems();
    CHECK(only.size() == 1 && util::baseName(only[0]).find("Lead") != std::string::npos);
    chosen.withEffects = true, chosen.selectedOnly = false;
    std::vector<std::string> wet = x.exportStems();
    CHECK(wet.size() == 2);  // (the return's sound is in the stems now)
    SoundData dry, withFx, pad;
    std::string error;
    CHECK(readSoundFile(plain[0], dry, error) && readSoundFile(wet[0], withFx, error) && readSoundFile(wet[1], pad, error));
    // Lead's stem: its own sound plus what its send makes the return play, at the master's -6 dB: about as loud
    // as dry (twice, then halved); Pad alone at -6 dB: half its dry level
    double dryLevel = rms(dry.samples), wetLevel = rms(withFx.samples), padLevel = rms(pad.samples);
    printf("  stems: Lead dry %.4f, with effects %.4f; Pad with effects %.4f\n", dryLevel, wetLevel, padLevel);
    CHECK(dryLevel > 0.05 && std::fabs(wetLevel / dryLevel - 1.0) < 0.1);
    CHECK(std::fabs(padLevel / dryLevel - 0.5) < 0.05);
    CHECK(a->muted && !b->muted && !ret->muted);  // (as they were)
    // a 16-bit stem at 44.1 kHz
    chosen = Options();
    chosen.sampleRate = 44100;
    settings::set(STEMS_FORMAT_KEY, formats()[1].filter);
    std::vector<std::string> small = x.exportStems();
    CHECK(!small.empty() && readSoundFile(small[0], dry, error) && dry.sampleRate == 44100);
}

// exbit --render: a saved project rendered without a window; a wrong argument says how, exit code 2
void testCommandLine() {
    Project project;
    TrackPtr t = project.addTrack(Kind::Audio);
    ClipPtr c = sineClip(0, 0.5, 0.3, 48000);
    c->track = t;
    project.addClip(c);
    std::string song = util::absolutePath(TMP + "/cli/song.json"), error;
    util::makeDirs(util::dirName(song));
    project_io::MasterSettings ms;
    CHECK(project_io::saveProject(song, project, 48000, ms, error));
    std::string out = util::absolutePath(TMP + "/cli/out.flac");
    util::removeFile(out);
    CHECK(render_cli::run({song, "-o", out, "--format", "flac", "--rate", "44100"}) == 0);
    SoundData d;
    CHECK(readSoundFile(out, d, error) && d.sampleRate == 44100 && d.frames() >= 22000);
    CHECK(render_cli::run({song, "--format", "nonsense"}) == 2);
    CHECK(render_cli::run({}) == 2);
    CHECK(render_cli::run({TMP + "/cli/missing.json"}) == 1);
    std::string stems = util::absolutePath(TMP + "/cli/stems");
    util::makeDirs(stems);
    for (auto& e : util::listDir(stems)) util::removeFile(util::joinPath(stems, e.name));
    CHECK(render_cli::run({song, "--stems", "-o", stems}) == 0 && util::listDir(stems).size() == 1);
}

// the cue output: the Explorer's preview and the metronome on another pair (as loud as set, not the master's
// volume); a pair the device hasn't: with the mix, as before
void testCue() {
    Project project;
    audio::Engine engine(project);
    engine.channels = 4;
    auto clicks = std::make_shared<AudioBuffer>();
    clicks->samples.assign(512 * 2, 0.5f);
    engine.masterGain = 0.5;
    std::vector<float> out(256 * 4);
    engine.previewOutput = 2;
    engine.preview(clicks, 0, false, 1.0);
    engine.callback(nullptr, out.data(), 256);
    CHECK(out[0] == 0 && out[1] == 0 && out[2] == 0.5f && out[3] == 0.5f);
    engine.previewOutput = 6;  // (Out 7/8: not there)
    engine.callback(nullptr, out.data(), 256);
    CHECK(out[0] == 0.25f && out[2] == 0);
    // Options → Cue output: Off, Out 3/4; the preview there (by default), the metronome when chosen; remembered
    ui::Menu menu;
    cue_output::fillMenu(&menu, engine);
    ui::Action* pair = nullptr;
    for (auto& a : menu.actions())
        if (a->text == "Out 3/4") pair = a.get();
    CHECK(pair != nullptr && menu.actions()[0]->checked);
    if (pair) pair->toggled(true);
    CHECK(engine.previewOutput == 2 && engine.clickOutput == -1 && settings::get(cue_output::OUTPUT_KEY).toInt() == 2);
    cue_output::fillMenu(&menu, engine);
    menu.actions().back()->toggled(true);  // (Metronome on the cue output)
    CHECK(engine.clickOutput == 2);
    settings::set(cue_output::OUTPUT_KEY, 3);  // (damaged: off)
    cue_output::apply(engine);
    CHECK(engine.previewOutput == -1 && engine.clickOutput == -1);
}

// File → Save new version: Song.json → Song_2.json, then _3…; numbers in use skipped
void testNewVersion() {
    std::string folder = util::absolutePath(TMP + "/versions");
    util::makeDirs(folder);
    for (auto& e : util::listDir(folder)) util::removeFile(util::joinPath(folder, e.name));
    std::string song = folder + "/Song.json";
    CHECK(project_io::nextVersion(song) == folder + "/Song_2.json");
    CHECK(project_io::nextVersion(folder + "/Song_2.json") == folder + "/Song_3.json");
    util::writeFile(folder + "/Song_3.json", "{}");
    CHECK(project_io::nextVersion(folder + "/Song_2.json") == folder + "/Song_4.json");
    CHECK(project_io::nextVersion(folder + "/Mix_v_.json") == folder + "/Mix_v__2.json");
    // Options → Autosave and backups: chosen, remembered; out of range brought into it
    CHECK(autosave::intervalMinutes() == 1 && autosave::backupsKept() == project_io::BACKUPS_KEPT);
    ui::Menu menu;
    autosave::fillMenu(&menu);
    for (auto& a : menu.actions())
        if (a->text == "5 minutes" || a->text == "20") a->toggled(true);
    CHECK(autosave::intervalMinutes() == 5 && autosave::backupsKept() == 20);
    settings::set(autosave::MINUTES_KEY, 500);
    settings::set(autosave::BACKUPS_KEY, "many");
    CHECK(autosave::intervalMinutes() == 60 && autosave::backupsKept() == project_io::BACKUPS_KEPT);
}

}  // namespace

int main() {
    std::string scratch = util::absolutePath(TMP);
    util::makeDirs(scratch);
    util::removeFile(util::joinPath(scratch, "settings.json"));  // (each run from the defaults: not the last run's choices)
    settings::setPath(util::joinPath(scratch, "settings.json"));
    ui::App::get().initHeadless();
    testPieces();
    testRender();
    testStems();
    testCommandLine();
    testCue();
    testNewVersion();
    TEST_MAIN_END();
}
