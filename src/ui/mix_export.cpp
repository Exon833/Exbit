#include "ui/mix_export.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>
#include <stdexcept>
#include <set>
#include <thread>

#include "audio/engine.h"
#include "audio/loudness.h"
#include "audio/mp3_encoder.h"
#include "audio/render.h"
#include "audio/vorbis_encoder.h"
#include "core/json.h"
#include "core/util.h"
#include "model/routing.h"
#include "ui/toolkit/layout.h"
#include "ui/toolkit/style.h"

using namespace ui;

namespace mix_export {

std::string Format::shown() const {
    std::string f = filter;
    size_t cut = f.find(" (*");
    return cut == std::string::npos ? f : f.substr(0, cut);
}

const std::vector<Format>& formats() {
    static const std::vector<Format> f = {
        {"WAV, 24-bit (*.wav)", ".wav", false, SampleFormat::Pcm24, Codec::Wav},
        {"WAV, 16-bit (*.wav)", ".wav", false, SampleFormat::Pcm16, Codec::Wav},
        {"WAV, 32-bit float (*.wav)", ".wav", false, SampleFormat::Float32, Codec::Wav},
        {"FLAC, 24-bit (*.flac)", ".flac", true, SampleFormat::Pcm24, Codec::Flac},
        {"MP3, 320 kbps (*.mp3)", ".mp3", false, SampleFormat::Pcm16, Codec::Mp3},
        {"OGG Vorbis, high quality (*.ogg)", ".ogg", false, SampleFormat::Float32, Codec::Ogg},
    };
    return f;
}

const Format& formatOf(const std::string& filter) {
    for (auto& f : formats())
        if (filter == f.filter) return f;
    return formats()[0];
}

const std::vector<Normalize>& normalizeChoices() {
    static const std::vector<Normalize> n = {
        {"Off: as it is", Normalize::Off, 0},
        {"Peaks to -0.3 dB", Normalize::Peak, 0},
        {"Loudness to -14 LUFS (streaming services)", Normalize::Loudness, -14.0},
        {"Loudness to -16 LUFS (podcasts)", Normalize::Loudness, -16.0},
        {"Loudness to -23 LUFS (broadcast, EBU R128)", Normalize::Loudness, -23.0},
    };
    return n;
}

const Normalize& normalizeOf(const std::string& text) {
    for (auto& n : normalizeChoices())
        if (text == n.text) return n;
    return normalizeChoices()[0];
}

std::string savedFormat() { return settings::get(FORMAT_KEY).toString(formats()[0].filter); }
std::string savedNormalize() { return settings::get(NORMALIZE_KEY).toString(normalizeChoices()[0].text); }
void saveChoices(const std::string& filter, const std::string& normalize) {
    settings::set(FORMAT_KEY, filter);
    settings::set(NORMALIZE_KEY, normalize);
}

std::string suggestedPath(const std::string& projectPath, const std::string& suffix, const std::string& extension) {
    std::string stem = util::stem(projectPath.empty() ? std::string("Untitled") : projectPath);
    std::string name = stem + " (" + suffix + ")" + extension;
    std::string folder = projectPath.empty() ? "" : util::dirName(projectPath);
    return folder.empty() ? name : util::joinPath(folder, name);
}

std::string withExtension(const std::string& path, const Format& f) {
    if (util::endsWith(util::lower(path), f.extension)) return path;
    std::string ext = util::extension(path);
    std::string base = util::baseName(path);
    // (os.path.splitext: a leading dot is not an extension)
    std::string cut = !ext.empty() && base.size() > ext.size() ? path.substr(0, path.size() - ext.size()) : path;
    return cut + f.extension;
}

namespace {
std::string khz(int sr) {  // "44.1", "48" (Python's :g of kHz)
    std::string s = util::fixed(sr / 1000.0, 3);
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}
}  // namespace

bool writeAudio(const std::string& path, const Format& f, const std::vector<float>& stereo, int sr, std::string& error,
                std::string* note, int channels) {
    size_t frames = stereo.size() / std::max(1, channels);
    if (note) note->clear();
    switch (f.kind) {
    case Codec::Flac: return writeFlac(path, stereo.data(), frames, channels, sr, f.sampleFormat, error);
    case Codec::Mp3: {
        // (an MP3 at a rate it can't have is written at the nearest it can: the encoder converts it)
        int rate = mp3EncodedRate(sr);
        if (note && rate != sr) *note = "made " + khz(rate) + " kHz for the MP3 (it can't be " + khz(sr) + " kHz)";
        return encodeMp3(path, stereo.data(), frames, channels, sr, MP3_KBPS, error);
    }
    case Codec::Ogg: return encodeVorbis(path, stereo.data(), frames, channels, sr, VORBIS_QUALITY, error);
    default: return writeWav(path, stereo.data(), frames, channels, sr, f.sampleFormat, error);
    }
}

const std::vector<int>& sampleRates() {
    static const std::vector<int> rates = {0, 44100, 48000, 88200, 96000, 192000};
    return rates;
}

Options savedOptions() {
    Json stored = settings::get(OPTIONS_KEY);
    Options o;
    int rate = stored.integer("rate", 0);
    if (std::find(sampleRates().begin(), sampleRates().end(), rate) != sampleRates().end()) o.sampleRate = rate;
    o.mono = stored.flag("mono", false);  // (anything else than true / false: the default)
    o.dither = stored.flag("dither", false);
    o.selectedOnly = stored.flag("selected", false);
    o.withEffects = stored.flag("effects", false);
    return o;
}

void saveOptions(const Options& o) {
    settings::set(OPTIONS_KEY, Json::object({{"rate", Json(o.sampleRate)}, {"mono", Json(o.mono)}, {"dither", Json(o.dither)},
                                             {"selected", Json(o.selectedOnly)}, {"effects", Json(o.withEffects)}}));
}

std::vector<float> resample(const std::vector<float>& stereo, int from, int to) {
    if (from == to || from <= 0 || to <= 0) return stereo;
    const double PI = 3.14159265358979323846;
    int64_t frames = (int64_t)(stereo.size() / 2), length = (int64_t)std::llround((double)frames * to / from);
    double step = (double)from / to;                         // source frames per output frame
    double cutoff = 0.95 * std::min(1.0, (double)to / from);  // (of the source's Nyquist: under both rates')
    int half = (int)std::ceil(32 / cutoff);                   // taps each side (32 zero crossings of the sinc)
    std::vector<float> out((size_t)length * 2);
    auto work = [&](int64_t first, int64_t last) {
        for (int64_t n = first; n < last; n++) {
            double t = n * step, left = 0, right = 0, weight = 0;
            int64_t centre = (int64_t)std::floor(t);
            for (int64_t k = centre - half + 1; k <= centre + half; k++) {
                double x = t - k;
                double sinc = x == 0 ? 1.0 : std::sin(PI * cutoff * x) / (PI * cutoff * x);
                double blackman = 0.42 + 0.5 * std::cos(PI * x / half) + 0.08 * std::cos(2 * PI * x / half);
                double c = sinc * blackman;
                weight += c;
                if (k < 0 || k >= frames) continue;  // (silence before and after)
                left += stereo[(size_t)k * 2] * c, right += stereo[(size_t)k * 2 + 1] * c;
            }
            // (each output normalized by its kernel's sum: no ripple in the level)
            out[(size_t)n * 2] = (float)(left / weight), out[(size_t)n * 2 + 1] = (float)(right / weight);
        }
    };
    int threads = (int)std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
    std::vector<std::thread> pool;
    for (int i = 0; i < threads; i++) pool.emplace_back(work, length * i / threads, length * (i + 1) / threads);
    for (auto& th : pool) th.join();
    util::debugf("export: resampled %lld frames %d -> %d Hz (%d taps a side, %d threads)\n", (long long)frames, from, to,
                 half, threads);
    return out;
}

void wrapTail(std::vector<float>& stereo, size_t frames) {
    for (size_t i = frames * 2; i < stereo.size(); i++) stereo[i % (frames * 2)] += stereo[i];
    if (stereo.size() > frames * 2) stereo.resize(frames * 2);
}

std::vector<float> toMono(const std::vector<float>& stereo) {
    std::vector<float> mono(stereo.size() / 2);
    for (size_t i = 0; i < mono.size(); i++) mono[i] = (stereo[i * 2] + stereo[i * 2 + 1]) * 0.5f;
    return mono;
}

void dither(std::vector<float>& audio, int bits) {
    double lsb = 1.0 / (double)(1ll << (bits - 1));
    uint32_t state = 0x9E3779B9u;  // (xorshift: the same noise each time, so renders are repeatable)
    auto uniform = [&state] {
        state ^= state << 13, state ^= state >> 17, state ^= state << 5;
        return state / 4294967296.0;
    };
    for (float& v : audio) v = (float)(v + (uniform() - uniform()) * lsb);
}

void finish(std::vector<float>& audio, const Options& options, size_t frames, int& sr) {
    if (options.tail == Tail::Wrap && frames) wrapTail(audio, frames);
    if (options.sampleRate && options.sampleRate != sr) {
        audio = resample(audio, sr, options.sampleRate);
        sr = options.sampleRate;
    }
}

double peakOf(const std::vector<float>& stereo) {
    double peak = 0;
    for (float v : stereo) peak = std::max(peak, (double)std::fabs(v));
    return peak;
}

double shortLoudness(const std::vector<float>& stereo, int sr) {
    auto sos = loudness::kWeighting(sr);
    double sum = 0;
    size_t frames = stereo.size() / 2;
    if (!frames) return -std::numeric_limits<double>::infinity();
    for (int ch = 0; ch < 2; ++ch) {
        double z[2][2] = {{0, 0}, {0, 0}};  // (transposed direct form II, per section)
        for (size_t i = 0; i < frames; ++i) {
            double x = stereo[i * 2 + ch];
            for (int k = 0; k < 2; ++k) {
                const loudness::Biquad& b = sos[k];
                double y = b.b0 * x + z[k][0];
                z[k][0] = b.b1 * x - b.a1 * y + z[k][1];
                z[k][1] = b.b2 * x - b.a2 * y;
                x = y;
            }
            sum += x * x;
        }
    }
    return loudness::toLufs(sum / frames);  // (the channels' powers added, as the meter does)
}

double loudnessOf(const std::vector<float>& stereo, int sr) {
    loudness::LoudnessMeter meter(sr, 2);
    const size_t block = 65536;
    size_t frames = stereo.size() / 2;
    for (size_t i = 0; i < frames; i += block)
        meter.add(stereo.data() + i * 2, (int)std::min(block, frames - i));
    double m, s, integrated;
    meter.read(m, s, integrated);
    if (!std::isfinite(integrated) && frames < (size_t)(0.4 * sr))  // (shorter than one gating block: measured as one)
        integrated = shortLoudness(stereo, sr);
    return integrated;
}

std::string normalize(std::vector<float>& stereo, int sr, const Normalize& how) {
    double peak = peakOf(stereo);
    if (how.how == Normalize::Off || peak <= 0) return "";
    auto apply = [&](double gainDb) {
        double g = std::pow(10.0, gainDb / 20);
        for (float& v : stereo) v = (float)(v * g);
    };
    auto signedDb = [](double db) { return (db >= 0 ? "+" : "") + util::fixed(db, 1); };
    if (how.how == Normalize::Peak) {
        double gainDb = PEAK_DB - 20 * std::log10(peak);
        apply(gainDb);
        return "peaks to -0.3 dB (" + signedDb(gainDb) + " dB)";
    }
    double lufs = loudnessOf(stereo, sr);
    if (!std::isfinite(lufs)) return "too quiet to measure its loudness: left as it is";
    double gainDb = how.lufs - lufs;
    bool held = 20 * std::log10(peak) + gainDb > LOUDNESS_PEAK_DB;
    if (held) gainDb = LOUDNESS_PEAK_DB - 20 * std::log10(peak);  // (never louder than the peaks allow: no clipping)
    std::string text = "loudness " + util::fixed(lufs + gainDb, 1) + " LUFS (" + signedDb(gainDb) + " dB)";
    if (held)
        text += ": held back from " + util::format("%g", how.lufs) + " LUFS to keep the peaks under " +
                util::format("%g", LOUDNESS_PEAK_DB) + " dB";
    apply(gainDb);
    return text;
}

std::string stemName(const std::string& name) {
    // re.sub(r"[^\w\- ]+", "_", name).strip() or "track" (UTF-8 letters count as word characters)
    std::string out;
    bool inRun = false;
    for (unsigned char ch : name) {
        bool word = isalnum(ch) || ch == '_' || ch == '-' || ch == ' ' || ch >= 0x80;
        if (word) {
            out += (char)ch;
            inRun = false;
        } else if (!inRun) {
            out += '_';
            inRun = true;
        }
    }
    out = util::trim(out);
    return out.empty() ? std::string("track") : out;
}

}  // namespace mix_export

