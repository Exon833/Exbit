// Tests of the multisample sampler (audio/sampler.h MULTISAMPLE, model.h SampleZone): zones chosen by key and
// velocity, round robin (clips, live notes, a Pad Kit pad with a choke group), the zone helpers, saving and loading,
// SFZ and SF2 import (importers/sampler_import.h) with what they skip, and the zone editor in the sampler's and the
// Pad Kit's windows and in the terminal.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "audio/engine.h"
#include "audio/padkit.h"
#include "audio/sampler.h"
#include "audio/sound_file.h"
#include "check.h"
#include "core/util.h"
#include "gfx/image.h"
#include "importers/sampler_import.h"
#include "model/model.h"
#include "model/project_io.h"
#include "tui/screen.h"
#include "tui/window_view.h"
#include "ui/pad_kit_dialog.h"
#include "ui/sampler_dialog.h"
#include "ui/zone_editor.h"

namespace {
const int SR = 48000;
const std::string TMP = "build/test-tmp/multisample";
const std::string PICTURES = "build/ui-samples/multisample";

// a clip holding a steady level (stereo, frames at rate sr)
ClipPtr steady(float level, int64_t frames = 24000, const std::string& name = "steady.wav", int sr = SR) {
    auto b = std::make_shared<AudioBuffer>();
    b->samples.assign((size_t)frames * 2, level);
    auto c = std::make_shared<Clip>();
    c->kind = Kind::Audio;
    c->name = name;
    c->source = b;
    c->sourceSr = sr;
    return c;
}

Note noteAt(int pitch, double start, double velocity = 100, double length = 0.05) {
    Note n;
    n.pitch = pitch;
    n.start = start;
    n.end = start + length;
    n.velocity = velocity;
    return n;
}

// the level of a rendering a little after `seconds` (left channel)
float levelAt(const AudioPtr& a, double seconds) {
    size_t i = (size_t)((seconds + 0.01) * SR) * 2;
    return a && i < a->samples.size() ? a->samples[i] : 0.0f;
}

SampleZone zone(const ClipPtr& sample, int lowKey, int highKey, int lowVelocity = 0, int highVelocity = 127) {
    SampleZone z = sampler::newZone(sample);
    z.lowKey = lowKey, z.highKey = highKey, z.lowVelocity = lowVelocity, z.highVelocity = highVelocity;
    z.root = 60;
    return z;
}

// a one-shot sampler with no attack: a note's level is its zone's sample's
SamplerSettings oneShot(std::vector<SampleZone> zones) {
    SamplerSettings s;
    s.oneShot = true, s.attack = 0, s.velocity = 0;
    sampler::setZones(s, std::move(zones));
    return s;
}
}  // namespace

