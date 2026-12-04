// Small two-line LUFS readout (loudness_display.py).
#include "ui/loudness_display.h"

#include <cmath>
#include <algorithm>
#include <cstdio>

#include "ui/theme.h"

namespace loudness_display {

std::string fmtLufs(double value) {
    if (std::isinf(value) || std::isnan(value)) return "–";
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.1f", value);
    return buf;
}

namespace {
size_t codepoints(const std::string& s) {
    size_t n = 0;
    for (unsigned char ch : s)
        if ((ch & 0xC0) != 0x80) ++n;
    return n;
}
std::string rjust(const std::string& s, size_t width) {  // f"{s:>5}"
    size_t n = codepoints(s);
    return n >= width ? s : std::string(width - n, ' ') + s;
}
}  // namespace

std::string text(double shortTerm, double integrated) {
    return "S " + rjust(fmtLufs(shortTerm), 5) + "\nI " + rjust(fmtLufs(integrated), 5);
}

std::string tip(double momentary) {
    return "Loudness in LUFS (EBU R128)\n"
           "S  short-term, last 3 s\n"
           "I  integrated, since Play was pressed\n"
           "M  momentary, last 0.4 s: " + fmtLufs(momentary);
}

int againstTarget(double integrated, double target) {
    if (!std::isfinite(integrated) || integrated < target - 1) return -1;
    return integrated > target + 1 ? 1 : 0;
}

}  // namespace loudness_display

LoudnessDisplay::LoudnessDisplay() {
    objectName = "lufs";  // the skin's numbers font
    setStyleType("LoudnessDisplay");
    setFixedWidth(theme::metric("lufs-width", 62));
    setAlignment(AlignRight | AlignVCenter);
    showValues(-INFINITY, -INFINITY, -INFINITY);
}

void LoudnessDisplay::showValues(double momentary, double shortTerm, double integrated) {
    integrated_ = integrated;
    setText(loudness_display::text(shortTerm, integrated));
    setToolTip(loudness_display::tip(momentary));
}

void LoudnessDisplay::paint(Painter& p) {
    Font f = font();
    Color c = color();
    const std::string& t = text();
    size_t nl = t.find('\n');
    std::string lines[2] = {t.substr(0, nl), nl == std::string::npos ? "" : t.substr(nl + 1)};
    int n = nl == std::string::npos ? 1 : 2;
    float spacing = f.lineSpacing();
    float pitch = std::min(spacing, (float)height() / n);
    float cap = f.ascent() * 0.72f;  // (digits' height)
    float top = (height() - pitch * n) / 2;
    for (int i = 0; i < n; ++i) {
        float baseline = top + i * pitch + (pitch + cap) / 2;
        float x = width() - f.width(lines[i]);
        p.drawText(PointF(std::round(x), std::round(baseline)), lines[i], f, c);
        int verdict = loudness_display::againstTarget(integrated_, target);
        if (i == 1 && !std::isnan(target) && verdict >= 0)  // (the chip: the text keeps its colour, and its contrast)
            p.fillRect(Rect((int)std::round(x) - 6, (int)std::round(baseline - cap), 3, (int)std::round(cap)),
                       theme::c(verdict ? "meter_warn" : "meter_ok"));
    }
}

LoudnessBar::LoudnessBar() {
    setStyleType("LoudnessBar");
    setFixedHeight(theme::metric("lufs-bar-height", 4));
    setSizePolicy(ui::SizePolicy::Expanding, ui::SizePolicy::Fixed);
    setToolTip("Short-term loudness (LUFS, last 3 s); the line: the target (Options → Loudness target)");
}

void LoudnessBar::showValue(double s, double t) {
    bool moved = xOf(s) != xOf(shortTerm) || t != target;
    shortTerm = s;
    target = t;
    if (moved) update();
}

int LoudnessBar::xOf(double lufs) const {
    if (!std::isfinite(lufs)) return 0;
    return (int)std::lround(std::clamp((lufs + 36) / 36, 0.0, 1.0) * width());
}

void LoudnessBar::paint(Painter& p) {
    int h = height(), mark = std::min(xOf(target), width() - 2), now = xOf(shortTerm);
    p.fillRect(Rect(0, 0, width(), h), theme::c("meter_bg"));
    p.fillRect(Rect(0, 0, std::min(now, mark), h), theme::c("meter_ok"));
    if (now > mark) p.fillRect(Rect(mark, 0, now - mark, h), theme::c("meter_warn"));
    p.fillRect(Rect(mark, 0, 2, h), theme::c("window_text"));
}