using namespace mix_export;

// ---------------------------------------------------------------------------------------------

// the sample rate choices in a box (data: the rate; 0 the project's), `rate` chosen
static ComboBox* rateBox(Widget* parent, int rate) {
    auto* box = parent->add<ComboBox>();
    for (int r : sampleRates()) box->addItem(r ? util::format("%g kHz", r / 1000.0) : std::string("The project's"), r);
    box->setCurrentIndexSilently(std::max(0, box->findData(rate)));
    box->setToolTip("The file's sample rate: the project's, or converted to another (a high-quality sinc filter)");
    return box;
}

// the dither switch, on as `on`
static CheckBox* ditherBox(Widget* parent, bool on) {
    auto* box = parent->add<CheckBox>("Dither 16-bit files (TPDF)");
    box->setCheckedSilently(on);
    box->setToolTip("A little noise (\xc2\xb1" "1 bit) added when writing 16-bit WAV or MP3, so quiet passages fade out "
                    "smoothly instead of turning into distortion. Apply it once, to the final file");
    return box;
}

RenderDialog::RenderDialog(Window* parent, const std::string& chosenFormat, const std::string& chosenNormalize,
                           const mix_export::Options& chosen)
    : Dialog(parent, "Render", 420, 200) {
    setStyleType("RenderDialog");
    FormLayout* f = styleRoom(form(this, 11, 6), computedStyle());
    setMinimumSize(std::max(0, style::px(computedStyle(), "min-width", 420)), 0);
    format = add<ComboBox>();
    for (auto& fm : formats()) format->addItem(fm.shown(), fm.filter);
    format->setCurrentIndexSilently(std::max(0, format->findData(chosenFormat)));
    f->addRow("Format", format);
    normalize = add<ComboBox>();
    for (auto& n : normalizeChoices()) normalize->addItem(n.text, n.text);
    normalize->setCurrentIndexSilently(std::max(0, normalize->findData(chosenNormalize)));
    f->addRow("Normalize", normalize);
    rate = rateBox(this, chosen.sampleRate);
    f->addRow("Sample rate", rate);
    channels = add<ComboBox>();
    channels->addItem("Stereo", 2);
    channels->addItem("Mono (left and right mixed)", 1);
    channels->setCurrentIndexSilently(chosen.mono ? 1 : 0);
    channels->setToolTip("Mono: one channel, the left and right mixed half and half");
    f->addRow("Channels", channels);
    tail = add<ComboBox>();
    tail->addItem("Let it ring out past the end", (int)Tail::RingOut);
    tail->addItem("Cut at the end", (int)Tail::Cut);
    tail->addItem("Wrap into the start (seamless loops)", (int)Tail::Wrap);
    tail->setCurrentIndexSilently(std::max(0, tail->findData((int)chosen.tail)));
    tail->setToolTip("What reverb and delays play past the end: kept, cut off, or added to the start so the file loops "
                     "round without a gap");
    f->addRow("Tail", tail);
    dither = ditherBox(this, chosen.dither);
    f->addRow(dither);
    Label* hint = add<Label>("Normalizing makes the whole render louder or quieter (never over -1 dB for the loudness "
                             "targets). MP3 and OGG are smaller files for sharing; WAV and FLAC keep every detail.");
    hint->setWordWrap(true);
    hint->setProperty("hint", "true");
    f->addRow(hint);
    auto* bb = add<ButtonBox>(ButtonBox::Ok | ButtonBox::Cancel);
    bb->button(ButtonBox::Ok)->setText("Choose the file…");
    bb->accepted.connect([this] { accept(); });
    bb->rejected.connect([this] { reject(); });
    f->addRow(bb);
    adjustSize();
}