// a note plays the zones its key and velocity fall in (overlapping zones: together)
static void testZonesByKeyAndVelocity() {
    SamplerSettings s = oneShot({zone(steady(0.1f), 0, 59), zone(steady(0.2f), 60, 127, 0, 63),
                                 zone(steady(0.4f), 60, 127, 64, 127), zone(steady(0.05f), 70, 70)});
    CHECK(s.sample == s.zones[0].sample);  // (the first zone's sample: what the window names, what old readers find)
    AudioPtr a = sampler::render(s, {noteAt(40, 0.0), noteAt(60, 0.1, 30), noteAt(60, 0.2, 100), noteAt(70, 0.3, 100)},
                                 SR, 0.5);
    // (each a steady level: one note at a time, each one-shot to its sample's end, so they pile up)
    CHECK_NEAR(levelAt(a, 0.0), 0.1, 1e-4);
    CHECK_NEAR(levelAt(a, 0.1), 0.1 + 0.2, 1e-4);
    CHECK_NEAR(levelAt(a, 0.2), 0.1 + 0.2 + 0.4, 1e-4);
    CHECK_NEAR(levelAt(a, 0.3), 0.1 + 0.2 + 0.4 + 0.4 + 0.05, 1e-4);
    // renderNote: the same zones; a key no zone covers is silent
    std::vector<float> one = sampler::renderNote(s, 75, 100, 0.1, SR);
    CHECK(!one.empty() && std::fabs(one[200] - 0.4f) < 1e-4);
    SamplerSettings gap = oneShot({zone(steady(0.1f), 0, 59)});
    CHECK(sampler::renderNote(gap, 80, 100, 0.1, SR).empty());
    // a zone's root, tuning and level: an octave up plays twice as fast (half as long), -6 dB is half as loud
    SampleZone up = zone(steady(0.5f, 4800), 0, 127);
    up.root = 48, up.gainDb = -20 * std::log10(2.0);
    SamplerSettings tuned = oneShot({up});
    std::vector<float> octave = sampler::renderNote(tuned, 60, 100, 0.01, SR);
    CHECK(std::llabs((long long)octave.size() / 2 - 2400) < 4);
    CHECK_NEAR(octave[100], 0.25, 1e-3);
    // the sampler's own start and end trim every zone's part (a zone's 0…1 is the sampler's start…end)
    SamplerSettings trimmed = oneShot({zone(steady(0.5f, 10000), 0, 127)});
    trimmed.start = 0.5;
    CHECK(std::llabs((long long)sampler::renderNote(trimmed, 60, 100, 0.01, SR).size() / 2 - 5000) < 4);
}

// round robin: a zone with a sequence of n plays every n-th note of its key, in time order
static void testRoundRobin() {
    std::vector<SampleZone> zones = sampler::roundRobin({zone(steady(0.5f, 2400), 0, 127), zone(steady(-0.5f, 2400), 0, 127)});
    CHECK(zones[0].sequenceLength == 2 && zones[0].sequencePosition == 1 && zones[1].sequencePosition == 2);
    SamplerSettings s = oneShot(zones);
    std::vector<Note> notes;
    for (int i = 0; i < 4; i++) notes.push_back(noteAt(60, 0.1 * i));
    std::swap(notes[0], notes[3]);  // (counted in time order, whatever order the clip keeps them in)
    AudioPtr a = sampler::render(s, notes, SR, 0.5);
    CHECK(levelAt(a, 0.0) > 0.4f && levelAt(a, 0.1) < -0.4f && levelAt(a, 0.2) > 0.4f && levelAt(a, 0.3) < -0.4f);
    // live: each note of a key takes the next turn
    TrackPtr t = std::make_shared<Track>("Keys", Kind::Midi);
    t->sampler = std::make_shared<SamplerSettings>(s);
    live::NoteRender r = sampler::noteRenderer(*t);
    CHECK(r.render != nullptr);
    if (r.render) {
        std::vector<float> first = r.render(60, 100, 0.05, SR), second = r.render(60, 100, 0.05, SR),
                           third = r.render(60, 100, 0.05, SR);
        CHECK(!first.empty() && !second.empty() && !third.empty());
        if (!first.empty() && !second.empty() && !third.empty())
            CHECK(first[100] > 0.4f && second[100] < -0.4f && third[100] > 0.4f);
    }
    // a Pad Kit pad: velocity layers and round robin, its notes cut by its choke group still taking turns
    PadKit kit;
    Pad pad = padkit::newPad(steady(0.5f, 2400), 36);
    pad.sound.velocity = 0;  // (each layer at its own level, whatever the velocity)
    std::vector<SampleZone> layers = sampler::spreadVelocities({zone(steady(0.1f, 2400), 0, 127), zone(steady(0.5f, 2400), 0, 127)});
    CHECK(layers[0].lowVelocity == 0 && layers[0].highVelocity == 63 && layers[1].lowVelocity == 64 && layers[1].highVelocity == 127);
    SampleZone loudAgain = zone(steady(-0.5f, 2400), 0, 127, 64, 127);
    layers[1].sequenceLength = loudAgain.sequenceLength = 2;
    loudAgain.sequencePosition = 2;
    layers.push_back(loudAgain);
    sampler::setZones(pad.sound, layers);
    pad.choke = 1;
    kit.pads[0] = pad;
    kit.pads[1] = padkit::newPad(steady(0.0f, 2400), 37);
    kit.pads[1].choke = 1;
    AudioPtr hits = padkit::render(kit, {noteAt(36, 0.0, 30), noteAt(36, 0.1, 100), noteAt(36, 0.2, 100), noteAt(37, 0.25, 100),
                                         noteAt(36, 0.3, 100)},
                                   SR, 0.5);
    CHECK_NEAR(levelAt(hits, 0.0), 0.1, 1e-3);   // (soft: the soft layer)
    CHECK_NEAR(levelAt(hits, 0.1), 0.5, 1e-3);   // (loud: its first turn)
    CHECK_NEAR(levelAt(hits, 0.2), -0.5, 1e-3);  // (its second, cut off by pad 2 at 0.25)
    CHECK_NEAR(levelAt(hits, 0.3), 0.5, 1e-3);   // (its first again)
    // live pads take turns too
    live::NoteRender pr = padkit::noteRenderer(std::make_shared<PadKit>(kit));
    std::vector<float> h1 = pr.render(36, 100, 0.05, SR), h2 = pr.render(36, 100, 0.05, SR);
    CHECK(!h1.empty() && !h2.empty() && h1[100] > 0.4f && h2[100] < -0.4f);
}

