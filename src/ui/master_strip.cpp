// The master lane's controls (master_strip.py).
#include "ui/master_strip.h"

#include "audio/dsp.h"
#include "audio/engine.h"
#include <algorithm>
#include <cmath>

#include "core/util.h"
#include "platform/platform.h"
#include "ui/widgets.h"
#include "ui/lanes.h"
#include "ui/scope_view.h"
#include "ui/theme.h"
#include "ui/toolkit/style.h"

MasterStrip::MasterStrip(audio::Engine& engine_, std::function<void()> openPlugins_)
    : engine(engine_), openPlugins(std::move(openPlugins_)) {
    // THE MASTER ROW (lane_panel.h THE HEADER): M and FX, the meters with the fader across their foot, "Master" at the
    // top right, show / hide its automation lanes and ✕ (hides them). Its loudness, true peak, dB and the update
    // notice are on its right-click menu; the scope (View → Master scope) under the row while shown.
    owned_ = std::make_unique<LaneFrame>(Color(), std::nullopt, lanes::masterHeight());
    frame = owned_.get();
    frame->addStyleClass("master");  // (default.css: LaneFrame.master)
    frame->setColors(ui::style::background(frame->computedStyle()));
    auto* title = frame->add<ui::Label>("Master");
    title->setFont(ui::style::font(frame->computedStyle("title"), theme::uiFont()));
    parts_.name = title;
    loudness = frame->add<LoudnessDisplay>();
    truePeak = frame->add<LoudnessDisplay>();
    showTruePeak(-INFINITY);
    loudnessBar = frame->add<LoudnessBar>();
    muteButton = widgets::toggleButton(frame, "M", "mute", false, [this](bool on) { setMute(on); },
                                       "Mute the master output");
    parts_.buttons[0] = muteButton;
    meter = frame->add<LevelMeter>(engine.channels, level_meter::MASTER_CLIP_DB);  // (warns just under full scale)
    meter->setNumberShown(false);  // (its loudest peak: in its tooltip)
    parts_.meter = meter;
    volume = frame->add<VolumeSlider>(0.0, [this](double db) { setVolume((int)db); });  // (its dB: its tooltip)
    parts_.slider = volume;
    dbLabel = frame->add<DbReading>(volume);
    lanesButton = frame->add<ui::Button>("");
    lanesButton->setStyle(ui::Button::Style::Tool);
    lanesButton->setFocusPolicy(ui::FocusPolicy::None);
    lanesButton->objectName = "automation";
    lanesButton->setToolTip("Show or hide the master's automation lanes (Master - BPM: the tempo)");
    header::setIcon(lanesButton, "automation-toggle", "Auto");
    lanesButton->clicked.connect([this] { setLanesShown(!lanes::tempoLaneShown()); });
    parts_.automation = lanesButton;
    auto* hide = widgets::iconButton(frame, "✕", [this] { setLanesShown(false); }, "Hide the master's automation lanes");
    header::setIcon(hide, "cross", "✕");
    parts_.remove = hide;
    hide->objectName = "remove";
    versionLabel = nullptr;  // (a rolling release: no version number to show)
    notice = frame->add<UpdateNotice>();
    notice->setToolTip(update_notice::noticeTip(nullptr));
    scope = frame->add<ScopeView>(engine);
    parts_.below = scope;  // (under the row while shown: setScopeShown)
    for (ui::Widget* w : std::initializer_list<ui::Widget*>{loudness, truePeak, loudnessBar, dbLabel, notice, scope})
        w->hide();
    frame->fillMenu = [this](ui::Menu& menu) { fillMenu(menu); };
    refreshFx({});
    setVolume(0);
}

void MasterStrip::fillMenu(ui::Menu& menu) {
    menu.addAction("Volume: " + dbLabel->text())->setEnabled(false);
    std::string lufs = loudness->text(), peak = truePeak->text();
    std::replace(lufs.begin(), lufs.end(), '\n', ' ');
    std::replace(peak.begin(), peak.end(), '\n', ' ');
    if (!lufs.empty()) menu.addAction("Loudness: " + lufs + " LUFS")->setEnabled(false);
    menu.addAction("True peak: " + peak)->tooltip = truePeak->toolTip();
    menu.addCheckable("Automation lanes", lanes::tempoLaneShown(), [this](bool on) { setLanesShown(on); });
    const update_notice::Text& news = notice->notice();
    if (!news.plain().empty()) {
        std::string url = news.url;
        ui::Action* update = menu.addAction(news.plain(), [url] { if (!url.empty()) plat::openUrl(url); });
        update->tooltip = notice->toolTip();
        update->setEnabled(!url.empty());
    }
}

void MasterStrip::setLanesShown(bool on) {
    util::debugf("master: automation lanes %s\n", on ? "shown" : "hidden");
    if (showLanes) showLanes(on);
    else lanes::setTempoLaneShown(on);  // (nothing wired: the lanes alone)
}

MasterStrip::~MasterStrip() = default;

std::unique_ptr<ui::Widget> MasterStrip::releaseFrame() { return std::unique_ptr<ui::Widget>(owned_.release()); }

void MasterStrip::showUpdate(const update_check::Result& result) {
    if (result.state == "failed" && updateResult && updateResult->state != "failed") {
        updateFailure = result;  // (offline a while: what was found last stays shown)
    } else {
        updateResult = result;
        updateFailure.reset();
    }
    refreshUpdate();
}

void MasterStrip::refreshUpdate() {
    const update_check::Result* r = updateResult ? &*updateResult : nullptr;
    notice->setNotice(update_notice::noticeText(r));
    notice->setToolTip(update_notice::noticeTip(r, 0, updateFailure ? &*updateFailure : nullptr));
}

void MasterStrip::restyle() {
    frame->setColors(ui::style::background(frame->computedStyle()));  // (LaneFrame.master)
    refreshUpdate();  // (its link's colour)
}

void MasterStrip::refreshFx(const std::vector<SlotPtr>& effects) {
    ui::Button* button = widgets::fxButton(frame, effects, [this] {
        if (openPlugins) openPlugins();
    });
    button->setToolTip(button->toolTip() + "\nMaster effects work on outputs 1/2.");
    if (fx) {
        fx->hide();
        fx->deleteLater();
    }
    fx = button;
    parts_.buttons[2] = button;  // (under M)
    if (placed_) {
        *placed_ = parts_;
        header::apply(frame, parts_);
    } else {
        placed_ = header::place(frame, parts_);  // (the first: once every part is made)
    }
}

project_io::MasterSettings MasterStrip::settings() const {
    project_io::MasterSettings s;
    s.volumeDb = volume->value();
    s.mute = muteButton->isChecked();
    return s;
}

void MasterStrip::apply(const project_io::MasterSettings& s) {
    volume->setValue((int)s.volumeDb);
    muteButton->setChecked(s.mute);
}

void MasterStrip::setScopeShown(bool on) {
    scope->settings.shown = on;
    scope->setVisible(on);
    frame->setFixedHeight(lanes::masterHeight());
    if (placed_) header::apply(frame, *placed_);  // (the scope under the row)
}

void MasterStrip::showTruePeak(double dbtp) {
    truePeak->setText("TP\n" + loudness_display::fmtLufs(dbtp));
    truePeak->setToolTip("True peak in dBTP (ITU-R BS.1770-4: 4× oversampled, so peaks between the samples count),\n"
                         "the loudest since Play. Keep it under −1 dBTP for streaming and lossy files.");
}

void MasterStrip::setMute(bool on) { engine.masterMute = on; }

void MasterStrip::setVolume(int db) { engine.masterGain = dsp::dbToGain(db, config::MIN_DB); }