mix_export::Options RenderDialog::options() const {
    mix_export::Options o = savedOptions();  // (the stems' own choices kept)
    o.sampleRate = rate->currentDataInt(0);
    o.mono = channels->currentDataInt(2) == 1;
    o.dither = dither->isChecked();
    o.tail = (Tail)tail->currentDataInt((int)Tail::RingOut);
    return o;
}

StemsDialog::StemsDialog(Window* parent, const std::string& chosenFormat, const mix_export::Options& chosen, bool anySelected)
    : Dialog(parent, "Export stems", 440, 220) {
    setStyleType("RenderDialog");  // (styled as the render window: its sibling)
    FormLayout* f = styleRoom(form(this, 11, 6), computedStyle());
    setMinimumSize(std::max(0, style::px(computedStyle(), "min-width", 440)), 0);
    format = add<ComboBox>();
    for (auto& fm : formats()) format->addItem(fm.shown(), fm.filter);
    format->setCurrentIndexSilently(std::max(0, format->findData(chosenFormat)));
    f->addRow("Format", format);
    rate = rateBox(this, chosen.sampleRate);
    f->addRow("Sample rate", rate);
    dither = ditherBox(this, chosen.dither);
    f->addRow(dither);
    selectedOnly = add<CheckBox>("Selected tracks only");
    selectedOnly->setCheckedSilently(chosen.selectedOnly && anySelected);
    selectedOnly->setEnabled(anySelected);
    selectedOnly->setToolTip(anySelected ? "Only the tracks selected in the track panel, each its own stem"
                                         : "Select tracks in the track panel first (click, Ctrl-click) to export only those");
    f->addRow(selectedOnly);
    withEffects = add<CheckBox>("Include the returns' and the master's effects");
    withEffects->setCheckedSilently(chosen.withEffects);
    withEffects->setToolTip("Each stem as it sounds in the mix: through what its sends make the returns play, and the "
                            "master's effects and volume. The returns aren't stems of their own then");
    f->addRow(withEffects);
    Label* hint = add<Label>("Every stem starts at 0 s and is as long as the longest, so they line up when put "
                             "together in another program.");
    hint->setWordWrap(true);
    hint->setProperty("hint", "true");
    f->addRow(hint);
    auto* bb = add<ButtonBox>(ButtonBox::Ok | ButtonBox::Cancel);
    bb->button(ButtonBox::Ok)->setText("Choose the folder…");
    bb->accepted.connect([this] { accept(); });
    bb->rejected.connect([this] { reject(); });
    f->addRow(bb);
    adjustSize();
}