// the helpers: keys spread between the roots, a new zone's root from its file name
static void testHelpers() {
    std::vector<SampleZone> zones;
    for (const char* name : {"Piano C5.wav", "Piano C3.wav", "Piano C4.wav"}) zones.push_back(sampler::newZone(steady(0.1f, 100, name)));
    CHECK(zones[0].root == 72 && zones[1].root == 48 && zones[2].root == 60);
    zones = sampler::spreadKeys(zones);
    CHECK(zones[0].root == 48 && zones[0].lowKey == 0 && zones[0].highKey == 54);
    CHECK(zones[1].root == 60 && zones[1].lowKey == 55 && zones[1].highKey == 66);
    CHECK(zones[2].root == 72 && zones[2].lowKey == 67 && zones[2].highKey == 127);
    // with no zones the sampler is what it always was
    SamplerSettings plain;
    plain.sample = steady(0.3f);
    SamplerSettings same = plain;
    sampler::setZones(same, {});
    CHECK(same == plain && same.sample == plain.sample);
}

// saving and loading: zones (the sampler's, a pad's) come back; an old project's sampler has none
static void testSaveLoad() {
    util::makeDirs(TMP);
    Project p;
    TrackPtr t = p.addTrack(Kind::Midi);
    SampleZone a = zone(steady(0.1f, 1000, "low.wav"), 0, 59, 1, 100), b = zone(steady(0.2f, 1200, "high.wav"), 60, 127);
    a.root = 48, a.tune = 0.25, a.gainDb = -3, a.start = 0.1, a.end = 0.9, a.loopStart = 0.5;
    a.loopMode = SampleZone::Loop, a.sequenceLength = 3, a.sequencePosition = 2;
    t->sampler = std::make_shared<SamplerSettings>(oneShot({a, b}));
    TrackPtr d = p.addTrack(Kind::Midi);
    auto kit = std::make_shared<PadKit>();
    sampler::setZones(kit->pads[2].sound, {zone(steady(0.3f, 900, "soft.wav"), 0, 127, 0, 63), zone(steady(0.4f, 900, "hard.wav"), 0, 127, 64, 127)});
    d->padKit = kit;
    std::string error, path = TMP + "/zones.tdaw";
    project_io::MasterSettings master;
    CHECK(project_io::saveProject(path, p, SR, master, error));
    Project q;
    CHECK(project_io::loadProject(path, q, SR, master, error));
    CHECK(q.tracks.size() == 2 && q.tracks[0]->sampler && q.tracks[1]->padKit);
    if (q.tracks.size() != 2 || !q.tracks[0]->sampler || !q.tracks[1]->padKit) return;
    const SamplerSettings& back = *q.tracks[0]->sampler;
    CHECK(back.zones.size() == 2 && back.sample == back.zones[0].sample);
    if (back.zones.size() == 2) {
        SampleZone z = back.zones[0];
        CHECK(z.sample && z.sample->source && z.sample->source->frames() == 1000);
        CHECK(back.zones[1].sample && back.zones[1].sample->source->frames() == 1200);
        z.sample = a.sample;
        CHECK(z == a);
    }
    const Pad& pad = q.tracks[1]->padKit->pads[2];
    CHECK(pad.sound.zones.size() == 2 && !pad.empty() && pad.sound.zones[1].lowVelocity == 64);
    // every zone's sample is among the project's audio (saved, relinked, collected)
    CHECK(project_io::allAudioHolders(q).size() >= 4);
}

