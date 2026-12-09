// The redesign's header rows (lane_panel.h THE HEADER; Exbit-Style.svg): where each control of a track's, the
// master's and an automation lane's row goes, their icons (data/icons, copied from the design), and the row menu's
// entries for what the design leaves out of the row (fillMixerMenu).
#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "audio/automation.h"
#include "audio/automation_write.h"
#include "core/util.h"
#include "gfx/svg.h"
#include "ui/lane_panel.h"
#include "ui/record_arm.h"
#include "ui/recording.h"
#include "ui/theme.h"
#include "ui/timeline.h"
#include "ui/toolkit/dialogs.h"
#include "ui/toolkit/style.h"
#include "ui/transport_bar.h"

namespace header {

// the design's sizes, at its 1920 × 1080: rows of 47 px (an automation row's 28), buttons of 16.45 px
int buttonSize() { return theme::metric("--header-button-size", 16); }

// the svg of data/icons/<name>.svg ("" when it can't be read)
std::string iconSvg(const std::string& name) {
    std::string svg;
    if (!util::readFile(transport_bar::iconDir() + "/" + name + ".svg", svg)) {
        util::debugf("header: icon %s.svg missing: a text instead\n", name.c_str());
        svg.clear();
    }
    return svg;
}

// light text (the Exbit skin's white): the icon in the design's own colours (its hollow points stay hollow); a skin
// with dark text: the icon in that colour
bool designColours(Color text) { return text.r + text.g + text.b > 3 * 160; }

// a button's icon, or `fallback` as its text when the icon file is missing
void setIcon(ui::Button* button, const std::string& name, const std::string& fallback) {
    std::string svg = iconSvg(name);
    if (svg.empty()) return button->setText(fallback);
    button->setText("");
    int px = std::max(8, buttonSize() - 3);
    if (designColours(ui::style::foreground(button->computedStyle()))) button->setIcon(renderSvg(svg, px, px));
    else button->setIconSvg(svg, px);
}

// a row's icon (its kind, or automation), as a button's; nothing when the file is missing
ui::Widget* typeIcon(ui::Widget* row, const std::string& name, const std::string& tooltip) {
    auto* icon = row->add<ui::Canvas>();
    icon->setToolTip(tooltip);
    auto cache = std::make_shared<Image>();
    std::string svg = iconSvg(name);
    icon->onPaint = [icon, cache, svg](Painter& p) {
        if (svg.empty()) return;
        auto* frame = dynamic_cast<LaneFrame*>(icon->parent());
        Color tint = frame && frame->textColor() ? *frame->textColor()
                                                 : ui::style::color(icon->computedStyle(), "color", Color(230, 230, 230));
        int px = std::min(icon->width(), icon->height());
        if (cache->width() != px || cache->empty())
            *cache = designColours(tint) ? renderSvg(svg, px, px) : renderSvgTinted(svg, px, px, tint);
        p.drawImage(Point((icon->width() - px) / 2, (icon->height() - px) / 2), *cache);
    };
    return icon;
}

// the parts where Exbit-Style.svg has them (px from the row's top left); a taller row keeps them at its top
void apply(ui::Widget* row, const Parts& parts) {
    {
        const int w = row->width(), h = row->height(), b = buttonSize();
        const int designRowH = 47, iconPx = 17, pad = 5, gap = 4;
        auto put = [](ui::Widget* widget, int x, int y, int width, int height) {
            if (!widget) return;
            widget->setFixedSize(std::max(0, width), std::max(0, height));
            widget->setGeometry(x, y, std::max(0, width), std::max(0, height));
        };
        if (parts.groupBar) put(parts.groupBar, 0, 0, std::max(1, parts.groupBar->minimumSize().x), h);  // (its skin width)
        put(parts.remove, w - pad - b, parts.meter || parts.buttons[0] || parts.wide ? 25 : (h - b) / 2, b, b);
        if (!parts.meter && !parts.buttons[0] && !parts.wide) {  // an automation row: icon, "<Track> - <Parameter>", ✕
            put(parts.icon, 4, (h - 16) / 2, 16, 16);
            if (parts.name) {
                put(parts.name, 24, 0, w - 24 - 2 * pad - b, h);
                static_cast<ui::Label*>(parts.name)->setAlignment(AlignLeft | AlignVCenter);
            }
            return;
        }
        int buttonsX = parts.icon ? 26 : pad, meterX = parts.icon ? 68 : 26;
        put(parts.icon, 4, (std::min(h, designRowH) - iconPx) / 2, iconPx, iconPx);
        for (int k = 0; k < 4; ++k) put(parts.buttons[k], buttonsX + (k % 2) * (b + gap), pad + (k / 2) * (b + gap), b, b);
        put(parts.meter, meterX, pad, 16, 37);           // (two columns of 6 px: the design's 5.75 × 36.6)
        put(parts.slider, meterX - 2, 30, 30, 9);         // (across the meters' foot, its ◀ at the level: 0 dB at the design's x)
        put(parts.automation, w - 2 * (pad + b), 25, b, b);
        put(parts.wide, buttonsX, 25, w - 2 * (pad + b) - gap - buttonsX, b);
        put(parts.below, 0, designRowH + 1, w, std::max(0, h - designRowH - 1));
        if (parts.name) {
            put(parts.name, meterX + 30, 2, w - pad - (meterX + 30), 16);
            static_cast<ui::Label*>(parts.name)->setAlignment(AlignRight | AlignVCenter);
        }
    }
}

// apply() now and on every resize, with the parts the caller may change later (then apply them again)
std::shared_ptr<Parts> place(ui::Widget* row, const Parts& parts) {
    auto shared = std::make_shared<Parts>(parts);
    // (● as a small dot: the glyph filled the 16 px square; tinted as its text, so lit it turns dark)
    for (ui::Widget* w : parts.buttons)
        if (auto* arm = dynamic_cast<ui::Button*>(w))
            if (arm->text() == "●" && !iconSvg("record").empty()) {
                arm->setText("");
                arm->setIconSvg(iconSvg("record"), std::max(6, buttonSize() / 2));
            }
    auto previous = row->onEventFilter;
    row->onEventFilter = [row, shared, previous](ui::Widget* w, const char* what) {
        if (std::string(what) == "resize") apply(row, *shared);
        return previous && previous(w, what);
    };
    apply(row, *shared);
    return shared;
}

}  // namespace header