mix_export::Options StemsDialog::options() const {
    mix_export::Options o = savedOptions();  // (the render's own choices kept)
    o.sampleRate = rate->currentDataInt(0);
    o.dither = dither->isChecked();
    o.selectedOnly = selectedOnly->isEnabled() && selectedOnly->isChecked();
    o.withEffects = withEffects->isChecked();
    return o;
}

// ---------------------------------------------------------------------------------------------


MixExporter::MixExporter(MixExportHost h, audio::Engine& engine) : host(std::move(h)), engine_(engine) {}

std::string MixExporter::renderSelection() {
    int64_t start = 0, end = 0;
    if (!host.selection || !host.selection(start, end)) {
        msg::information(host.window, "Render selection",
                         "Select a time range first: drag across the lanes where it should start and end.\n\n"
                         "Or use File → Render project… for the whole arrangement.");
        return "";
    }
    return exportMix(start, end, false, "selection");
}

std::string MixExporter::renderProject() {
    int64_t end = engine_.project.endFrame();
    if (end == 0) {
        msg::information(host.window, "Render project", "There is nothing to render yet: the project has no clips.");
        return "";
    }
    return exportMix(0, end, true, "mix");
}

bool MixExporter::askFile(const std::string& suffix, std::string& path, const Format*& format, const Normalize*& how,
                          Options& options) {
    // the format, normalizing and options first (remembered), then the file
    std::string filter = savedFormat(), normalizing = savedNormalize();
    if (host.askFormat) {
        if (!host.askFormat(filter, normalizing)) return false;
        if (host.askOptions && !host.askOptions(options)) return false;
    } else if (!host.askFile) {
        RenderDialog dialog(host.window, filter, normalizing, options);
        if (dialog.exec() != Dialog::Accepted) return false;
        filter = dialog.format->currentData();
        normalizing = dialog.normalize->currentData();
        options = dialog.options();
    }
    format = &formatOf(filter);
    how = &normalizeOf(normalizing);
    saveChoices(format->filter, how->text);
    saveOptions(options);
    std::string projectPath = host.projectPath ? host.projectPath() : "";
    if (host.askFile) {
        std::string chosen;
        if (!host.askFile(path, chosen)) return false;
        if (!chosen.empty()) format = &formatOf(chosen);  // (older tests choose the format with the file)
    } else {
        path = files::saveFile(host.window, "Render to file", suggestedPath(projectPath, suffix, format->extension),
                               format->filter);
    }
    if (path.empty()) return false;
    path = withExtension(path, *format);
    return true;
}