namespace {
void put16(std::string& o, int v) { o += (char)(v & 0xff), o += (char)((v >> 8) & 0xff); }
void put32(std::string& o, uint32_t v) { put16(o, (int)(v & 0xffff)), put16(o, (int)(v >> 16)); }
std::string chunk(const std::string& id, const std::string& data) {
    std::string o = id;
    put32(o, (uint32_t)data.size());
    return o + data + (data.size() % 2 ? std::string(1, '\0') : std::string());
}
std::string name20(const std::string& n) { return (n + std::string(20, '\0')).substr(0, 20); }
std::string gen(int oper, int amount) {
    std::string o;
    put16(o, oper), put16(o, amount);
    return o;
}
std::string range(int oper, int lo, int hi) { return gen(oper, lo | (hi << 8)); }

// a SoundFont: presets "Test Piano" and "Drums" playing one instrument: a global zone (attack 0.5 s), a zone
// below C4 (sample "low", 16-bit at 22050 Hz, root 48) and one from C4 up (sample "high", looped, root 72)
std::string testSoundFont() {
    std::string smpl;
    for (int i = 0; i < 1000; i++) put16(smpl, 8192);  // (0.25)
    for (int i = 0; i < 46; i++) put16(smpl, 0);
    for (int i = 0; i < 1000; i++) put16(smpl, -16384);  // (-0.5)
    for (int i = 0; i < 46; i++) put16(smpl, 0);
    std::string phdr, pbag, pgen, inst, ibag, igen, shdr, mod(10, '\0');
    int p = 0;
    for (const char* n : {"Test Piano", "Drums", "EOP"}) {
        phdr += name20(n);
        put16(phdr, p), put16(phdr, 0), put16(phdr, p);
        put32(phdr, 0), put32(phdr, 0), put32(phdr, 0);
        p++;
    }
    for (int i : {0, 1, 2}) put16(pbag, i), put16(pbag, 0);
    pgen = gen(41, 0) + gen(41, 0) + gen(0, 0);
    inst = name20("Inst");
    put16(inst, 0);
    inst += name20("EOI");
    put16(inst, 3);
    for (int i : {0, 1, 3, 7}) put16(ibag, i), put16(ibag, 0);
    igen = gen(34, -1200) + range(43, 0, 59) + gen(53, 0) + range(43, 60, 127) + gen(58, 72) + gen(54, 1) + gen(53, 1) + gen(0, 0);
    auto sample = [&](const std::string& n, uint32_t start, uint32_t rate, int pitch) {
        shdr += name20(n);
        put32(shdr, start), put32(shdr, start + 1000), put32(shdr, start + 100), put32(shdr, start + 900), put32(shdr, rate);
        shdr += (char)pitch, shdr += '\0';
        put16(shdr, 0), put16(shdr, n == "EOS" ? 0 : 1);
    };
    sample("low", 0, 22050, 48);
    sample("high", 1046, 44100, 60);
    sample("EOS", 0, 0, 0);
    std::string info = "INFO" + chunk("ifil", std::string("\x02\0\x04\0", 4)) + chunk("INAM", "Test\0");
    std::string sdta = "sdta" + chunk("smpl", smpl);
    std::string pdta = "pdta" + chunk("phdr", phdr) + chunk("pbag", pbag) + chunk("pmod", mod) + chunk("pgen", pgen) +
                       chunk("inst", inst) + chunk("ibag", ibag) + chunk("imod", mod) + chunk("igen", igen) + chunk("shdr", shdr);
    return chunk("RIFF", "sfbk" + chunk("LIST", info) + chunk("LIST", sdta) + chunk("LIST", pdta));
}

std::string writeSteadyWav(const std::string& name, float level, int frames) {
    std::vector<float> s((size_t)frames * 2, level);
    std::string path = util::joinPath(TMP, name), error;
    CHECK(writeWav(path, s.data(), (size_t)frames, 2, SR, SampleFormat::Float32, error));
    return path;
}
}  // namespace