void LanePanel::fillMixerMenu(ui::Menu& menu, const TrackPtr& track) {
    std::weak_ptr<bool> alive = alive_;
    menu.addSection("Mixer");
    char panText[48];
    std::snprintf(panText, sizeof panText, "Pan… (%s)", automation::controlText(automation::PAN, (track->pan + 1) / 2).c_str());
    menu.addAction(panText, [this, alive, track] {
        if (alive.expired()) return;
        std::string text = std::to_string((int)std::lround(track->pan * 100));
        if (!ui::getText(dialogParent(), "Pan", "Pan of " + track->name + " (-100 left … 0 centre … 100 right):", text))
            return;
        double pan = std::clamp(std::atof(text.c_str()) / 100.0, -1.0, 1.0);
        for (auto& t : targets(track)) t->pan = pan;
        for (auto& t : targets(track)) showMixer(t);
        // (its Pan lane armed, while playing: written there, as the knob did: automation_write.h)
        automation::recorder().move(automation::armedControlLane(*track, automation::PAN), (pan + 1) / 2);
        say("Pan", targets(track).size());
    })->tooltip = "Where the track sits between the speakers (its knob left the row in the redesign)";
    ui::Menu* outs = menu.addMenu("Device outputs");
    for (auto& [first, label] : widgets::outputPairs(channels)) {
        int pair = first;
        outs->addCheckable(label, track->output == pair, [this, alive, track, pair](bool) {
            if (alive.expired()) return;
            track->output = pair;
            if (meters.count(track)) meters[track]->showChannels(lane_panel::trackOutputs(*track));
            showUsedOutputs();  // the master's and its group's meters show the outputs in use
        });
    }
    if (track->kind == Kind::Audio && !track->busOf) {  // its input and monitoring (ui/recording.h)
        ui::Menu* in = menu.addMenu("Input: " + recording::inputName(*track));
        std::string own = recording::inputSetting(*track);
        for (auto& [label, setting] : recording::trackInputChoices(inputs)) {
            std::string chosen = setting;
            in->addCheckable(label, setting == own, [this, alive, track, chosen](bool) {
                if (alive.expired()) return;
                auto ts = targets(track);
                for (auto& t : ts)
                    if (t->kind == Kind::Audio) recording::setInput(*t, chosen);
                say("Input " + recording::inputName(*track), ts.size());
            });
        }
        ui::Menu* hear = menu.addMenu(std::string("Monitoring: ") + record_arm::monitorName(track->monitor));
        for (auto m : {Track::Monitor::Auto, Track::Monitor::In, Track::Monitor::Off})
            hear->addCheckable(record_arm::monitorName(m), track->monitor == m, [this, alive, track, m](bool) {
                if (alive.expired()) return;
                auto ts = targets(track);
                for (auto& t : ts)
                    if (t->kind == Kind::Audio) t->monitor = m;
                say(std::string("Monitoring ") + record_arm::monitorName(m), ts.size());
            });
    }
    std::vector<TrackPtr> returns = project.returns();
    if (!returns.empty() && track->kind != Kind::Return) {  // (its hidden sends button opens their sliders)
        SendsButton* sends = nullptr;
        if (frames.count(track))
            for (auto& c : frames[track]->children())
                if (auto* s = dynamic_cast<SendsButton*>(c.get())) sends = s;
        if (sends) menu.addAction("Sends…", [sends] { sends->showSends(); })->tooltip = sends->toolTip();
    }
    if (track->kind == Kind::Midi && instruments.fill) {
        ui::Menu* instrument = menu.addMenu("Instrument");
        auto fill = instruments.fill;
        instrument->aboutToShow = [fill, track](ui::Menu* m) {
            m->clear();
            fill(*m, track);
        };
    }
    auto shown = loudness.find(track);  // (fed every CPU_REFRESH_MS by the main window)
    if (shown != loudness.end() && shown->second && !shown->second->text().empty()) {
        std::string text = shown->second->text();
        std::replace(text.begin(), text.end(), '\n', ' ');
        menu.addAction("Loudness: " + text + " LUFS")->setEnabled(false);
    }
}