std::string MixExporter::exportMix(int64_t start, int64_t end, bool tail, const std::string& suffix) {
    std::string path;
    const Format* format = nullptr;
    const Normalize* how = nullptr;
    lastNote.clear();
    Options options = savedOptions();
    options.tail = tail ? Tail::RingOut : Tail::Cut;  // (each command's own way, unless chosen otherwise)
    if (!askFile(suffix, path, format, how, options)) return "";
    util::debugf("render: %s, rate %d, mono %d, dither %d, tail %d\n", format->filter, options.sampleRate,
                 (int)options.mono, (int)options.dither, (int)options.tail);
    if (host.stop) host.stop();
    ProgressDialog dialog(host.window, "Rendering", "Rendering the mix…", true);
    dialog.setRange(0, 100);
    double shownFrom = App::get().now() + 0.3;  // (QProgressDialog's minimum duration: 300 ms)
    auto progress = [&](double done) {
        if (dialog.isWindowShown() || App::get().now() >= shownFrom) dialog.setValue((int)(done * 100));
        else App::get().processEvents();
        return !dialog.wasCanceled();
    };
    int sr = engine_.sr, channels = 2;
    std::optional<std::vector<float>> audio;
    std::string error, note;
    try {
        {
            audio::Engine::PluginsPaused paused(engine_);  // this thread calls the plugins now
            audio = render::renderMix(engine_.project, start, end, sr, host.masterDb ? host.masterDb() : 0.0,
                                      options.tail != Tail::Cut, progress);
        }
        if (audio) {
            finish(*audio, options, (size_t)(end - start), sr);
            note = normalize(*audio, sr, *how);
            if (options.mono) *audio = toMono(*audio), channels = 1;
            if (options.dither && format->sampleFormat == SampleFormat::Pcm16) dither(*audio, 16);
            std::string converted;
            if (!writeAudio(path, *format, *audio, sr, error, &converted, channels)) throw std::runtime_error(error);
            if (!converted.empty()) note += (note.empty() ? "" : "; ") + converted;
        }
    } catch (const std::exception& e) {
        if (dialog.isWindowShown()) dialog.hideWindow();
        msg::warning(host.window, "Cannot render", path + "\n\n" + e.what());
        return "";
    }
    if (dialog.isWindowShown()) dialog.hideWindow();
    if (!audio) return "";  // cancelled
    lastNote = note;
    if (host.showMessage)
        host.showMessage("Rendered " + util::fixed((double)(audio->size() / 2) / sr, 1) + " s to " + path +
                             (note.empty() ? "" : "; " + note),
                         10000);
    return path;
}