static void testSfz() {
    util::makeDirs(TMP + "/samples");
    writeSteadyWav("samples/low soft.wav", 0.1f, 1000);
    writeSteadyWav("samples/loud.wav", 0.5f, 1000);
    std::string sfz =
        "// a test instrument\n"
        "<control> default_path=samples/\n"
        "<global> ampeg_release=0.5 amp_veltrack=100\n"
        "<group> lovel=1 hivel=63 seq_length=2\n"
        "<region> sample=low soft.wav key=c3 seq_position=1\n"
        "<region> sample=low soft.wav lokey=c#3 hikey=50 pitch_keycenter=48 seq_position=2 tune=50 transpose=1\n"
        "<group> lovel=64 hivel=127\n"
        "<region> sample=loud.wav lokey=0 hikey=127 pitch_keycenter=60 loop_mode=loop_continuous loop_start=100 loop_end=899\n"
        "  volume=-6 offset=10\n"
        "<region> sample=missing.wav key=72\n"
        "<region> sample=*sine key=73\n"
        "/* a block\n comment */\n"
        "<region> sample=loud.wav key=74 cutoff=500 cutoff=600\n";
    std::string path = TMP + "/test.sfz";
    CHECK(util::writeFile(path, sfz));
    sampler_import::Loaded got = sampler_import::load(path);
    CHECK(got.settings && got.error.empty());
    if (!got.settings) return;
    const SamplerSettings& s = *got.settings;
    CHECK(s.zones.size() == 4);
    if (s.zones.size() != 4) return;
    CHECK(s.zones[0].lowKey == 48 && s.zones[0].highKey == 48 && s.zones[0].root == 48);
    CHECK(s.zones[0].lowVelocity == 1 && s.zones[0].highVelocity == 63);
    CHECK(s.zones[0].sequenceLength == 2 && s.zones[0].sequencePosition == 1 && s.zones[1].sequencePosition == 2);
    CHECK(s.zones[1].lowKey == 49 && s.zones[1].highKey == 50 && s.zones[1].root == 48);
    CHECK_NEAR(s.zones[1].tune, 1.5, 1e-9);
    CHECK(s.zones[0].sample && s.zones[0].sample == s.zones[1].sample);  // (a file used twice: loaded once)
    const SampleZone& loud = s.zones[2];
    CHECK(loud.lowVelocity == 64 && loud.highVelocity == 127 && loud.loopMode == SampleZone::Loop);
    CHECK_NEAR(loud.gainDb, -6, 1e-9);
    CHECK_NEAR(loud.start, 0.01, 1e-9);
    CHECK_NEAR(loud.loopStart, 0.1, 1e-9);
    CHECK_NEAR(loud.end, 0.9, 1e-9);
    CHECK_NEAR(s.release, 0.5, 1e-9);
    CHECK_NEAR(s.velocity, 1.0, 1e-9);
    std::string skipped;
    for (const std::string& m : got.skipped) skipped += m + "\n";
    std::printf("SFZ skipped:\n%s", skipped.c_str());
    CHECK(skipped.find("missing.wav") != std::string::npos);
    CHECK(skipped.find("*sine") != std::string::npos);
    CHECK(skipped.find("cutoff") != std::string::npos && skipped.find("2 times") != std::string::npos);
    // it plays: a soft C3 is the soft sample
    std::vector<float> soft = sampler::renderNote(s, 48, 30, 0.01, SR);
    CHECK(soft.size() > 400 && std::fabs(soft[400] - 0.1f * 30 / 127) < 0.002f);  // (after its attack; amp_veltrack 100 %)
    // bad files: a message, never a crash
    CHECK(!sampler_import::load(TMP + "/nothing-here.sfz").settings);
    CHECK(util::writeFile(TMP + "/empty.sfz", "<region> sample=missing.wav\n"));
    sampler_import::Loaded none = sampler_import::load(TMP + "/empty.sfz");
    CHECK(!none.settings && !none.error.empty());
}

