// The built-in synth's window (synth_dialog.h).
#include "ui/synth_dialog.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "audio/automation_write.h"
#include "audio/live.h"
#include "audio/synth/custom_wavetable.h"
#include "audio/synth/lfo.h"
#include "audio/synth/modulator_shapes.h"
#include "audio/synth/oscillator_cycle.h"
#include "ui/line_shape_canvas.h"
#include "audio/synth/sample_oscillator.h"
#include "audio/synth/synth_lanes.h"
#include "audio/synth/tuning.h"
#include "core/util.h"
#include "ui/colors.h"
#include "ui/midi_input.h"
#include "ui/midi_learn.h"
#include "ui/sampler_dialog.h"
#include "ui/scope_view.h"
#include "ui/theme.h"
#include "ui/toolkit/layout.h"
#include "ui/toolkit/menu.h"
#include "ui/toolkit/style.h"

using namespace subsynth;

namespace synth_dialog {

namespace {
std::map<const Track*, SynthDialog*> gWindows;  // one per track

constexpr int PAD = 8, GAP = 8, CELL_W = 64, CELL_H = 72, TITLE_H = 18, HANDLE = 14;
constexpr int WAVE_H = 40;                      // an Osc section's cycle, between its title and its knobs
const char* const SCOPE_SETTINGS = "options/synth_scope";  // the synth windows' scope's options
constexpr int ROW_CELLS = 9;                    // a section's knobs per row, at most (more wrap, rows evened out)
constexpr int PAGE_W = 1064;                    // sections flow left to right, wrapping at this width
constexpr int CHIP_W = 76, CHIP_H = 22, CHIP_GAP = 4, MAX_RINGS = 4;
// the sources' colours (CSS: SynthPage::<source key>), each distinct around the colour wheel
const Color SOURCE_COLOR[SOURCES] = {
    Color(240, 180, 60),  Color(90, 200, 120),  Color(230, 120, 70),  Color(153, 54, 120),  Color(110, 38, 255),   // Env 1–5
    Color(23, 88, 153),   Color(90, 160, 240),  Color(150, 120, 240), Color(70, 200, 210),  Color(153, 88, 23),   // Env 6, LFO 1–4
    Color(23, 131, 153), Color(153, 131, 23),  Color(107, 84, 153), Color(119, 153, 84),                        // LFO 5–8
    Color(240, 110, 160), Color(200, 200, 90),  Color(170, 170, 170), Color(170, 220, 50),  Color(220, 80, 80),    // velocity…
    Color(110, 120, 255), Color(60, 150, 120),  Color(153, 96, 84),   Color(120, 220, 255), Color(230, 90, 230),
    Color(210, 170, 110)};
// which sections each page shows, by their title (the table's sections)
const std::vector<std::vector<std::string>> PAGE_SECTIONS = {
    {"Osc 1", "Osc 2", "Osc 3", "Noise", "Sample", "Unison"},
    {"Filter 1", "Filter 2", "Voice"},
    {"Env 1", "Env 2", "Env 3", "Env 4", "Env 5", "Env 6", "Macro 1", "Macro 2", "Macro 3", "Macro 4"},
    {"LFO 1", "LFO 2", "LFO 3", "LFO 4", "LFO 5", "LFO 6", "LFO 7", "LFO 8"},
    {"Distortion", "Compressor", "EQ", "Chorus", "Phaser", "Flanger", "Delay", "Reverb", "Filter FX"}};

bool isChoice(int p) { return info(p).kind == ParamInfo::Choice || info(p).kind == ParamInfo::Toggle; }
double angleOf(double norm) { return (225 - 270 * std::clamp(norm, 0.0, 1.0)) * M_PI / 180; }  // (0: bottom left)
Path arc(PointF c, float r, double n0, double n1) {
    Path path;
    int steps = std::max(2, (int)std::ceil(std::fabs(n1 - n0) * 40));
    for (int i = 0; i <= steps; i++) {
        double a = angleOf(n0 + (n1 - n0) * i / steps);
        float x = c.x + (float)std::cos(a) * r, y = c.y - (float)std::sin(a) * r;
        if (i == 0) path.moveTo(x, y);
        else path.lineTo(x, y);
    }
    return path;
}
std::string pad(const std::string& s, size_t n) { return s.size() >= n ? s + " " : s + std::string(n - s.size(), ' '); }

// which of `count` numbered sections a section is ("Env 3" for prefix "Env ": 2), else -1
int numberOf(const std::string& section, const std::string& prefix, int count) {
    if (section.size() != prefix.size() + 1 || section.rfind(prefix, 0) != 0) return -1;
    int number = section.back() - '1';
    return number >= 0 && number < count ? number : -1;
}

// whether a section has a shape on a strip (an oscillator, an envelope or an LFO)
bool hasShape(const std::string& section) {
    return numberOf(section, "Osc ", OSCILLATORS) >= 0 || numberOf(section, "Env ", ENVELOPES) >= 0 ||
           numberOf(section, "LFO ", LFOS) >= 0;
}

// a section's shape for its strip, `points` of them: an oscillator's two cycles, an envelope (0…1: `unipolar`) or an
// LFO's two cycles; false: the section has none
bool shapeOf(const Patch& patch, const std::string& section, int points, std::vector<float>& out, bool& unipolar) {
    unipolar = false;
    if (int osc = numberOf(section, "Osc ", OSCILLATORS); osc >= 0) {
        out = oscillatorCycle(patch, osc, std::max(2, points / 2));
        out.insert(out.end(), out.begin(), out.end());
        return true;
    }
    if (int env = numberOf(section, "Env ", ENVELOPES); env >= 0) {
        unipolar = true;
        out = envelopeShape(patch, env, points);
        return true;
    }
    if (int lfo = numberOf(section, "LFO ", LFOS); lfo >= 0) {  // (synced: at the song's first tempo)
        TempoMapPtr song = clip_hooks::currentTempoMap();
        return out = lfoShape(patch, lfo, points, song ? song->beatSAt(0) : 0.5), true;
    }
    return false;
}

// whether a section's shape is heard (else it is drawn faint): an oscillator with a level (or its level modulated), an
// envelope or LFO a routing uses (Env 1 always: it is the level; Env 2 too with a filter's Env amount)
bool shapeHeard(const Patch& patch, const std::string& section) {
    int source = -1, level = -1;
    if (int osc = numberOf(section, "Osc ", OSCILLATORS); osc >= 0) {
        if (patch[OSC[osc].level] > 0 || patch.drawn) return true;
        level = OSC[osc].level;
    } else if (int env = numberOf(section, "Env ", ENVELOPES); env >= 0) {
        if (env == 0 || (env == 1 && (patch[F_ENV] != 0 || patch[F2_ENV] != 0))) return true;
        source = ENV_SOURCE[env];
    } else if (int lfo = numberOf(section, "LFO ", LFOS); lfo >= 0) {
        source = LFO_SOURCE[lfo];
    }
    for (const Mod& m : patch.mods)
        if (m.target == level || m.source == source) return true;
    return false;
}

constexpr int SPARK_POINTS = 16;  // a section's shape in the terminal: so many characters
// a cycle as block characters, ▁ (-1) to █ (1)
std::string sparkline(const std::vector<float>& cycle) {
    std::string out;
    for (float v : cycle) {
        int level = std::clamp((int)std::lround((std::clamp(v, -1.0f, 1.0f) + 1) / 2 * 7), 0, 7);
        out += "\xe2\x96";
        out += (char)(0x81 + level);  // (U+2581 … U+2588)
    }
    return out;
}
std::string targetName(int p) { return laneName(p); }
std::string depthText(double d) { return util::format("%+.0f %%", d * 100); }
// a routing's options as words after it (" bipolar, curve +2.0, bypassed"; "" with none)
std::string optionsText(const Mod& m) {
    std::string out;
    if (m.flipped) out += isBipolarSource(m.source) ? ", unipolar" : ", bipolar";
    if (m.curve != 0) out += util::format(", curve %+.1f", m.curve);
    if (m.bypass) out += ", bypassed";
    return out.empty() ? out : "  (" + out.substr(2) + ")";
}
}  // namespace

// =================================================================================================
// SynthPage
// =================================================================================================

SynthPage::SynthPage() {
    setStyleType("SynthPage");
    setFocusPolicy(ui::FocusPolicy::Strong);
    setMouseTracking(true);
    // the sections from the table (the controls sharing a section's name, in their order), onto their pages; a
    // section no page names goes on the last (so a control is never left out)
    std::vector<Section> sections;
    for (int p = 0; p < PARAMS; p++) {
        if (sections.empty() || sections.back().title != info(p).section) sections.push_back({info(p).section, {}, {}});
        sections.back().params.push_back(p);
    }
    pages_.resize(PAGE_SECTIONS.size());
    for (Section& sec : sections) {
        size_t page = PAGE_SECTIONS.size() - 1;
        for (size_t i = 0; i < PAGE_SECTIONS.size(); i++)
            if (std::find(PAGE_SECTIONS[i].begin(), PAGE_SECTIONS[i].end(), sec.title) != PAGE_SECTIONS[i].end()) page = i;
        pages_[page].sections.push_back(sec);
        pages_[page].order.insert(pages_[page].order.end(), sec.params.begin(), sec.params.end());
    }
    layoutCells();
}

const std::vector<const char*>& SynthPage::pageTitles() {
    static const std::vector<const char*> titles = {"Oscillators", "Filters", "Envelopes", "LFOs", "Effects"};
    return titles;
}

const std::vector<int>& SynthPage::order() const { return pages_[(size_t)page_].order; }

int SynthPage::pageOf(int param) const {
    for (size_t i = 0; i < pages_.size(); i++)
        if (std::find(pages_[i].order.begin(), pages_[i].order.end(), param) != pages_[i].order.end()) return (int)i;
    return 0;
}

void SynthPage::showPage(int page) {
    page = std::clamp(page, 0, (int)pages_.size() - 1);
    if (page == page_) return;
    page_ = page;
    current = 0;
    layoutCells();
    util::debugf("synth: page %s\n", pageTitles()[(size_t)page]);
    update();
}

void SynthPage::layoutCells() {
    // the sources' strip along the top, then the page's sections flowing left to right, wrapping at PAGE_W
    chips_.clear();
    // (each as wide as its name needs, at least CHIP_W; as many to a row as the page is wide: the strip wraps)
    int chipX = PAD, stripRows = 1;
    for (int s = 0; s < SOURCES; s++) {
        int w = std::max(CHIP_W, HANDLE + 14 + 8 * (int)std::string(sourceName(s)).size());
        if (chipX > PAD && chipX + w > PAGE_W - PAD) chipX = PAD, stripRows++;
        chips_[s] = Rect(chipX, PAD + (stripRows - 1) * (CHIP_H + CHIP_GAP), w, CHIP_H);
        chipX += w + CHIP_GAP;
    }
    // (every page laid out, so the page is as big as its biggest: the window keeps its size between pages)
    for (size_t pg = 0; pg < pages_.size(); pg++) {
        int x = PAD, y = PAD + stripRows * (CHIP_H + CHIP_GAP) - CHIP_GAP + GAP, rowH = 0;
        for (Section& sec : pages_[pg].sections) {
            int count = std::max(1, (int)sec.params.size());
            int rows = (count + ROW_CELLS - 1) / ROW_CELLS, cols = (count + rows - 1) / rows;
            int strip = hasShape(sec.title) ? WAVE_H : 0;  // (its shape under its title)
            int w = cols * CELL_W + 8, h = TITLE_H + strip + rows * CELL_H + 4;
            if (x > PAD && x + w > PAGE_W - PAD) x = PAD, y += rowH + GAP, rowH = 0;
            sec.box = Rect(x, y, w, h);
            if ((int)pg == page_) {
                if (sec.title == pages_[(size_t)page_].sections.front().title) cells_.clear();
                for (size_t i = 0; i < sec.params.size(); i++)
                    cells_[sec.params[i]] = Rect(x + 4 + (int)(i % (size_t)cols) * CELL_W,
                                                 y + TITLE_H + strip + (int)(i / (size_t)cols) * CELL_H, CELL_W, CELL_H);
            }
            x += w + GAP;
            rowH = std::max(rowH, h);
        }
    }
}

Point SynthPage::sizeHint() const {
    int w = 0, h = 0;
    for (auto& kv : chips_) w = std::max(w, kv.second.x + kv.second.w);
    for (auto& page : pages_)
        for (auto& s : page.sections) w = std::max(w, s.box.x + s.box.w), h = std::max(h, s.box.y + s.box.h);
    return Point(w + PAD, h + PAD);
}

Rect SynthPage::cellOf(int param) const {
    auto it = cells_.find(param);
    return it == cells_.end() ? Rect() : it->second;
}

Point SynthPage::knobCentre(int param) const {
    Rect c = cellOf(param);
    return Point(c.x + c.w / 2, c.y + 4 + 20);
}

bool SynthPage::hasActions(const std::string& section) {
    return section.rfind("Osc ", 0) == 0 || section.rfind("LFO ", 0) == 0 || section == "Sample" || section == "Voice";
}

Rect SynthPage::actionsOf(const std::string& section) const {
    if (!hasActions(section)) return Rect();
    for (auto& sec : pages_[(size_t)page_].sections)
        if (sec.title == section) return Rect(sec.box.x + sec.box.w - 22, sec.box.y + 1, 18, TITLE_H - 2);
    return Rect();
}

Rect SynthPage::stripOf(const std::string& section) const {
    if (!hasShape(section)) return Rect();
    for (auto& sec : pages_[(size_t)page_].sections)
        if (sec.title == section) return Rect(sec.box.x + 6, sec.box.y + TITLE_H, sec.box.w - 12, WAVE_H - 4);
    return Rect();
}

Rect SynthPage::handleOf(int source) const {
    auto it = chips_.find(source);
    return it == chips_.end() ? Rect() : it->second;
}

int SynthPage::ringRadius(int param, int source) const {
    int k = 0;
    for (const Mod& m : patch.mods)
        if (m.target == param) {
            if (m.source == source) return knobRadius() + 6 + 3 * std::min(k, MAX_RINGS - 1);
            k++;
        }
    return knobRadius() + 6;  // (outside the value's arc, at the radius + 3)
}

int SynthPage::paramAt(Point p) const {
    for (auto& kv : cells_)
        if (kv.second.contains(p)) return kv.first;
    return -1;
}

int SynthPage::ringAt(Point p, int& param) const {
    param = -1;
    int best = -1;
    double bestD = 2.0;  // (pixels from a ring's line, at most)
    for (auto& kv : cells_) {
        if (isChoice(kv.first)) continue;
        Point c = knobCentre(kv.first);
        double d = std::hypot(p.x - c.x, p.y - c.y);
        for (int s = 0; s < SOURCES; s++)
            if (patch.modOf(s, kv.first) && std::fabs(d - ringRadius(kv.first, s)) < bestD)
                best = s, param = kv.first, bestD = std::fabs(d - ringRadius(kv.first, s));
    }
    if (best < 0) param = -1;
    return best;
}

void SynthPage::set(int param, double value, bool final) {
    double v = clampValue(param, value);
    if (v == patch[param] && !final) return;
    patch.v[param] = v;
    update();
    if (changed) changed(patch, final);
}

void SynthPage::setDepth(int source, int target, double depth, bool final) {
    patch.setMod(source, target, depth);
    update();
    if (changed) changed(patch, final);
}

void SynthPage::paint(Painter& p) {
    // (a computed style is only good until the next one is asked for: what is needed of each, taken at once)
    Color text = ui::style::foreground(computedStyle());
    Font font = ui::style::font(computedStyle(), theme::uiFont());
    Font titleFont = ui::style::font(computedStyle("title"), font);
    Color titleColor = ui::style::foreground(computedStyle("title"));
    Color knobFill = ui::style::color(computedStyle("knob"), "background-color", theme::c("button"));
    Color pointerColor = ui::style::foreground(computedStyle("pointer"));
    float pointerW = (float)computedStyle("pointer").length("stroke-width", 2);
    Color arcColor = ui::style::color(computedStyle("arc"), "color", theme::c("highlight"));
    float arcW = (float)computedStyle("arc").length("stroke-width", 2.5);
    Color currentColor = ui::style::color(computedStyle("current"), "color", theme::c("highlight"));
    Color target = ui::style::color(computedStyle("target"), "color", theme::c("highlight"));
    Color choiceText = ui::style::foreground(computedStyle("choice"));
    Color handleFill[SOURCES], ringColor[SOURCES];
    float ringW[SOURCES];
    Color plus = ui::style::color(computedStyle("handle"), "color", theme::c("window"));
    // (a source's colour too faint on the skin's boxes, a light skin's yellow: darkened or lightened to 3:1)
    Color sectionFill = ui::style::color(computedStyle("section"), "background-color", theme::c("window"));
    Color chipFill = ui::style::color(computedStyle("chip"), "background-color", sectionFill);
    arcColor = colors::ensureContrast(arcColor, sectionFill, 3.0);  // (the value's arc: on the section, round the disc)
    Color trackColor = ui::style::color(computedStyle("track"), "color", mixColor(sectionFill, text, 0.3f));
    for (int s = 0; s < SOURCES; s++) {
        ringColor[s] = colors::ensureContrast(ui::style::color(computedStyle(sourceKey(s)), "color", SOURCE_COLOR[s]),
                                              sectionFill, 3.0);
        ringW[s] = (float)computedStyle(sourceKey(s)).length("stroke-width", 2.5);
        handleFill[s] = colors::ensureContrast(
            ui::style::color(computedStyle("handle"), "background-color", ringColor[s]), chipFill, 3.0);
    }
    Color chipText = ui::style::foreground(computedStyle("chip"));
    int focusParam = hasFocus() ? order()[(size_t)std::clamp(current, 0, (int)order().size() - 1)] : -1;
    for (auto& kv : chips_) {  // the sources: a chip each, its ⊕ to drag onto a knob
        int s = kv.first;
        Rect chip = kv.second;
        ui::style::box(p, chip, computedStyle("chip"));
        RectF hr((float)(chip.x + 4), (float)(chip.y + (CHIP_H - HANDLE) / 2), (float)HANDLE, (float)HANDLE);
        p.fillEllipse(hr, handleFill[s]);
        float cx = hr.x + hr.w / 2, cy = hr.y + hr.h / 2;
        p.drawLine(PointF(cx - 4, cy), PointF(cx + 4, cy), plus, 1.5f);
        p.drawLine(PointF(cx, cy - 4), PointF(cx, cy + 4), plus, 1.5f);
        ui::style::text(p, Rect(chip.x + HANDLE + 7, chip.y, chip.w - HANDLE - 9, chip.h), AlignLeft | AlignVCenter,
                        sourceName(s), font, chipText, true);
    }
    for (auto& sec : pages_[(size_t)page_].sections) {
        ui::style::box(p, sec.box, computedStyle("section"));
        ui::style::text(p, Rect(sec.box.x + 6, sec.box.y, sec.box.w - 12, TITLE_H), AlignLeft | AlignVCenter, sec.title,
                        titleFont, titleColor);
        if (hasActions(sec.title)) {  // (its actions: a ▾ at the title's right, drawn: a font's is too small)
            PointF m = PointF(actionsOf(sec.title).center());
            p.fillPolygon({PointF(m.x - 5, m.y - 3), PointF(m.x + 5, m.y - 3), PointF(m.x, m.y + 3)}, titleColor);
        }
        paintShape(p, sec.title, text);
    }
    for (auto& kv : cells_) {
        int param = kv.first;
        Rect cell = kv.second;
        const ParamInfo& in = info(param);
        Point c = knobCentre(param);
        PointF cf((float)c.x, (float)c.y);
        int r = knobRadius();
        if (isChoice(param)) {
            Rect box(cell.x + 3, c.y - 11, cell.w - 6, 22);
            ui::style::box(p, box, computedStyle("choice"));
            ui::style::text(p, box, AlignCenter, valueText(param, patch[param]), font, choiceText, true);
        } else {
            double n = toNorm(param, patch[param]);
            p.fillEllipse(RectF((float)(c.x - r), (float)(c.y - r), (float)(2 * r), (float)(2 * r)), knobFill);
            double from = info(param).lo < 0 && info(param).hi > 0 ? toNorm(param, 0) : 0.0;
            p.strokePath(arc(cf, (float)r + 3, 0, 1), trackColor, arcW);  // the whole sweep, then the value on it
            p.strokePath(arc(cf, (float)r + 3, from, n), arcColor, arcW);
            double a = angleOf(n);
            p.drawLine(cf, PointF(cf.x + (float)std::cos(a) * (r - 3), cf.y - (float)std::sin(a) * (r - 3)),
                       pointerColor, pointerW);
            for (int s = 0; s < SOURCES; s++) {  // its modulation: a ring per routing, from the knob's value
                const Mod* m = patch.modOf(s, param);
                if (!m) continue;
                float rr = (float)ringRadius(param, s);
                Color col = ringColor[s];
                Color faint = col;
                faint.a = 70;
                p.strokeEllipse(RectF(cf.x - rr, cf.y - rr, 2 * rr, 2 * rr), faint, 1);
                p.strokePath(arc(cf, rr, n, n + m->depth), col, ringW[s]);
            }
            if (drag_ == Drag::Handle && in.mod && param == paramAt(mouse_))
                p.strokeEllipse(RectF(cf.x - r - 2, cf.y - r - 2, 2.0f * r + 4, 2.0f * r + 4), target, 2);
        }
        if (param == focusParam) p.drawRect(cell.adjusted(1, 1, -1, -1), currentColor, 1);
        // its name, and under it its value (a choice's is in its box: a name near its neighbours' goes on two lines)
        std::string name = in.name, under = isChoice(param) ? std::string() : valueText(param, patch[param]);
        size_t space = name.rfind(' ');
        if (isChoice(param) && space != std::string::npos && ui::style::textWidth(font, name) > cell.w - 8)
            under = name.substr(space + 1), name.resize(space);
        ui::style::text(p, Rect(cell.x, cell.y + 46, cell.w, 13), AlignCenter, name, font, text, true);
        ui::style::text(p, Rect(cell.x, cell.y + 58, cell.w, 13), AlignCenter, under, font, text, true);
    }
    if (drag_ == Drag::Handle) {  // the source being dragged: a line from its ⊕ to the pointer
        Point h = handleOf(dragSource_).center();
        p.drawLine(PointF((float)h.x, (float)h.y), PointF((float)mouse_.x, (float)mouse_.y),
                   ringColor[dragSource_], 2);
    }
}

bool SynthPage::mousePress(ui::MouseEvent& e) {
    if (e.button != plat::LeftButton) return false;
    setFocus();
    pressAt_ = mouse_ = e.pos;
    moved_ = false;
    for (int s = 0; s < SOURCES; s++)
        if (handleOf(s).adjusted(-2, -2, 2, 2).contains(e.pos)) {
            drag_ = Drag::Handle;
            dragSource_ = s;
            util::debugf("synth: dragging %s's handle\n", sourceName(s));
            update();
            return true;
        }
    for (auto& sec : pages_[(size_t)page_].sections)  // (a section's ▾: its actions)
        if (actionsOf(sec.title).adjusted(-2, -2, 2, 2).contains(e.pos)) {
            if (sectionAction) sectionAction(sec.title, mapToGlobal(Point(e.pos.x, sec.box.y + TITLE_H)));
            return true;
        }
    int param;
    int ring = ringAt(e.pos, param);
    if (ring >= 0) {
        drag_ = Drag::Ring;
        dragSource_ = ring;
        dragParam_ = param;
        startValue_ = patch.modOf(ring, param)->depth;
        return true;
    }
    param = paramAt(e.pos);
    if (param < 0) return true;
    current = (int)(std::find(order().begin(), order().end(), param) - order().begin());
    drag_ = Drag::Knob;
    dragParam_ = param;
    startValue_ = toNorm(param, patch[param]);
    update();
    return true;
}

bool SynthPage::mouseMove(ui::MouseEvent& e) {
    mouse_ = e.pos;
    if (drag_ == Drag::None) return true;
    if (std::abs(e.pos.y - pressAt_.y) + std::abs(e.pos.x - pressAt_.x) > 2) moved_ = true;
    double by = (double)(pressAt_.y - e.pos.y) / DRAG_PIXELS / (e.shift() ? 5 : 1);
    if (drag_ == Drag::Knob && moved_ && !isChoice(dragParam_)) {
        double v = fromNorm(dragParam_, startValue_ + by);
        if (v != patch[dragParam_]) set(dragParam_, v, false);
    } else if (drag_ == Drag::Ring && moved_) {
        double d = std::clamp(startValue_ + 2 * by, -1.0, 1.0);
        if (std::fabs(d) < 0.005) d = d < 0 ? -0.005 : 0.005;  // (dragging through zero doesn't remove it)
        setDepth(dragSource_, dragParam_, d, false);
    } else if (drag_ == Drag::Handle) {
        update();
    }
    return true;
}

bool SynthPage::mouseRelease(ui::MouseEvent& e) {
    Drag was = drag_;
    drag_ = Drag::None;
    mouse_ = e.pos;
    if (was == Drag::Handle) {
        int param = paramAt(e.pos);
        if (param >= 0 && info(param).mod) {
            const Mod* m = patch.modOf(dragSource_, param);
            util::debugf("synth: %s dropped on %s: modulates it\n", sourceName(dragSource_), targetName(param).c_str());
            setDepth(dragSource_, param, m ? m->depth : MOD_START, true);
        }
        update();
    } else if (was == Drag::Knob) {
        if (!moved_ && info(dragParam_).kind == ParamInfo::Toggle) set(dragParam_, patch[dragParam_] >= 0.5 ? 0 : 1, true);
        else if (!moved_ && isChoice(dragParam_)) chooseFrom(dragParam_);
        else if (changed) changed(patch, true);
    } else if (was == Drag::Ring) {
        if (changed) changed(patch, true);
    }
    return true;
}

bool SynthPage::mouseDoubleClick(ui::MouseEvent& e) {
    int param;
    int ring = ringAt(e.pos, param);
    if (ring >= 0) return mousePress(e);
    param = paramAt(e.pos);
    if (param >= 0 && !isChoice(param)) {
        set(param, info(param).def, true);
        return true;
    }
    return mousePress(e);
}

bool SynthPage::wheel(ui::WheelEvent& e) {
    int param = paramAt(e.pos);
    if (param < 0 || e.dy == 0) return false;
    const ParamInfo& in = info(param);
    double v = in.kind == ParamInfo::Number || in.kind == ParamInfo::Log
                   ? fromNorm(param, toNorm(param, patch[param]) + (e.dy > 0 ? 0.01 : -0.01) * (e.shift() ? 0.2 : 1))
                   : patch[param] + (e.dy > 0 ? 1 : -1);
    set(param, v, true);
    return true;
}

bool SynthPage::contextMenu(ui::MouseEvent& e) {
    int param = paramAt(e.pos);
    if (param < 0) return false;
    ui::Menu menu;
    if (info(param).mod) {
        for (int s = 0; s < SOURCES; s++)
            if (const Mod* m = patch.modOf(s, param))
                menu.addAction(std::string("Remove ") + sourceName(s) + " \xe2\x86\x92 " + targetName(param) + " (" +
                                   depthText(m->depth) + ")",
                               [this, s, param] { setDepth(s, param, 0, true); });
        menu.addAction("Modulate\xe2\x80\xa6", [this, param] { if (modulate) modulate(param); });
    }
    if (knobMenu) knobMenu(menu, param);
    if (menu.actions().empty()) return false;
    menu.exec(e.globalPos, this);
    return true;
}

void SynthPage::chooseFrom(int param) {
    const ParamInfo& in = info(param);
    ui::Menu menu;
    for (size_t i = 0; i < in.choices.size(); i++) {
        ui::Action* a = menu.addAction(in.choices[i], [this, param, i] { set(param, (double)i, true); });
        a->checkable = true;
        a->checked = (int)std::nearbyint(patch[param]) == (int)i;
    }
    Rect c = cellOf(param);
    menu.exec(mapToGlobal(Point(c.x, c.y + CELL_H / 2)), this);
}

bool SynthPage::keyPress(ui::KeyEvent& e) {
    if (e.mods & (plat::ModCtrl | plat::ModAlt)) return false;
    int n = (int)order().size();
    current = std::clamp(current, 0, n - 1);
    int param = order()[(size_t)current];
    const ParamInfo& in = info(param);
    bool stepped = in.kind != ParamInfo::Number && in.kind != ParamInfo::Log;
    auto nudge = [&](double steps) {
        double v = stepped ? patch[param] + steps : fromNorm(param, toNorm(param, patch[param]) + steps / 100);
        if (in.kind == ParamInfo::Choice && stepped) v = std::clamp(v, in.lo, in.hi);
        set(param, v, true);
    };
    switch (e.key) {
    case plat::Key_Up: current = std::max(0, current - 1); update(); return true;
    case plat::Key_Down: current = std::min(n - 1, current + 1); update(); return true;
    case plat::Key_Left: nudge(e.shift() ? -0.2 : -1); return true;
    case plat::Key_Right: nudge(e.shift() ? 0.2 : 1); return true;
    case plat::Key_PageDown: nudge(stepped ? -1 : -10); return true;
    case plat::Key_PageUp: nudge(stepped ? 1 : 10); return true;
    case plat::Key_Home: set(param, in.lo, true); return true;
    case plat::Key_End: set(param, in.hi, true); return true;
    case plat::Key_Backspace:
    case plat::Key_Delete: set(param, in.def, true); return true;
    case plat::Key_Return:
    case plat::Key_Enter:
    case plat::Key_Space:
        if (!isChoice(param)) return false;
        set(param, patch[param] + 1 > in.hi ? in.lo : patch[param] + 1, true);
        return true;
    case 'M':
        if (in.mod && modulate) modulate(param);
        return true;
    case 'A':
        if (automate) automate(param);
        return true;
    case 'L':
        if (learn) learn(param);
        return true;
    case 'E':  // (the control's section's actions: a sound, a wavetable, a drawn shape)
        if (hasActions(in.section) && sectionAction) sectionAction(in.section, mapToGlobal(cellOf(param).center()));
        return true;
    case '[':
    case ']':
        showPage((page_ + (e.key == ']' ? 1 : (int)pages_.size() - 1)) % (int)pages_.size());
        if (pageChanged) pageChanged(page_);
        return true;
    default: return false;
    }
}

// a section's shape on its strip (an oscillator's or LFO's two cycles about the centre line, an envelope up from the
// bottom), faint while it isn't heard
void SynthPage::paintShape(Painter& p, const std::string& section, Color text) {
    Rect strip = stripOf(section);
    std::vector<float> shape;
    bool unipolar;
    if (strip.empty() || !shapeOf(patch, section, std::max(2, strip.w - 4), shape, unipolar)) return;
    const css::Style& look = computedStyle("wave");
    Color line = ui::style::color(look, "color", theme::c("highlight"));
    float lineW = (float)look.length("stroke-width", 1.5);
    ui::style::box(p, strip, look);
    // (the zero line: the middle, or an envelope's bottom)
    // (+0.5: on a pixel's centre, so a flat stretch of the line is one solid row, not two half-covered ones)
    float zero = (unipolar ? (float)(strip.bottom() - 3) : strip.y + strip.h / 2.0f) + 0.5f;
    float reach = unipolar ? strip.h - 5.0f : strip.h / 2.0f - 2;  // (from the zero line to 1)
    p.drawHLine(strip.x + 2, strip.x + strip.w - 2, (int)zero, text.withAlpha(60));
    if (!shapeHeard(patch, section)) line = line.withAlpha(90);
    std::vector<PointF> points;
    for (size_t i = 0; i < shape.size(); i++)
        points.push_back({(float)(strip.x + 2 + i), zero - std::clamp(shape[i], -1.0f, 1.0f) * reach});
    p.drawPolyline(points, line, lineW);
}

bool SynthPage::listRows(std::vector<std::string>& rows, int& cur) const {
    size_t sectionW = 7, nameW = 10;  // (the page's widest section and name, so its columns line up)
    for (int param : order())
        sectionW = std::max(sectionW, strlen(info(param).section) + 1), nameW = std::max(nameW, strlen(info(param).name) + 1);
    std::string lastSection;
    for (int param : order()) {
        const ParamInfo& in = info(param);
        std::string row = pad(in.section, sectionW) + pad(in.name, nameW) + pad(valueText(param, patch[param]), 10);
        for (int s = 0; s < SOURCES; s++)
            if (const Mod* m = patch.modOf(s, param))
                row += std::string(" ~") + sourceName(s) + " " + depthText(m->depth) + (m->bypass ? " (off)" : "");
        std::vector<float> shape;
        bool unipolar;
        if (in.section != lastSection && shapeOf(patch, in.section, SPARK_POINTS, shape, unipolar)) {  // (its first row)
            if (unipolar)
                for (float& v : shape) v = 2 * v - 1;
            row += " " + sparkline(shape);
        }
        lastSection = in.section;
        rows.push_back(row);
    }
    cur = current;
    return true;
}

std::string SynthPage::toolTipAt(Point p) const {
    for (int s = 0; s < SOURCES; s++)
        if (handleOf(s).contains(p))
            return std::string("Drag onto a knob to modulate it with ") + sourceName(s);
    int param;
    int ring = ringAt(p, param);
    if (ring >= 0)
        return std::string(sourceName(ring)) + " \xe2\x86\x92 " + targetName(param) + ": " +
               depthText(patch.modOf(ring, param)->depth) + " (drag to change; right-click to remove)";
    param = paramAt(p);
    if (param < 0) return "";
    return targetName(param) + ": " + valueText(param, patch[param]) +
           (isChoice(param) ? " (click to choose)" : " (drag up or down, Shift: finer; double-click: default)");
}

// =================================================================================================
// Modulate…
// =================================================================================================

bool modulateDialog(ui::Window* parent, Patch& patch, int target, int source) {
    ui::Dialog d(parent, "Modulate", 380, 200);
    ui::VBox* col = ui::vbox(&d, 12, 8);
    auto formOwner = std::make_unique<ui::FormLayout>();
    ui::FormLayout* form = formOwner.get();
    col->addLayout(std::move(formOwner));
    ui::ComboBox* from = d.add<ui::ComboBox>();
    for (int s = 0; s < SOURCES; s++) from->addItem(sourceName(s), s);
    from->setCurrentIndexSilently(std::max(0, source));
    form->addRow("Source", from);
    ui::ComboBox* to = d.add<ui::ComboBox>();
    std::vector<int> targets;
    for (int p = 0; p < PARAMS; p++)
        if (info(p).mod) {
            if (p == target) to->setCurrentIndexSilently((int)targets.size());
            targets.push_back(p);
            to->addItem(targetName(p), p);
        }
    if (target >= 0)
        for (size_t i = 0; i < targets.size(); i++)
            if (targets[i] == target) to->setCurrentIndexSilently((int)i);
    form->addRow("Target", to);
    ui::SpinBox* depth = d.add<ui::SpinBox>();
    depth->setRange(-100, 100);
    depth->setDecimals(1);
    depth->setSuffix(" %");
    depth->setToolTip("How far the source moves the target, of the target's whole range (0: no routing)");
    form->addRow("Depth", depth);
    // the routing's options (Vital's): its polarity turned, its curve, bypassed
    ui::CheckBox* flipped = d.add<ui::CheckBox>("");
    form->addRow("Polarity", flipped);
    ui::SpinBox* curve = d.add<ui::SpinBox>();
    curve->setRange(-10, 10);
    curve->setDecimals(1);
    curve->setToolTip("Bends the source before the depth: above 0 slow then fast, below 0 fast then slow (0: straight)");
    form->addRow("Curve", curve);
    ui::CheckBox* bypass = d.add<ui::CheckBox>("Bypassed (kept, not heard)");
    form->addRow("", bypass);
    auto shown = [&] {
        const Mod* m = patch.modOf(from->currentIndex(), targets[(size_t)std::max(0, to->currentIndex())]);
        depth->setValueSilently(m ? m->depth * 100 : MOD_START * 100);
        flipped->setText(isBipolarSource(from->currentIndex()) ? "Unipolar (0 to 1)" : "Bipolar (centred)");
        flipped->setCheckedSilently(m && m->flipped);
        curve->setValueSilently(m ? m->curve : 0);
        bypass->setCheckedSilently(m && m->bypass);
    };
    shown();
    from->currentIndexChanged.connect([&](int) { shown(); });
    to->currentIndexChanged.connect([&](int) { shown(); });
    col->addStretch(1);
    ui::ButtonBox* buttons = d.add<ui::ButtonBox>(ui::ButtonBox::Ok | ui::ButtonBox::Cancel);
    buttons->accepted.connect([&] { d.accept(); });
    buttons->rejected.connect([&] { d.reject(); });
    col->addWidget(buttons);
    d.adjustSize();
    depth->setFocus();
    if (d.exec() != ui::Dialog::Accepted) return false;
    Patch before = patch;
    int s = from->currentIndex(), t = targets[(size_t)std::max(0, to->currentIndex())];
    patch.setMod(s, t, depth->value() / 100);
    for (Mod& m : patch.mods)
        if (m.source == s && m.target == t) m.flipped = flipped->isChecked(), m.curve = curve->value(), m.bypass = bypass->isChecked();
    util::debugf("synth: Modulate…: %s -> %s at %.1f %%\n", sourceName(s), targetName(t).c_str(), depth->value());
    return !(patch == before);
}

// =================================================================================================
// SynthDialog
// =================================================================================================

SynthDialog::SynthDialog(ui::Window* window, TrackPtr track_)
    : ui::Dialog(window, "Synth \xe2\x80\x94 " + track_->name, 780, 560), track(std::move(track_)) {
    deleteOnClose = true;
    setStyleType("SynthDialog");
    ui::VBox* col = ui::styleRoom(ui::vbox(this, 9, 6), computedStyle());
    auto top = std::make_unique<ui::HBox>();
    presetName = add<ui::Label>();
    presetName->addStyleClass("heading");
    presetName->setElide(true);  // (a long preset or tuning name: shortened with …, whole in its tooltip)
    presetsButton = ui::pushButton(this, "Presets");  // (its menu draws its ▾)
    presetsMenu.aboutToShow = [this](ui::Menu* m) { fillPresets(m); };
    presetsButton->setMenu(&presetsMenu);
    presetsButton->setToolTip("The presets by category, your own, and the classic voice");
    top->addWidget(presetsButton);
    saveButton = ui::pushButton(this, "Save preset\xe2\x80\xa6", [this] { savePreset(); });
    top->addWidget(saveButton);
    modulateButton = ui::pushButton(this, "Modulate\xe2\x80\xa6", [this] {
        modulateFor(page->order()[(size_t)std::clamp(page->current, 0, (int)page->order().size() - 1)]);
    });
    modulateButton->setToolTip("Route an envelope, an LFO, a macro or the note to a control (or drag a source's \xe2\x8a\x95 onto a knob)");
    top->addWidget(modulateButton);
    top->addStretch(1);
    col->addLayout(std::move(top));
    classicNote = add<ui::Label>("This track plays the classic built-in voice (as projects made before this synth). "
                                 "Change anything, or choose a preset, to play this synth instead.");
    classicNote->setProperty("hint", "true");
    col->addWidget(classicNote);
    auto views = std::make_unique<ui::HBox>();
    for (size_t i = 0; i < SynthPage::pageTitles().size(); i++) {
        ui::Button* b = ui::pushButton(this, SynthPage::pageTitles()[i], [this, i] { showPage((int)i); });
        b->setCheckable(true);
        views->addWidget(b);
        pageButtons.push_back(b);
    }
    synthView = pageButtons.front();
    modView = ui::pushButton(this, "Modulation", [this] { showModulation(true); });
    modView->setCheckable(true);
    views->addWidget(modView);
    views->addSpacing(12);
    views->addWidget(presetName, 1);
    col->addLayout(std::move(views));

    page = add<SynthPage>();
    page->changed = [this](const Patch& p, bool final) { apply(p, final); };
    page->modulate = [this](int target) { modulateFor(target); };
    page->pageChanged = [this](int) { showModulation(false); };
    page->sectionAction = [this](const std::string& section, Point at) { sectionMenu(section, at); };
    page->automate = [this](int param) { automateKnob(param); };
    page->learn = [this](int param) {
        if (midi_learn::Learner* learner = midi_learn::active()) learner->learn(track, track->controls, laneName(param));
    };
    page->knobMenu = [this](ui::Menu& menu, int param) {
        menu.addAction("Automate it", [this, param] { automateKnob(param); })->tooltip =
            "Its automation lane under the track: draw how it moves as the song plays (or Write it by turning it)";
        midi_learn::fillParamMenu(menu, track, track->controls, laneName(param));
    };
    page->setSizePolicy(ui::SizePolicy::Fixed, ui::SizePolicy::Fixed);
    page->setFixedSize(page->sizeHint().x, page->sizeHint().y);
    col->addWidget(page);

    modPanel = add<ui::Widget>();
    ui::VBox* mcol = ui::vbox(modPanel, 0, 6);
    modList = modPanel->add<ui::ListWidget>();
    modList->setMinimumHeight(page->sizeHint().y - 40);
    modList->itemActivated.connect([this](int) { editMod->click(); });
    mcol->addWidget(modList, 1);
    auto mrow = std::make_unique<ui::HBox>();
    addMod = ui::pushButton(modPanel, "Add\xe2\x80\xa6", [this] { modulateFor(-1); });
    editMod = ui::pushButton(modPanel, "Edit\xe2\x80\xa6", [this] {
        int row = modList->currentRow();
        if (row >= 0 && row < (int)page->patch.mods.size())
            modulateFor(page->patch.mods[(size_t)row].target, page->patch.mods[(size_t)row].source);
    });
    removeMod = ui::pushButton(modPanel, "Remove", [this] {
        int row = modList->currentRow();
        if (row < 0 || row >= (int)page->patch.mods.size()) return;
        Patch p = page->patch;
        p.mods.erase(p.mods.begin() + row);
        apply(p, true);
    });
    for (ui::Button* b : {addMod, editMod, removeMod}) mrow->addWidget(b);
    mrow->addStretch(1);
    mcol->addLayout(std::move(mrow));
    col->addWidget(modPanel, 1);

    wave = add<WaveCanvas>();
    wave->changed = [this](const std::vector<float>& w, bool final) {
        Patch p = page->patch;
        p.drawn = std::make_shared<const std::vector<float>>(w);
        apply(p, final);
    };
    wave->setVisible(false);
    col->addWidget(wave, 1);

    col->addStretch(1);  // (spare height above the scope: it stays just over the buttons)
    // what the track sounds now (fail-safe: no engine, no scope); its options shared by every synth window
    scope = nullptr;
    ui::Button* scopeButton = nullptr;
    if (audio::Engine* engine = sampler_dialog::host().engine) {
        scope = add<ScopeView>(*engine, track.get());
        scope->settings = ScopeSettings::fromJson(settings::get(SCOPE_SETTINGS));
        scope->settingsChanged = [this] { settings::set(SCOPE_SETTINGS, scope->settings.toJson()); };
        col->addWidget(scope);
        scopeButton = ui::pushButton(this, "Scope", [this] {
            scope->settings.shown = !scope->settings.shown;
            scope->setVisible(scope->settings.shown);
            scope->settingsChanged();
            adjustSize();
        });
        scopeButton->setCheckable(true);
        scopeButton->setChecked(scope->settings.shown);
        scopeButton->setToolTip("Show or hide the scope: what the track sounds now, as a waveform or a spectrum");
        scope->hideRequested = [scopeButton] { scopeButton->click(); };
        scope->setVisible(scope->settings.shown);
    }

    auto buttons = std::make_unique<ui::HBox>();
    playButton = ui::pushButton(this, "Play C4", [this] { playNote(); });
    playButton->setToolTip("Hear it on the track (also: the MIDI editor's keys, or a MIDI keyboard)");
    buttons->addWidget(playButton);
    if (scopeButton) buttons->addWidget(scopeButton);
    buttons->addStretch(1);
    buttons->addWidget(ui::pushButton(this, "Close", [this] { close(); }));
    col->addLayout(std::move(buttons));
    showModulation(false);
    showPatch();
    adjustSize();
    (drawnShown_ ? (ui::Widget*)wave : page)->setFocus();
}

SynthDialog::~SynthDialog() {
    if (renderTimer_ >= 0) ui::App::get().cancelTimer(renderTimer_);
    auto it = gWindows.find(track.get());
    if (it != gWindows.end() && it->second == this) gWindows.erase(it);
}

void SynthDialog::showPatch() {
    PatchPtr now = std::atomic_load(&track->synth);
    page->patch = now ? *now : Patch();
    classicNote->setVisible(!now);
    presetName->setText((now ? (now->category.empty() ? now->name : now->name + "  (" + now->category + ")")
                             : std::string("Init (classic)")) +
                        (now && now->tuning ? "  \xc2\xb7  tuned to " + now->tuning->name : std::string()));
    presetName->setToolTip(presetName->text());
    int row = modList->currentRow();
    modList->clear();
    for (const Mod& m : page->patch.mods)
        modList->addItem(std::string(sourceName(m.source)) + " \xe2\x86\x92 " + targetName(m.target) + "   " +
                         depthText(m.depth) + optionsText(m));
    if (modList->count()) modList->setCurrentRow(std::clamp(row, 0, modList->count() - 1));
    editMod->setEnabled(modList->count() > 0);
    removeMod->setEnabled(modList->count() > 0);
    page->update();
    // a Drawn synth: its canvas alone (the wave as the track has it, unless it is being drawn)
    bool drawn = now && now->drawn;
    if (drawn && !wave->drawing() && wave->wave != *now->drawn) {
        wave->wave = *now->drawn;
        wave->update();
    }
    if (drawn != drawnShown_) {
        drawnShown_ = drawn;
        for (ui::Widget* w : std::initializer_list<ui::Widget*>{presetsButton, saveButton, modulateButton, synthView,
                                                                 modView, presetName, playButton})
            w->setVisible(!drawn);
        for (ui::Button* b : pageButtons) b->setVisible(!drawn);
        wave->setVisible(drawn);
        if (drawn) {
            classicNote->setVisible(false);
            page->setVisible(false);
            modPanel->setVisible(false);
            wave->setFocus();
        } else {
            showModulation(false);
        }
        setTitle((drawn ? "Drawn synth \xe2\x80\x94 " : "Synth \xe2\x80\x94 ") + track->name);
        adjustSize();
    }
}

void SynthDialog::apply(const Patch& p, bool final) {
    PatchPtr before = std::atomic_load(&track->synth);
    if (!before || !(*before == p)) {
        std::atomic_store(&track->synth, PatchPtr(std::make_shared<const Patch>(p)));  // (replaced whole: live notes use it at once)
        util::debugf("synth: %s plays \"%s\" (%zu modulations)%s\n", track->name.c_str(), p.name.c_str(), p.mods.size(),
                     before ? "" : ", no longer the classic voice");
    }
    // the knobs moved write their armed lanes while the song plays (let go: the touches end)
    for (int what = 0; before && what < PARAMS; what++)
        if (before->v[what] != p.v[what])
            automation::recorder().move(automation::armedControlLane(*track, laneName(what)), toNorm(what, p.v[what]));
    if (final)
        for (auto& lane : track->automation)
            if (lane->armed && lane->slot == track->controls && laneOf(lane->param) >= 0) automation::recorder().release(lane);
    showPatch();
    if (renderTimer_ >= 0) ui::App::get().cancelTimer(renderTimer_);
    renderTimer_ = -1;
    if (final) {
        renderClips();  // (now: the change and its rendering one undo step)
    } else {
        renderTimer_ = ui::App::get().singleShot(RENDER_DELAY_MS, [this] {
            renderTimer_ = -1;
            renderClips();
        });
    }
}

void SynthDialog::automateKnob(int param) {
    const std::string name = laneName(param);
    if (track->frozen) {
        if (sampler_dialog::host().status) sampler_dialog::host().status(track->name + " is frozen: unfreeze it to automate it");
        return;
    }
    if (!std::atomic_load(&track->synth)) apply(Patch(), true);  // (the classic voice has no knobs: it plays Init now)
    std::vector<AutomationPtr> lanes = track->automation.copy();
    bool has = std::any_of(lanes.begin(), lanes.end(),
                           [&](const AutomationPtr& a) { return a->slot == track->controls && a->param == name; });
    if (!has) {
        auto lane = std::make_shared<Automation>();
        lane->slot = track->controls, lane->param = name;
        lanes.push_back(lane);
        track->automation = lanes;
    }
    track->showAutomation = true;
    util::debugf("synth: %s's %s automated (%s lane)\n", track->name.c_str(), name.c_str(), has ? "its" : "a new");
    if (sampler_dialog::host().tracksChanged) sampler_dialog::host().tracksChanged();
    if (sampler_dialog::host().status) sampler_dialog::host().status(name + ": its automation lane is under " + track->name);
}

void SynthDialog::classic() {
    if (std::atomic_load(&track->synth)) util::debugf("synth: %s back to the classic voice\n", track->name.c_str());
    std::atomic_store(&track->synth, PatchPtr());
    showPatch();
    renderClips();
}

bool SynthDialog::choosePreset(const std::string& path) {
    Patch p;
    std::string error;
    if (!load(path, p, error)) {
        ui::msg::warning(this, "Cannot load preset", error);
        return false;
    }
    apply(p, true);
    return true;
}

void SynthDialog::fillPresets(ui::Menu* menu) {
    menu->clear();
    menu->addCheckable("Init (classic)", !track->synth, [this](bool) { classic(); })->tooltip =
        "The classic built-in voice, as projects made before this synth play it";
    menu->addAction("Init", [this] { apply(Patch(), true); })->tooltip = "One saw through an open filter: a start";
    std::vector<Preset> all = presets();
    PatchPtr now = std::atomic_load(&track->synth);
    std::map<std::string, ui::Menu*> menus;
    for (int user = 0; user < 2; user++) {
        bool any = false;
        for (const Preset& pr : all) {
            if (pr.user != (user == 1)) continue;
            if (!any) {
                menu->addSeparator();
                if (user) menu->addSection("Yours");
                any = true;
            }
            std::string key = (user ? "u:" : "s:") + pr.category;
            if (!menus.count(key)) menus[key] = menu->addMenu(pr.category);
            std::string path = pr.path;
            menus[key]->addCheckable(pr.name, now && now->name == pr.name && now->category == pr.category,
                                     [this, path](bool) { choosePreset(path); });
        }
    }
}

void SynthDialog::savePreset() {
    std::string name = page->patch.name == "Init" ? std::string() : page->patch.name;
    if (!ui::getText(this, "Save preset", "Name of the preset:", name) || util::trim(name).empty()) return;
    std::vector<std::string> cats(CATEGORIES.begin(), CATEGORIES.end());
    cats.push_back("User");
    int index = 0;
    for (size_t i = 0; i < cats.size(); i++)
        if (cats[i] == page->patch.category) index = (int)i;
    if (!ui::getItem(this, "Save preset", "Category:", cats, index)) return;
    std::string path, error;
    if (!save(page->patch, name, cats[(size_t)std::clamp(index, 0, (int)cats.size() - 1)], path, error)) {
        ui::msg::warning(this, "Cannot save preset", error);
        return;
    }
    Patch p = page->patch;
    p.name = util::trim(name), p.category = cats[(size_t)std::clamp(index, 0, (int)cats.size() - 1)];
    apply(p, true);
    if (sampler_dialog::host().status) sampler_dialog::host().status("Saved the synth preset " + p.name);
}

void SynthDialog::reload() { showPatch(); }

void SynthDialog::showModulation(bool on) {
    page->setVisible(!on);
    modPanel->setVisible(on);
    for (size_t i = 0; i < pageButtons.size(); i++) pageButtons[i]->setCheckedSilently(!on && (int)i == page->page());
    modView->setCheckedSilently(on);
    (on ? (ui::Widget*)modList : page)->setFocus();
}

void SynthDialog::showPage(int index) {
    page->showPage(index);
    showModulation(false);
}

void SynthDialog::sectionMenu(const std::string& section, Point at) {
    ui::Menu menu;
    const Patch& p = page->patch;
    if (section.rfind("Osc ", 0) == 0) {
        int osc = std::clamp(std::atoi(section.c_str() + 4) - 1, 0, OSCILLATORS - 1);
        menu.addAction("Wavetable from a sound\xe2\x80\xa6", [this, osc] { tableFromSound(osc); });
        menu.addAction("Draw a wavetable\xe2\x80\xa6", [this, osc] { drawTable(osc); });
        if (p.customTables[osc])
            menu.addAction("Remove its wavetable", [this, osc] {
                Patch q = page->patch;
                q.customTables[osc] = nullptr;
                if ((int)q[OSC[osc].wave] == customWave()) q.v[OSC[osc].wave] = SAW;
                apply(q, true);
            });
    } else if (section == "Sample") {
        menu.addAction("Load a sound\xe2\x80\xa6", [this] { loadSample(); });
        if (p.sample)
            menu.addAction("Remove the sound", [this] {
                Patch q = page->patch;
                q.sample = nullptr;
                apply(q, true);
            });
    } else if (section == "Voice") {
        auto choose = [this](const char* title, const char* filter) {
            std::string path = ui::files::openFile(this, title, "", filter);
            if (!path.empty()) loadTuning(path);
        };
        menu.addAction("Load a Scala scale\xe2\x80\xa6", [choose] { choose("Scala scale", "Scala scales (*.scl)"); });
        menu.addAction("Load a keyboard map\xe2\x80\xa6", [choose] { choose("Scala keyboard map", "Keyboard maps (*.kbm)"); });
        if (p.tuning)
            menu.addAction("Equal temperament (no tuning)", [this] {
                Patch q = page->patch;
                q.tuning = nullptr;
                apply(q, true);
            });
    } else if (section.rfind("LFO ", 0) == 0) {
        int lfo = std::clamp(std::atoi(section.c_str() + 4) - 1, 0, LFOS - 1);
        menu.addAction("Draw its shape\xe2\x80\xa6", [this, lfo] { drawLfoShape(lfo); });
    }
    menu.exec(at, this);
}

void SynthDialog::tableFromSound(int osc) {
    ClipPtr clip = sampler_dialog::chooseSample(this);
    if (!clip || !clip->source) return;
    std::vector<float> mono((size_t)clip->source->frames());
    for (size_t i = 0; i < mono.size(); i++) mono[i] = 0.5f * (clip->source->samples[2 * i] + clip->source->samples[2 * i + 1]);
    auto table = std::make_shared<CustomTable>();
    std::string error;
    if (!customTableFromSound(mono, clip->sourceSr, CUSTOM_TABLE_FRAMES, *table, error)) {
        ui::msg::warning(this, "Cannot make a wavetable", clip->name + "\n\n" + error);
        return;
    }
    table->name = util::stem(clip->name);
    Patch q = page->patch;
    q.customTables[osc] = table;
    q.v[OSC[osc].wave] = customWave();
    util::debugf("synth: Osc %d plays a wavetable of %zu frames from %s\n", osc + 1, table->frames.size(), clip->name.c_str());
    apply(q, true);
}

void SynthDialog::drawTable(int osc) {
    // its first and last frame on canvases (the table's own, or a sine into a saw), the frames between morphing
    ui::Dialog d(this, "Draw a wavetable \xe2\x80\x94 Osc " + std::to_string(osc + 1), 720, 520);
    ui::VBox* col = ui::vbox(&d, 12, 8);
    const CustomTable* now = page->patch.customTables[osc].get();
    WaveCanvas* first = d.add<WaveCanvas>();
    WaveCanvas* last = d.add<WaveCanvas>();
    for (int i = 0; i < WAVE_POINTS; i++) {
        double phase = (double)i / WAVE_POINTS;
        first->wave[(size_t)i] = now ? now->frames.front()[(size_t)i * CUSTOM_FRAME_POINTS / WAVE_POINTS]
                                     : (float)std::sin(2 * M_PI * phase);
        last->wave[(size_t)i] = now ? now->frames.back()[(size_t)i * CUSTOM_FRAME_POINTS / WAVE_POINTS] : (float)(1 - 2 * phase);
    }
    col->addWidget(d.add<ui::Label>("First frame"));
    col->addWidget(first, 1);
    col->addWidget(d.add<ui::Label>("Last frame"));
    col->addWidget(last, 1);
    auto row = std::make_unique<ui::HBox>();
    row->addWidget(d.add<ui::Label>("Frames"));
    ui::SpinBox* frames = d.add<ui::SpinBox>();
    frames->setRange(2, MAX_CUSTOM_FRAMES);
    frames->setValue(now ? (double)now->frames.size() : (double)CUSTOM_TABLE_FRAMES);
    row->addWidget(frames);
    row->addStretch(1);
    col->addLayout(std::move(row));
    ui::ButtonBox* buttons = d.add<ui::ButtonBox>(ui::ButtonBox::Ok | ui::ButtonBox::Cancel);
    buttons->accepted.connect([&] { d.accept(); });
    buttons->rejected.connect([&] { d.reject(); });
    col->addWidget(buttons);
    first->setFocus();
    if (d.exec() != ui::Dialog::Accepted) return;
    auto table = std::make_shared<CustomTable>(customTableBetween(first->wave, last->wave, (int)frames->value()));
    table->name = "Drawn";
    Patch q = page->patch;
    q.customTables[osc] = table;
    q.v[OSC[osc].wave] = customWave();
    apply(q, true);
}

void SynthDialog::loadSample() {
    ClipPtr clip = sampler_dialog::chooseSample(this);
    if (!clip) return;
    Patch q = page->patch;
    q.sample = sampleSourceOf(clip);
    if (q[SMP_LEVEL] <= 0) q.v[SMP_LEVEL] = 0.8;  // (heard at once)
    util::debugf("synth: the sample oscillator plays %s\n", clip->name.c_str());
    apply(q, true);
}

bool SynthDialog::loadTuning(const std::string& path) {
    std::string text, error;
    const bool map = util::extension(path) == ".kbm";
    Tuning tuning = page->patch.tuning ? *page->patch.tuning : Tuning();
    if (!util::readFile(path, text)) error = "It can't be read.";
    else if (map ? readKeyboardMap(text, tuning, error) : readScale(text, tuning, error)) {
        // (named by its files: "scale (map)", the one not loaded now kept)
        const size_t cut = tuning.name.find(" (");
        const std::string scale = map ? (tuning.name.empty() ? "Equal" : tuning.name.substr(0, cut)) : util::stem(path);
        const std::string keys = map ? " (" + util::stem(path) + ")" : cut == std::string::npos ? "" : tuning.name.substr(cut);
        tuning.name = scale + keys;
        Patch q = page->patch;
        q.tuning = std::make_shared<const Tuning>(std::move(tuning));
        util::debugf("synth: tuned to %s\n", q.tuning->name.c_str());
        apply(q, true);
        if (sampler_dialog::host().status) sampler_dialog::host().status("The synth plays the tuning " + q.tuning->name);
        return true;
    }
    ui::msg::warning(this, map ? "Cannot load the keyboard map" : "Cannot load the scale", path + "\n\n" + error);
    return false;
}

void SynthDialog::drawLfoShape(int lfo) {
    // its points on a canvas (the LFO's drawing, or the default triangle); OK: the LFO plays it (shape "Drawn")
    ui::Dialog d(this, "Draw a shape \xe2\x80\x94 LFO " + std::to_string(lfo + 1), 720, 420);
    ui::VBox* col = ui::vbox(&d, 12, 8);
    LineShapeCanvas* canvas = d.add<LineShapeCanvas>();
    const LineShape* now = page->patch.lfoShapes[lfo].get();
    canvas->shape = now ? *now : defaultLineShape();
    col->addWidget(d.add<ui::Label>("Drag a point; double-click: add or remove one; drag a segment's middle: its curve; "
                                    "S: smooth"),
                   0);
    col->addWidget(canvas, 1);
    ui::ButtonBox* buttons = d.add<ui::ButtonBox>(ui::ButtonBox::Ok | ui::ButtonBox::Cancel);
    buttons->accepted.connect([&] { d.accept(); });
    buttons->rejected.connect([&] { d.reject(); });
    col->addWidget(buttons);
    canvas->setFocus();
    if (d.exec() != ui::Dialog::Accepted) return;
    Patch q = page->patch;
    q.lfoShapes[lfo] = std::make_shared<const LineShape>(sanitizedLineShape(canvas->shape));
    q.v[LFO_PARAMS[lfo].shape] = LFO_DRAWN;
    util::debugf("synth: LFO %d plays a drawn shape of %zu points\n", lfo + 1, q.lfoShapes[lfo]->points.size());
    apply(q, true);
}

bool SynthDialog::modulateFor(int target, int source) {
    Patch p = page->patch;
    if (!modulateDialog(this, p, target, source)) return false;
    apply(p, true);
    return true;
}

void SynthDialog::renderClips() { sampler_dialog::renderTrackClips(track); }

void SynthDialog::playNote() {
    const sampler_dialog::Host& h = sampler_dialog::host();
    if (!h.engine) return;
    midi_input::playLive(*h.engine, track, 60, 100, 1.0);  // (in real time, as every live note: its sound as it is now)
}

void SynthDialog::done(int result) {
    if (renderTimer_ >= 0) {  // (a change not rendered yet: now)
        ui::App::get().cancelTimer(renderTimer_);
        renderTimer_ = -1;
        renderClips();
    }
    auto it = gWindows.find(track.get());
    if (it != gWindows.end() && it->second == this) gWindows.erase(it);
    ui::Dialog::done(result);
}

SynthDialog* openFor(const Track* track) {
    auto it = gWindows.find(track);
    return it == gWindows.end() ? nullptr : it->second;
}

SynthDialog* openSynth(const TrackPtr& track) {
    if (!track) return nullptr;
    SynthDialog* dialog = openFor(track.get());
    if (!dialog) {
        dialog = new SynthDialog(sampler_dialog::host().window, track);
        gWindows[track.get()] = dialog;
    } else {
        dialog->reload();  // (as the track plays now: a Drawn synth's canvas, or the knobs)
    }
    dialog->open();
    dialog->raiseWindow();
    util::debugf("synth: window of %s open\n", track->name.c_str());
    return dialog;
}

void reloadAll() {
    for (auto& kv : gWindows) kv.second->reload();
}

void closeGone(const Project& project) {
    std::vector<SynthDialog*> gone;
    for (auto& kv : gWindows) {
        const TrackPtr& t = kv.second->track;
        bool builtIn = !t->sampler && !t->padKit && !t->instrument && !t->usesRack && !t->ext.on;
        if (!project.tracks.contains(t) || !builtIn) gone.push_back(kv.second);
    }
    for (SynthDialog* d : gone) d->close();
}

// every synth window closed (the main window is going, and its engine, which their scopes read, with it)
void closeAll() {
    std::vector<SynthDialog*> open;
    for (auto& kv : gWindows) open.push_back(kv.second);
    for (SynthDialog* d : open) d->close();
    gWindows.clear();
    util::debugf("synth: %d window(s) closed with the main window\n", (int)open.size());
}

}  // namespace synth_dialog