namespace {
// (Include the returns' and master's effects) the project heard as if only `stem` played: every other track muted
// (the returns, the group buses and the tracks playing into the stem heard), no solos; as it was again afterwards
struct OnlyHeard {
    std::vector<std::pair<Track*, std::pair<bool, bool>>> tracks;  // (muted, soloed) as they were
    std::vector<std::pair<Group*, std::pair<bool, bool>>> groups;
    OnlyHeard(Project& project, const Track& stem) {
        for (auto& t : project.allTracks()) {
            tracks.push_back({t.get(), {t->muted, t->soloed}});
            bool feeds = false;  // (it is the stem, or plays into it)
            const Track* to = t.get();
            for (int steps = 0; to && steps < 4096 && !feeds; to = routing::target(*to), steps++) feeds = to == &stem;
            t->muted = !(feeds || t->busOf || t->kind == Kind::Return);
            t->soloed = false;
        }
        for (auto& g : project.groups()) {
            groups.push_back({g.get(), {g->muted, g->soloed}});
            g->muted = g->soloed = false;
        }
    }
    ~OnlyHeard() {
        for (auto& [t, was] : tracks) t->muted = was.first, t->soloed = was.second;
        for (auto& [g, was] : groups) g->muted = was.first, g->soloed = was.second;
    }
};
}  // namespace