static void testSf2() {
    util::makeDirs(TMP);
    std::string path = TMP + "/test.sf2";
    CHECK(util::writeFile(path, testSoundFont()));
    std::string error;
    std::vector<std::string> presets = sampler_import::sf2Presets(path, error);
    CHECK(presets.size() == 2 && error.empty());
    if (presets.size() == 2) CHECK(presets[0].find("Test Piano") != std::string::npos && presets[1].find("Drums") != std::string::npos);
    sampler_import::Loaded got = sampler_import::load(path, 0);
    CHECK(got.settings && got.error.empty());
    if (!got.settings) return;
    const SamplerSettings& s = *got.settings;
    CHECK(s.zones.size() == 2);
    if (s.zones.size() != 2) return;
    const SampleZone &low = s.zones[0], &high = s.zones[1];
    CHECK(low.lowKey == 0 && low.highKey == 59 && low.root == 48 && low.loopMode == SampleZone::NoLoop);
    CHECK(low.sample && low.sample->sourceSr == 22050 && low.sample->source->frames() == 1000);
    CHECK(std::fabs(low.sample->source->samples[10] - 0.25f) < 1e-4);
    CHECK(high.lowKey == 60 && high.highKey == 127 && high.root == 72 && high.loopMode == SampleZone::Loop);
    CHECK_NEAR(high.loopStart, 0.1, 1e-9);
    CHECK_NEAR(high.end, 0.9, 1e-9);
    CHECK_NEAR(s.attack, 0.5, 1e-3);
    std::vector<float> note = sampler::renderNote(s, 80, 127, 0.6, SR);
    CHECK(note.size() > (size_t)SR && note[(size_t)SR / 2 * 2] < -0.3f);  // (the high sample, looping)
    // broken files: a message
    CHECK(util::writeFile(TMP + "/broken.sf2", testSoundFont().substr(0, 300)));
    CHECK(!sampler_import::load(TMP + "/broken.sf2", 0).settings);
    CHECK(!sampler_import::load(path, 5).settings);  // (no such preset)
}

