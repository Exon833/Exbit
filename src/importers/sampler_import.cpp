// SFZ and SoundFont 2 instruments into the multisample sampler (sampler_import.h).
#include "importers/sampler_import.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>

#include "audio/padkit.h"
#include "audio/sampler.h"
#include "core/util.h"

namespace sampler_import {

namespace {

// "x" used n times: what the list of skipped things says
std::string notUsed(const std::string& what, int times) {
    return what + " not used (" + (times == 1 ? std::string("once") : std::to_string(times) + " times") + ")";
}

// The finished settings: the zones, and the sampler's own mode when every zone has the same (live notes then play
// as the zones do); an error when there are none
Loaded finish(SamplerSettings s, std::vector<SampleZone> zones, std::vector<std::string> skipped, const std::string& path) {
    Loaded out;
    out.skipped = std::move(skipped);
    if (zones.empty()) {
        out.error = "No sound of " + util::baseName(path) + " could be played.";
        return out;
    }
    int mode = zones[0].loopMode;
    bool same = std::all_of(zones.begin(), zones.end(), [&](const SampleZone& z) { return z.loopMode == mode; });
    if (same && mode != SampleZone::AsSampler) {
        s.oneShot = mode == SampleZone::OneShot;
        s.loop = mode == SampleZone::Loop;
    }
    sampler::setZones(s, std::move(zones));
    out.settings = std::make_shared<SamplerSettings>(std::move(s));
    util::debugf("sampler import: %s: %zu zones, %zu things skipped", path.c_str(), out.settings->zones.size(), out.skipped.size());
    return out;
}

// ============================================ SFZ ============================================

// a key: a number or a note name ("c4" = 60, "f#3", "eb-1"); -1 if neither
int sfzKey(const std::string& text) {
    std::string t = util::lower(util::trim(text));
    if (t.empty()) return -1;
    if (std::isdigit((unsigned char)t[0]) || t[0] == '-') return std::atoi(t.c_str());
    static const int index[7] = {9, 11, 0, 2, 4, 5, 7};  // a b c d e f g
    if (t[0] < 'a' || t[0] > 'g') return -1;
    size_t i = 1;
    int accidental = 0;
    if (i < t.size() && (t[i] == '#' || t[i] == 'b')) accidental = t[i] == '#' ? 1 : -1, i++;
    if (i >= t.size()) return -1;
    return index[t[0] - 'a'] + accidental + (std::atoi(t.c_str() + i) + 1) * 12;
}

// the text with comments removed, #define'd names put in and #include'd files read in (depth: how deep in includes)
std::string sfzText(const std::string& path, std::map<std::string, std::string>& defines, std::vector<std::string>& skipped,
                    int depth = 0) {
    std::string raw, out;
    if (!util::readFile(path, raw)) {
        skipped.push_back("#include \xe2\x80\x9c" + util::baseName(path) + "\xe2\x80\x9d: couldn't be read");
        return "";
    }
    for (size_t i = 0; i < raw.size(); i++) {  // (comments)
        if (raw.compare(i, 2, "//") == 0) {
            while (i < raw.size() && raw[i] != '\n') i++;
        } else if (raw.compare(i, 2, "/*") == 0) {
            size_t close = raw.find("*/", i + 2);
            i = close == std::string::npos ? raw.size() : close + 1;
            continue;
        }
        if (i < raw.size()) out += raw[i] == '\r' ? '\n' : raw[i];
    }
    std::string done;
    for (const std::string& line : util::split(out, '\n')) {
        std::string t = util::trim(line);
        if (util::startsWith(t, "#define")) {
            std::vector<std::string> words = util::splitWords(t);
            if (words.size() >= 3) defines[words[1]] = words[2];
            continue;
        }
        std::string expanded = line;
        for (auto& [name, value] : defines) expanded = util::replaceAll(expanded, name, value);
        t = util::trim(expanded);
        if (util::startsWith(t, "#include")) {
            size_t a = t.find('"'), b = t.rfind('"');
            if (a != std::string::npos && b > a && depth < 8)
                done += sfzText(util::joinPath(util::dirName(path), util::replaceAll(t.substr(a + 1, b - a - 1), "\\", "/")),
                                defines, skipped, depth + 1) + "\n";
            continue;
        }
        done += expanded + "\n";
    }
    return done;
}

// a sample file named in an SFZ: as written, else the same name in another case (libraries made on Windows)
std::string findSample(const std::string& path) {
    if (util::fileExists(path)) return path;
    std::string folder = util::dirName(path), name = util::lower(util::baseName(path));
    bool look = !folder.empty() && folder != path && !util::isDir(folder);
    std::string found = look ? findSample(folder) : "";  // (a folder in another case)
    std::string in = found.empty() ? folder : found;
    for (const util::DirEntry& e : util::listDir(in))
        if (util::lower(e.name) == name) return util::joinPath(in, e.name);
    return path;
}

using Opcodes = std::map<std::string, std::string>;

Loaded loadSfz(const std::string& path) {
    std::vector<std::string> skipped;
    if (!util::fileExists(path)) return {nullptr, {}, "Couldn't read " + util::baseName(path) + "."};
    std::map<std::string, std::string> defines;
    std::string text = sfzText(path, defines, skipped);
    // the headers' opcodes, read in order; a region is made from every level above it when the next header starts
    Opcodes control, global, master, group, region;
    bool inRegion = false;
    int regions = 0;
    std::vector<SampleZone> zones;
    SamplerSettings s;
    s.velocity = 1;  // (amp_veltrack 100 %, SFZ's own)
    bool envelopeRead = false;
    std::map<std::string, ClipPtr> loaded;  // file -> its clip (a file used twice: loaded once)
    std::map<std::string, int> unused;
    static const char* const READ[] = {"sample", "key", "lokey", "hikey", "pitch_keycenter", "lovel", "hivel", "tune",
                                       "transpose", "volume", "offset", "end", "loop_mode", "loopmode", "loop_start",
                                       "loopstart", "loop_end", "loopend", "seq_length", "seq_position", "trigger",
                                       "ampeg_attack", "ampeg_decay", "ampeg_sustain", "ampeg_release", "amp_veltrack",
                                       "default_path", "lorand", "hirand"};
    auto finishRegion = [&] {
        if (!inRegion) return;
        inRegion = false;
        regions++;
        Opcodes o = global;
        for (const Opcodes* level : {&master, &group, &region})
            for (auto& [k, v] : *level) o[k] = v;
        auto num = [&](const std::string& k, double def) { return o.count(k) ? std::atof(o[k].c_str()) : def; };
        auto either = [&](const char* a, const char* b) { return o.count(a) ? o[a] : o.count(b) ? o[b] : std::string(); };
        std::string where = "region " + std::to_string(regions);
        std::string name = util::replaceAll(o["sample"], "\\", "/");
        if (name.empty()) return skipped.push_back(where + ": no sample");
        if (name[0] == '*') return skipped.push_back(where + ": \xe2\x80\x9c" + name + "\xe2\x80\x9d is a generated sound, not a sample");
        if (o.count("trigger") && o["trigger"] != "attack")
            return skipped.push_back(where + ": played on trigger=" + o["trigger"] + " (only attack is)");
        std::string file = findSample(util::joinPath(util::dirName(path), util::replaceAll(control["default_path"], "\\", "/") + name));
        ClipPtr& clip = loaded[file];
        if (!clip) {
            std::string error;
            clip = padkit::loadSample(file, error);
            if (!clip) return skipped.push_back(where + ": sample \xe2\x80\x9c" + name + "\xe2\x80\x9d: " + error);
        }
        SampleZone z;
        z.sample = clip;
        if (o.count("key")) z.lowKey = z.highKey = z.root = sfzKey(o["key"]);
        if (o.count("lokey")) z.lowKey = sfzKey(o["lokey"]);
        if (o.count("hikey")) z.highKey = sfzKey(o["hikey"]);
        if (o.count("pitch_keycenter")) z.root = sfzKey(o["pitch_keycenter"]);
        z.lowKey = std::clamp(z.lowKey, 0, 127), z.highKey = std::clamp(z.highKey, 0, 127), z.root = std::clamp(z.root, 0, 127);
        z.lowVelocity = std::clamp((int)num("lovel", 0), 0, 127), z.highVelocity = std::clamp((int)num("hivel", 127), 0, 127);
        z.tune = num("transpose", 0) + num("tune", 0) / 100;
        z.gainDb = num("volume", 0);
        double frames = (double)std::max<int64_t>(1, clip->source ? clip->source->frames() : 1);
        z.start = std::clamp(num("offset", 0) / frames, 0.0, 1.0);
        z.end = o.count("end") ? std::clamp((num("end", 0) + 1) / frames, z.start, 1.0) : 1.0;
        std::string mode = either("loop_mode", "loopmode");
        z.loopMode = mode == "one_shot"                                          ? SampleZone::OneShot
                     : mode == "loop_continuous" || mode == "loop_sustain"     ? SampleZone::Loop
                     : mode == "no_loop"                                       ? SampleZone::NoLoop
                                                                               : SampleZone::AsSampler;
        std::string loopStart = either("loop_start", "loopstart"), loopEnd = either("loop_end", "loopend");
        if (!loopStart.empty()) z.loopStart = std::clamp(std::atof(loopStart.c_str()) / frames, 0.0, 1.0);
        if (!loopEnd.empty() && z.loopMode == SampleZone::Loop)
            z.end = std::clamp((std::atof(loopEnd.c_str()) + 1) / frames, z.start, z.end);
        z.sequenceLength = std::clamp((int)num("seq_length", 1), 1, 100);
        z.sequencePosition = std::clamp((int)num("seq_position", 1), 1, 100);
        if (!envelopeRead) {  // (the instrument's envelope: its first region's)
            envelopeRead = true;
            s.attack = num("ampeg_attack", s.attack), s.decay = num("ampeg_decay", s.decay);
            s.sustain = std::clamp(num("ampeg_sustain", s.sustain * 100) / 100, 0.0, 1.0);
            s.release = num("ampeg_release", s.release);
            s.velocity = std::clamp(std::fabs(num("amp_veltrack", 100)) / 100, 0.0, 1.0);
        }
        zones.push_back(z);
    };
    Opcodes* level = &global;
    for (const std::string& line : util::split(text, '\n')) {
        size_t i = 0, n = line.size();
        auto isName = [](char c) { return std::isalnum((unsigned char)c) || c == '_'; };
        // does an opcode (name=) or a header start at j?
        auto startsToken = [&](size_t j) {
            if (j < n && line[j] == '<') return true;
            size_t k = j;
            while (k < n && isName(line[k])) k++;
            return k > j && k < n && line[k] == '=';
        };
        while (i < n) {
            if (std::isspace((unsigned char)line[i])) {
                i++;
                continue;
            }
            if (line[i] == '<') {
                size_t close = line.find('>', i);
                std::string header = line.substr(i + 1, close == std::string::npos ? std::string::npos : close - i - 1);
                i = close == std::string::npos ? n : close + 1;
                finishRegion();
                if (header == "region") inRegion = true, region.clear(), level = &region;
                else if (header == "group") group.clear(), level = &group;
                else if (header == "master") master.clear(), group.clear(), level = &master;
                else if (header == "global") global.clear(), master.clear(), group.clear(), level = &global;
                else if (header == "control") level = &control;
                else level = nullptr, unused["header <" + header + ">"]++;  // (<curve>, <effect>, <midi>: their opcodes too)
                continue;
            }
            size_t eq = line.find('=', i);
            if (eq == std::string::npos) break;
            std::string key = util::trim(line.substr(i, eq - i));
            size_t end = eq + 1;  // (a value runs to the next opcode or header: file names may hold spaces)
            while (end < n && !(std::isspace((unsigned char)line[end - 1]) && startsToken(end))) end++;
            if (level) (*level)[key] = util::trim(line.substr(eq + 1, end - eq - 1));
            if (level && std::find_if(std::begin(READ), std::end(READ), [&](const char* r) { return key == r; }) == std::end(READ))
                unused["opcode \xe2\x80\x9c" + key + "\xe2\x80\x9d"]++;  // (each time it is written)
            i = end;
        }
    }
    finishRegion();
    for (auto& [what, times] : unused) skipped.push_back(notUsed(what, times));
    return finish(s, std::move(zones), std::move(skipped), path);
}

// ============================================ SF2 ============================================

// the file's bytes, read with bounds checks (out of bounds: 0)
struct Bytes {
    const std::string& d;
    uint32_t u8(size_t at) const { return at < d.size() ? (uint8_t)d[at] : 0; }
    uint32_t u16(size_t at) const { return u8(at) | u8(at + 1) << 8; }
    int s16(size_t at) const { return (int16_t)u16(at); }
    uint32_t u32(size_t at) const { return u16(at) | u16(at + 2) << 16; }
    std::string name(size_t at) const {
        std::string n = at + 20 <= d.size() ? d.substr(at, 20) : std::string();
        return util::trim(n.substr(0, n.find('\0')));
    }
};

// a SoundFont's parts: its sample data and pdta's sub-chunks (offset, size) by id
struct SoundFont {
    std::string bytes;
    size_t smpl = 0, smplSize = 0;
    std::map<std::string, std::pair<size_t, size_t>> pdta;
    // the records of a pdta sub-chunk `id` of `size` bytes each: how many (0 if it is missing)
    size_t count(const std::string& id, size_t size) const {
        auto it = pdta.find(id);
        return it == pdta.end() ? 0 : it->second.second / size;
    }
    size_t at(const std::string& id, size_t size, size_t i) const { return pdta.at(id).first + i * size; }
};

// the file read and its chunks found; false and `error` if it isn't a SoundFont this can read
bool readSoundFont(const std::string& path, SoundFont& sf, std::string& error) {
    if (!util::readFile(path, sf.bytes)) return error = "Couldn't read " + util::baseName(path) + ".", false;
    Bytes b{sf.bytes};
    if (sf.bytes.size() < 12 || sf.bytes.compare(0, 4, "RIFF") || sf.bytes.compare(8, 4, "sfbk"))
        return error = util::baseName(path) + " isn't a SoundFont 2 file.", false;
    size_t end = std::min<size_t>(sf.bytes.size(), 8 + (size_t)b.u32(4));
    for (size_t at = 12; at + 12 <= end;) {  // (the LIST chunks: INFO, sdta, pdta)
        size_t size = b.u32(at + 4), inside = std::min(end, at + 8 + size);
        if (!sf.bytes.compare(at, 4, "LIST"))
            for (size_t sub = at + 12; sub + 8 <= inside;) {
                std::string id = sf.bytes.substr(sub, 4), list = sf.bytes.substr(at + 8, 4);
                size_t length = std::min<size_t>(b.u32(sub + 4), inside - sub - 8);
                if (list == "sdta" && id == "smpl") sf.smpl = sub + 8, sf.smplSize = length / 2;
                if (list == "pdta") sf.pdta[id] = {sub + 8, length};
                sub += 8 + length + (length & 1);
            }
        at += 8 + size + (size & 1);
    }
    for (const char* id : {"phdr", "pbag", "pgen", "inst", "ibag", "igen", "shdr"})
        if (!sf.pdta.count(id)) return error = util::baseName(path) + " is damaged (no " + id + " chunk).", false;
    if (sf.count("phdr", 38) < 2) return error = util::baseName(path) + " has no presets.", false;
    return true;
}

using Generators = std::map<int, int>;  // operator -> amount (16 bits: ranges as lo | hi << 8)

// the zones (bags) of a preset or instrument: each one's generators (bag: pbag/ibag, gen: pgen/igen); records
// `first` … `last` - 1 of its bag list
std::vector<Generators> zonesOf(const SoundFont& sf, const char* bag, const char* gen, size_t first, size_t last) {
    Bytes b{sf.bytes};
    std::vector<Generators> out;
    size_t bags = sf.count(bag, 4), gens = sf.count(gen, 4);
    for (size_t z = first; z < last && z + 1 < bags; z++) {
        Generators g;
        size_t from = b.u16(sf.at(bag, 4, z)), to = std::min<size_t>(b.u16(sf.at(bag, 4, z + 1)), gens);
        for (size_t i = from; i < to; i++) g[(int)b.u16(sf.at(gen, 4, i))] = b.s16(sf.at(gen, 4, i) + 2);
        out.push_back(g);
    }
    return out;
}

// the generators SF2 import reads (sampler_import.h); the others are listed as not used
bool readGenerator(int g) {
    static const int READ[] = {0, 1, 2, 3, 4, 12, 34, 36, 37, 38, 41, 43, 44, 45, 48, 50, 51, 52, 53, 54, 58};
    return std::find(std::begin(READ), std::end(READ), g) != std::end(READ);
}

Loaded loadSf2(const std::string& path, int preset) {
    SoundFont sf;
    std::string error;
    if (!readSoundFont(path, sf, error)) return {nullptr, {}, error};
    Bytes b{sf.bytes};
    size_t presets = sf.count("phdr", 38) - 1;
    if (preset < 0 || (size_t)preset >= presets) return {nullptr, {}, util::baseName(path) + " has no preset " + std::to_string(preset + 1) + "."};
    std::vector<std::string> skipped;
    std::map<std::string, int> unused;
    size_t pAt = sf.at("phdr", 38, (size_t)preset);
    std::vector<Generators> pzones = zonesOf(sf, "pbag", "pgen", b.u16(pAt + 24), b.u16(pAt + 38 + 24));
    Generators pglobal;
    if (!pzones.empty() && !pzones.front().count(41)) pglobal = pzones.front(), pzones.erase(pzones.begin());
    size_t instruments = sf.count("inst", 22), samples = sf.count("shdr", 46);
    std::map<int, ClipPtr> clips;  // sample index -> its clip
    std::vector<SampleZone> zones;
    SamplerSettings s;
    s.velocity = 1;
    bool envelopeRead = false;
    auto range = [](const Generators& g, int op, int& low, int& high) {  // (narrowed by g's range, if it has one)
        auto it = g.find(op);
        if (it != g.end()) low = std::max(low, it->second & 0xff), high = std::min(high, (it->second >> 8) & 0xff);
    };
    auto value = [](const Generators& g, int op, int def = 0) { auto it = g.find(op); return it == g.end() ? def : it->second; };
    for (Generators pz : pzones) {
        for (auto& [op, v] : pglobal) pz.emplace(op, v);
        int inst = value(pz, 41, -1);
        if (inst < 0 || (size_t)inst + 1 >= instruments) continue;
        size_t iAt = sf.at("inst", 22, (size_t)inst);
        std::vector<Generators> izones = zonesOf(sf, "ibag", "igen", b.u16(iAt + 20), b.u16(iAt + 22 + 20));
        Generators iglobal;
        if (!izones.empty() && !izones.front().count(53)) iglobal = izones.front(), izones.erase(izones.begin());
        std::vector<int> used;  // (the instrument's samples: a right sample paired with one of its left ones is played by it)
        for (const Generators& g : izones) used.push_back(value(g, 53, -1));
        for (Generators g : izones) {
            for (auto& [op, v] : iglobal) g.emplace(op, v);
            for (auto& [op, v] : g)
                if (!readGenerator(op)) unused["generator " + std::to_string(op)]++;
            int sid = value(g, 53, -1);
            if (sid < 0 || (size_t)sid + 1 >= samples) continue;
            size_t at = sf.at("shdr", 46, (size_t)sid);
            uint32_t start = b.u32(at + 20), end = b.u32(at + 24), loopStart = b.u32(at + 28), loopEnd = b.u32(at + 32);
            uint32_t rate = b.u32(at + 36), pitch = b.u8(at + 40), type = b.u16(at + 44), link = b.u16(at + 42);
            int correction = (int8_t)b.u8(at + 41);
            std::string name = b.name(at);
            if (type & 0x8000) {
                skipped.push_back("sample \xe2\x80\x9c" + name + "\xe2\x80\x9d: in a sound card's ROM");
                continue;
            }
            if (type == 2 && std::find(used.begin(), used.end(), (int)link) != used.end()) continue;  // (its left plays it)
            if (end <= start || end > sf.smplSize || rate == 0) {
                skipped.push_back("sample \xe2\x80\x9c" + name + "\xe2\x80\x9d: outside the file's sample data");
                continue;
            }
            int64_t frames = end - start;
            ClipPtr& clip = clips[sid];
            if (!clip) {  // (16-bit, mono on both sides; a left sample with its right one: stereo)
                uint32_t right = start;
                if (type == 4 && link + 1 < samples) {
                    size_t r = sf.at("shdr", 46, link);
                    if (b.u32(r + 20) + frames <= sf.smplSize) right = b.u32(r + 20);
                }
                auto data = std::make_shared<AudioBuffer>();
                data->samples.resize((size_t)frames * 2);
                for (int64_t k = 0; k < frames; k++) {
                    data->samples[(size_t)k * 2] = b.s16(sf.smpl + (start + k) * 2) / 32768.0f;
                    data->samples[(size_t)k * 2 + 1] = b.s16(sf.smpl + (right + k) * 2) / 32768.0f;
                }
                clip = std::make_shared<Clip>();
                clip->kind = Kind::Audio;
                clip->name = name + ".wav";
                clip->source = data;
                clip->sourceSr = (int)rate;
            }
            SampleZone z;
            z.sample = clip;
            range(pz, 43, z.lowKey, z.highKey), range(g, 43, z.lowKey, z.highKey);
            range(pz, 44, z.lowVelocity, z.highVelocity), range(g, 44, z.lowVelocity, z.highVelocity);
            if (z.lowKey > z.highKey || z.lowVelocity > z.highVelocity) continue;  // (the preset leaves none of it)
            int root = value(g, 58, -1);
            z.root = root >= 0 && root <= 127 ? root : pitch <= 127 ? (int)pitch : 60;
            z.tune = value(g, 51) + value(pz, 51) + (value(g, 52) + value(pz, 52) + correction) / 100.0;
            z.gainDb = -(value(g, 48) + value(pz, 48)) / 10.0;
            double length = (double)frames;
            auto offset = [&](int fine, int coarse) { return value(g, fine) + 32768.0 * value(g, coarse); };
            z.start = std::clamp(offset(0, 4) / length, 0.0, 1.0);
            z.end = std::clamp((length + offset(1, 12)) / length, z.start, 1.0);
            int modes = value(g, 54) & 3;
            z.loopMode = modes == 1 || modes == 3 ? SampleZone::Loop : SampleZone::NoLoop;
            if (z.loopMode == SampleZone::Loop) {
                z.loopStart = std::clamp(((double)loopStart - start + offset(2, 45)) / length, 0.0, 1.0);
                z.end = std::clamp(((double)loopEnd - start + offset(3, 50)) / length, z.start, z.end);
            }
            if (!envelopeRead) {  // (the instrument's envelope: its first zone's; timecents and centibels)
                envelopeRead = true;
                auto seconds = [&](int op, double def) { return g.count(op) ? std::pow(2.0, value(g, op) / 1200.0) : def; };
                s.attack = seconds(34, s.attack), s.decay = seconds(36, s.decay), s.release = seconds(38, s.release);
                if (g.count(37)) s.sustain = std::clamp(std::pow(10.0, -value(g, 37) / 200.0), 0.0, 1.0);
            }
            zones.push_back(z);
        }
    }
    if (sf.count("pmod", 10) > 1 || sf.count("imod", 10) > 1) skipped.push_back("modulators not used");
    for (auto& [what, times] : unused) skipped.push_back(notUsed(what, times));
    return finish(s, std::move(zones), std::move(skipped), path);
}

}  // namespace

bool isInstrumentFile(const std::string& path) {
    std::string e = util::extension(path);
    return e == ".sfz" || e == ".sf2";
}

Loaded load(const std::string& path, int preset) {
    std::string e = util::extension(path);
    if (e == ".sfz") return loadSfz(path);
    if (e == ".sf2") return loadSf2(path, preset);
    return {nullptr, {}, util::baseName(path) + " isn't an SFZ or SF2 instrument."};
}

std::vector<std::string> sf2Presets(const std::string& path, std::string& error) {
    SoundFont sf;
    std::vector<std::string> out;
    if (!readSoundFont(path, sf, error)) return out;
    Bytes b{sf.bytes};
    for (size_t i = 0; i + 1 < sf.count("phdr", 38); i++) {
        size_t at = sf.at("phdr", 38, i);
        out.push_back(util::format("%03u:%03u ", b.u16(at + 22), b.u16(at + 20)) + b.name(at));
    }
    return out;
}

}  // namespace sampler_import