std::vector<std::string> MixExporter::exportStems() {
    Project& project = engine_.project;
    int64_t end = project.endFrame();
    if (end == 0) {
        msg::information(host.window, "Export stems", "There is nothing to export yet: the project has no clips.");
        return {};
    }
    // the format and options (remembered)
    Options options = savedOptions();
    options.tail = Tail::RingOut;
    std::string filter = settings::get(STEMS_FORMAT_KEY).toString(formats()[0].filter);
    std::vector<TrackPtr> selected = host.selectedTracks ? host.selectedTracks() : std::vector<TrackPtr>();
    if (host.askOptions) {
        if (!host.askOptions(options)) return {};
    } else if (!host.askFolder) {
        StemsDialog d(host.window, filter, options, !selected.empty());
        if (d.exec() != Dialog::Accepted) return {};
        filter = d.format->currentData();
        options = d.options();
    }
    const Format& format = formatOf(filter);
    settings::set(STEMS_FORMAT_KEY, format.filter);
    saveOptions(options);
    // the stems add up to the mix: what reaches the master, each on its own; a group's bus that does something (not
    // plain: model/routing.h) is a stem with its tracks in it, where its first track is; a track played into another
    // is in that one's. With the returns' effects in them, the returns aren't stems of their own. Selected tracks
    // only: each of them, its own sound.
    auto reachesMaster = [](const Track& t) {
        const Track* to = routing::target(t);
        for (int steps = 0; to && steps < 4096; to = routing::target(*to), steps++)
            if (!(to->busOf && routing::isPlain(*to))) return false;
        return true;
    };
    std::vector<TrackPtr> tracks;
    std::set<const Group*> buses;
    for (auto& t : project.tracks) {
        if (options.selectedOnly && !selected.empty()) {
            if (!t->needsInstrument && std::find(selected.begin(), selected.end(), t) != selected.end()) tracks.push_back(t);
            continue;
        }
        auto groups = routing::groupsOf(*t);
        for (auto g = groups.rbegin(); g != groups.rend(); ++g)  // (outer first)
            if (routing::busOn(**g) && !routing::isPlain(*(*g)->bus) && reachesMaster(*(*g)->bus) && buses.insert(*g).second)
                tracks.push_back((*g)->bus);
        if (!t->needsInstrument && reachesMaster(*t) && !(options.withEffects && t->kind == Kind::Return)) tracks.push_back(t);
    }
    util::debugf("export stems: %zu stem(s), %zu of them group buses; %s, rate %d, dither %d, selected only %d, with "
                 "effects %d\n", tracks.size(), buses.size(), format.filter, options.sampleRate, (int)options.dither,
                 (int)options.selectedOnly, (int)options.withEffects);
    if (tracks.empty()) {
        msg::information(host.window, "Export stems", "There is nothing to export: no tracks to make stems of.");
        return {};
    }
    std::string projectPath = host.projectPath ? host.projectPath() : "";
    std::string folder = host.askFolder ? host.askFolder()
                                        : files::folder(host.window, "Folder for the stems", util::dirName(projectPath));
    if (folder.empty()) return {};
    if (host.stop) host.stop();
    ProgressDialog dialog(host.window, "Export stems", "Rendering the stems…", true);
    dialog.setRange(0, 100 * (int)tracks.size());
    double shownFrom = App::get().now() + 0.3;
    int sr = engine_.sr;
    std::vector<std::pair<TrackPtr, std::vector<float>>> rendered;
    try {
        for (size_t i = 0; i < tracks.size(); ++i) {
            auto progress = [&, i](double done) {
                if (dialog.isWindowShown() || App::get().now() >= shownFrom) dialog.setValue((int)((i + done) * 100));
                else App::get().processEvents();
                return !dialog.wasCanceled();
            };
            std::optional<std::vector<float>> audio;
            {
                audio::Engine::PluginsPaused paused(engine_);
                if (options.withEffects) {  // the mix with only this stem heard: through the returns and the master
                    OnlyHeard alone(project, *tracks[i]);
                    audio = render::renderMix(project, 0, end, sr, host.masterDb ? host.masterDb() : 0.0, true, progress);
                } else {  // one track's own sound (a stem): no master effects or volume
                    audio = render::renderMix(project, 0, end, sr, 0.0, true, progress, tracks[i].get());
                }
            }
            if (!audio) {
                if (dialog.isWindowShown()) dialog.hideWindow();
                return {};
            }
            rendered.emplace_back(tracks[i], std::move(*audio));
        }
    } catch (const std::exception& e) {
        if (dialog.isWindowShown()) dialog.hideWindow();
        msg::warning(host.window, "Cannot export stems", e.what());
        return {};
    }
    int rate = sr;
    for (auto& r : rendered) {
        rate = sr;
        finish(r.second, options, 0, rate);  // (at the rate chosen)
    }
    size_t length = 0;  // (all as long as the longest tail: they line up)
    for (auto& r : rendered) length = std::max(length, r.second.size() / 2);
    std::vector<std::string> paths;
    for (size_t i = 0; i < rendered.size(); ++i) {
        std::string name = stemName(rendered[i].first->name);
        std::string number = util::format("%02d", (int)i + 1);
        std::string path = util::joinPath(folder, number + " " + name + format.extension);
        for (int n = 2; util::fileExists(path); ++n)
            path = util::joinPath(folder, number + " " + name + " (" + std::to_string(n) + ")" + format.extension);
        std::vector<float>& audio = rendered[i].second;
        audio.resize(length * 2, 0.0f);
        if (options.dither && format.sampleFormat == SampleFormat::Pcm16) dither(audio, 16);
        std::string error;
        if (!writeAudio(path, format, audio, rate, error)) {
            if (dialog.isWindowShown()) dialog.hideWindow();
            msg::warning(host.window, "Cannot export stems", path + "\n\n" + error);
            return paths;
        }
        paths.push_back(path);
    }
    if (dialog.isWindowShown()) dialog.hideWindow();
    if (host.showMessage)
        host.showMessage("Exported " + std::to_string(paths.size()) + " stems (" + util::fixed((double)length / rate, 1) +
                             " s each) to " + folder,
                         8000);
    return paths;
}