// the zone editor: in the sampler's window (keys, the map) and the Pad Kit's (a pad's layers), and in the terminal
static void testWindows() {
    Project project;
    audio::Engine engine{project};
    ui::Window main;
    main.resizeWindow(1000, 700);
    sampler_dialog::Host host;
    host.window = &main;
    host.project = &project;
    host.engine = &engine;
    sampler_dialog::setHost(host);
    TrackPtr t = project.addTrack(Kind::Midi);
    t->name = "Keys";
    util::makeDirs(TMP);
    CHECK(util::writeFile(TMP + "/window.sf2", testSoundFont()));
    t->sampler = sampler_import::load(TMP + "/window.sf2", 0).settings;
    if (!t->sampler) return;
    sampler_dialog::SamplerDialog* d = sampler_dialog::openSampler(t);
    CHECK(d != nullptr);
    if (!d) return;
    ui::App::get().doLayouts();
    zone_editor::ZoneEditor* z = d->zones;
    CHECK(z->list->count() == 2 && !d->root->isEnabled());  // (each zone has its own root)
    z->list->setCurrentRow(1);
    CHECK(z->selected == 1 && z->lowKey->intValue() == 60 && z->root->intValue() == 72);
    z->lowKey->setValue(65);
    CHECK(t->sampler->zones[1].lowKey == 65);
    z->addSamples({steady(0.2f, 1000, "Choir A5.wav")});
    CHECK(t->sampler->zones.size() == 3 && t->sampler->zones[2].root == 81 && z->selected == 2);
    z->spreadKeysButton->click();
    CHECK(t->sampler->zones[2].lowKey > 72 && t->sampler->zones[2].highKey == 127);
    z->removeButton->click();
    CHECK(t->sampler->zones.size() == 2);
    // sound files dropped on zones not on keys yet: each on the keys nearest its root (its file name's note)
    z->apply({});
    CHECK(t->sampler->zones.empty() && t->sampler->sample);
    z->addFiles({writeSteadyWav("Piano C3.wav", 0.1f, 500), writeSteadyWav("Piano C5.wav", 0.1f, 500)});
    CHECK(t->sampler->zones.size() == 3);
    if (t->sampler->zones.size() == 3)
        CHECK(t->sampler->zones[0].sample->name == "Piano C3.wav" && t->sampler->zones[0].highKey == 54 &&
              t->sampler->zones[2].lowKey == 67);
    // the window as a picture
    util::makeDirs(PICTURES);
    d->showWindow();
    ui::App::get().doLayouts();
    d->update();
    ui::App::get().tick();
    savePng(PICTURES + "/sampler_zones.png", d->framebuffer());
    // the terminal: the zones a list, the boxes rows
    tui::Screen screen(132, 60);
    tui::drawWindow(screen, *d, 0, 0, 132, 60);
    std::string all;
    for (int y = 0; y < 60; y++) {
        for (int x = 0; x < 132; x++) {
            char32_t c = screen.at(x, y)->ch;
            all += c < 128 ? (char)c : '?';
        }
        all += '\n';
    }
    if (std::getenv("SHOW_TUI")) std::printf("%s", all.c_str());
    CHECK(all.find("Zones") != std::string::npos && all.find("C-1") != std::string::npos && all.find("Piano C5") != std::string::npos);
    d->close();
    // the Pad Kit: a pad's layers
    TrackPtr drums = project.addTrack(Kind::Midi);
    drums->name = "Drums";
    drums->padKit = std::make_shared<PadKit>();
    drums->padKit = padkit::withPad(*drums->padKit, 0, padkit::newPad(steady(0.3f, 2000, "snare.wav"), 36));
    pad_kit_dialog::PadKitDialog* k = pad_kit_dialog::openPadKit(drums);
    CHECK(k != nullptr);
    if (!k) return;
    ui::App::get().doLayouts();
    k->select(0, false);
    CHECK(k->layers->list->count() == 0);
    k->layers->addSamples({steady(0.6f, 2000, "snare hard.wav")});
    const Pad& pad = drums->padKit->pads[0];
    CHECK(pad.sound.zones.size() == 2 && pad.sound.sample == pad.sound.zones[0].sample);  // (its sample the first layer)
    k->layers->spreadVelocitiesButton->click();
    CHECK(drums->padKit->pads[0].sound.zones[1].lowVelocity == 64);
    k->layers->roundRobinButton->click();
    CHECK(drums->padKit->pads[0].sound.zones[1].sequenceLength == 2);
    k->showWindow();
    ui::App::get().doLayouts();
    k->update();
    ui::App::get().tick();
    savePng(PICTURES + "/pad_kit_layers.png", k->framebuffer());
    k->close();
    ui::App::get().collectGarbage();
}

int main() {
    ui::App::get().initHeadless();
    testZonesByKeyAndVelocity();
    testRoundRobin();
    testHelpers();
    testSaveLoad();
    testSfz();
    testSf2();
    testWindows();
    TEST_MAIN_END();
}
