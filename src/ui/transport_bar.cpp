// The title bar (transport_bar.h).
#include "ui/transport_bar.h"

#include "audio/midi_effects.h"

#include <cmath>
#include <cstdio>
#include <map>
#include <tuple>

#include "config.h"
#include "core/util.h"
#include "gfx/svg.h"
#include "platform/platform.h"
#include "ui/commands.h"
#include "ui/formatting.h"
#include "ui/metronome_turn.h"
#include "ui/scope_view.h"
#include "ui/theme.h"
#include "ui/toolkit/style.h"
#include "ui/track_dialogs.h"
#include "ui/widgets.h"

// ============================================================================================
// TransportAction (QAction)
// ============================================================================================

TransportAction::TransportAction(ui::Button* button_, const std::string& text_) : button(button_), text(text_) {
    button->toggled.connect([this](bool on) { toggled.emit(on); });
    button->clicked.connect([this] { triggered.emit(); });
}

TransportAction::~TransportAction() = default;

void TransportAction::setText(const std::string& t) {
    text = t;
    if (iconText.empty() && !dynamic_cast<IconButton*>(button)) button->setText(t);
}

void TransportAction::setIconText(const std::string& t) {
    iconText = t;
    if (!dynamic_cast<IconButton*>(button)) button->setText(t.empty() ? text : t);
}

void TransportAction::setShortcut(const std::string& keys, ui::ShortcutScope scope) {
    seq_ = ui::KeySequence::parse(keys);
    scope_ = scope;
    shortcut_ = std::make_unique<ui::Shortcut>(shortcutOwner ? shortcutOwner : button, seq_, [this] { trigger(); }, scope_);
    shortcut_->active = [this] { return button->isEnabled(); };
}

void TransportAction::setShortcutContext(ui::ShortcutScope scope) {
    scope_ = scope;
    if (shortcut_) shortcut_->scope = scope;
}

void TransportAction::trigger() {
    if (!button->isEnabled()) return;
    if (button->isCheckable()) button->setChecked(!button->isChecked());  // (toggled)
    triggered.emit();
}

KeyAction::KeyAction(ui::Widget* owner, const std::string& keys, ui::ShortcutScope scope) {
    seq_ = ui::KeySequence::parse(keys);
    shortcut_ = std::make_unique<ui::Shortcut>(owner, seq_, [this] { trigger(); }, scope);
}

// ============================================================================================
// icons
// ============================================================================================

namespace transport_bar {

std::string iconFolder;

std::string iconDir() { return iconFolder.empty() ? plat::dataDir() + "/icons" : iconFolder; }

const Image& tinted(const std::string& name, Color color, int px) {
    // (icon, colour, px) -> image, or an empty one if its file is missing
    static std::map<std::tuple<std::string, uint32_t, int>, Image> cache;
    static std::map<std::string, std::string> texts;  // file contents ("" = missing)
    auto key = std::make_tuple(name, color.premul(), px);
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    auto t = texts.find(name);
    if (t == texts.end()) {
        std::string svg;
        if (!util::readFile(iconDir() + "/" + name + ".svg", svg)) svg.clear();
        t = texts.emplace(name, svg).first;
    }
    Image img = t->second.empty() ? Image() : renderSvgTinted(t->second, px, px, color);
    return cache.emplace(key, img).first->second;
}

// the ink box of a text in a font, from the pen on the baseline at (0, 0); empty when it draws nothing
static RectF inkBox(const std::string& text, const Font& font) {
    std::vector<Font::Run> runs;
    font.layout(text, 0, runs);
    float left = 1e9f, top = 1e9f, right = -1e9f, bottom = -1e9f;
    for (const Font::Run& run : runs) {
        if (!run.glyph || run.glyph->w <= 0 || run.glyph->h <= 0) continue;
        float x = std::floor(run.x) + run.glyph->left, y = (float)run.glyph->top;
        left = std::min(left, x), top = std::min(top, y);
        right = std::max(right, x + run.glyph->w), bottom = std::max(bottom, y + run.glyph->h);
    }
    return right < left ? RectF() : RectF(left, top, right - left, bottom - top);
}

// a stand-in glyph scaled by its ink to px and centred by its ink (transport_bar.h)
void drawFittedGlyph(Painter& p, const Rect& box, const std::string& glyph, Font font, Color color, int px) {
    RectF ink = inkBox(glyph, font);
    if (ink.w <= 0 || ink.h <= 0) {  // (nothing measured: as large as the icons were, by the font's own box)
        p.drawText(RectF(box), AlignCenter, glyph, font.withPixelSize(font.pixelSize() * 1.7f), color);
        return;
    }
    font = font.withPixelSize(font.pixelSize() * px / std::max(ink.w, ink.h));
    ink = inkBox(glyph, font);  // (measured again at that size: hinting moves the edges a little)
    util::debugf("transport: glyph %s fitted to %d px (ink %.0fx%.0f)", glyph.c_str(), px, ink.w, ink.h);
    p.drawText(PointF(std::round(box.x + (box.w - ink.w) / 2 - ink.x), std::round(box.y + (box.h - ink.h) / 2 - ink.y)),
               glyph, font, color);
}

}  // namespace transport_bar

IconButton::IconButton(const std::string& icon, const std::string& glyph) : icon_(icon), glyph_(glyph) {
    setStyle(ui::Button::Style::Tool);
    setStyleType("IconButton");
    objectName = icon;  // (#play, #menu…: each its own colour and size in the skins)
    int px = theme::metric("transport-button-size", config::TRANSPORT_BUTTON_PX);
    setFixedSize(px, px);
}

void IconButton::setIcon(const std::string& icon, const std::string& glyph) {
    icon_ = icon;
    glyph_ = glyph;
    update();
}

// the skin's button, then its icon in the middle (::icon's color and width)
void IconButton::paint(Painter& p) {
    ui::Button::paint(p);  // the skin's button only (it has no text)
    const css::Style& iconStyle = computedStyle("icon");
    Color color = ui::style::foreground(iconStyle);
    int px = std::max(1, ui::style::px(iconStyle, "width", theme::metric("transport-icon-size", config::TRANSPORT_ICON_PX)));
    const Image& img = transport_bar::tinted(icon_, color, px);
    if (!img.empty()) {
        p.drawImage(Point((width() - px) / 2, (height() - px) / 2), img);
    } else {
        transport_bar::drawFittedGlyph(p, rect(), glyph_, font(), color, px);
    }
}

// ============================================================================================
// the title bar's places, texts and fields
// ============================================================================================

namespace transport_bar {

// three groups, each element PADDING after the one before (bpm and tap: one control), the right group ending PADDING
// before the right edge; widths from Exbit-Style.svg, rounded; icons in ROW_HEIGHT squares
std::vector<Place> evenPlaces() {
    struct Item { const char* name; double width; bool joined; };
    const double y = (DESIGN_HEIGHT - ROW_HEIGHT) / 2, R = ROW_HEIGHT;
    std::vector<Place> places;
    // (a group from `x` rightwards; a joined item sits against the one before it)
    auto leftToRight = [&](double x, std::initializer_list<Item> items) {
        for (const Item& item : items) {
            if (item.joined) x -= PADDING;
            places.push_back({item.name, x, y, item.width, R, false});
            x += item.width + PADDING;
        }
    };
    leftToRight(PADDING, {{"menu", R, false}, {"options", R, false}, {"view", R, false}, {"draw", R, false}});
    leftToRight(TRANSPORT_START + PADDING,
                {{"play", R, false}, {"record", R, false}, {"stop", R, false}, {"metronome", R, false},
                 {"signature", 31, false}, {"bpm", 53, false}, {"tap", 22, true}, {"position", 51, false},
                 {"time", 71, false}});  // (time: "00:00:000" at 12 px in the system font + PADDING each side)
    std::vector<Place> right;  // (from the right edge leftwards, then put in their left-to-right order)
    double x = DESIGN_WIDTH - PADDING;
    for (const Item& item : {Item{"close", R, false}, Item{"maximise", R, false}, Item{"minimise", R, false},
                             Item{"cpu", 164, false}, Item{"waveform", 50, false}, Item{"spectrum", 72, false}}) {
        x -= item.width;
        right.insert(right.begin(), Place{item.name, x, y, item.width, R, true});
        x -= PADDING;
    }
    places.insert(places.end(), right.begin(), right.end());
    return places;
}

const std::vector<Place> PLACES = evenPlaces();

// (rounded to whole pixels; the right group keeps its distance from the right edge)
Rect placeAt(const Place& place, int width) {
    int x = place.fromRight ? width - (int)std::lround(DESIGN_WIDTH - place.x) : (int)std::lround(place.x);
    return Rect(x, (int)std::lround(place.y), (int)std::lround(place.w), (int)std::lround(place.h));
}

// mm:ss:mmm
std::string clockText(double seconds) {
    long long ms = std::llround(std::max(0.0, seconds) * 1000);
    char buf[32];
    std::snprintf(buf, sizeof buf, "%02lld:%02lld:%03lld", ms / 60000, ms / 1000 % 60, ms % 1000);
    return buf;
}

// bar . beat . part
std::string positionText(double seconds, const Timing& timing) {
    int bar = 1, beat = 1, part = 1;
    timing.position(std::max(0.0, seconds), bar, beat, part);
    return std::to_string(bar) + " . " + std::to_string(beat) + " . " + std::to_string(part);
}

}  // namespace transport_bar

TitleField::TitleField(const std::string& name, const std::string& tip) {
    setStyleType("TitleField");
    objectName = name;
    setToolTip(tip);
    setFocusPolicy(ui::FocusPolicy::None);
}

void TitleField::setParts(const std::vector<std::string>& texts) {
    if (texts == parts) return;
    parts = texts;
    update();
}

// which of its parts is under p (two: the left or right half)
int TitleField::partAt(Point p) const { return parts.size() > 1 && p.x >= width() / 2 ? 1 : 0; }

// its box; one text (left-aligned after padding-left, or centred), or two halves with ::divider between
void TitleField::paint(Painter& p) {
    const css::Style& st = computedStyle();
    ui::style::box(p, rect(), st);
    Color color = ui::style::foreground(st);
    int count = std::max(1, (int)parts.size());
    int dividerW = count > 1 ? std::max(0, ui::style::px(computedStyle("divider"), "width", 2)) : 0;
    int partW = (width() - dividerW) / count;
    if (dividerW) p.fillRect(Rect(partW, 0, width() - 2 * partW, height()), ui::style::color(computedStyle("divider"), "background-color"));
    int padding = count > 1 ? 0 : ui::style::px(st, "padding-left", 0);
    for (int i = 0; i < (int)parts.size(); i++) {
        Rect box(i * (width() - partW) + padding, 0, partW - padding, height());
        Font f = ui::style::font(st, theme::uiFont());
        float textW = f.width(parts[i]);
        if (textW > box.w - 1) f = f.withPixelSize(f.pixelSize() * (box.w - 1) / textW);  // (a wider font: shrunk to fit)
        int align = (count > 1 || padding == 0 ? AlignHCenter : AlignLeft) | AlignVCenter;
        ui::style::text(p, box, align, parts[i], f, color);
    }
}

bool TitleField::mousePress(ui::MouseEvent& e) {
    if (e.button == plat::LeftButton && edit) edit(partAt(e.pos));
    return true;
}

bool TitleField::wheel(ui::WheelEvent& e) {
    if (!stepped || e.dy == 0) return false;
    stepped(partAt(e.pos), e.dy > 0 ? 1 : -1);
    return true;
}

TitleCpu::TitleCpu() {
    setStyleType("TitleCpu");
    objectName = "cpu";
    setToolTip("The audio thread's load: no audio running");
}

void TitleCpu::show(double current, double average, int late, bool running) {
    char tip[160];
    if (running)
        std::snprintf(tip, sizeof tip, "The audio thread's load: %.0f %% now, %.0f %% on average; %d late buffer%s since Play",
                      current * 100, average * 100, late, late == 1 ? "" : "s");
    setToolTip(running ? tip : "The audio thread's load: no audio running");
    double shown = running ? std::clamp(average, 0.0, 1.0) : 0;
    if (shown == load) return;
    load = shown;
    update();
}

// "CPU %", then the bar (as tall as ::track's height, rounded, from its margin-left) filled as far as the load
void TitleCpu::paint(Painter& p) {
    const css::Style& st = computedStyle();
    Font f = ui::style::font(st, theme::uiFont());
    std::string label = "CPU %";
    int gap = std::max(0, ui::style::px(st, "column-gap", 4));
    const css::Style& track = computedStyle("track");
    int left = std::max(1, ui::style::px(track, "margin-left", (int)std::ceil(f.width(label)) + gap));
    float labelRoom = (float)std::max(1, left - gap);
    if (f.width(label) > labelRoom) f = f.withPixelSize(f.pixelSize() * labelRoom / f.width(label));  // (a wider font: shrunk)
    ui::style::text(p, Rect(0, 0, left, height()), AlignLeft | AlignVCenter, label, f, ui::style::foreground(st));
    int barH = std::max(1, ui::style::px(track, "height", 7));
    RectF room((float)left, (height() - barH) / 2.0f, (float)std::max(0, width() - left), (float)barH);
    p.fillRoundedRect(room, barH / 2.0f, ui::style::color(track, "background-color", theme::c("base")));
    if (load > 0)
        p.fillRoundedRect(RectF(room.x, room.y, std::max((float)barH, (float)(room.w * load)), room.h), barH / 2.0f,
                          ui::style::color(computedStyle("bar"), "background-color", theme::c("button_text")));
}

// ============================================================================================
// TransportBar
// ============================================================================================

namespace {
std::string g(double v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%g", v);
    return buf;
}
}  // namespace

TransportBar::TransportBar() {
    objectName = "Transport";
    setStyleType("Transport");
    // ≡ ⚙ 👁: their menus (the main window's) under them; ✎ the draw tool
    menuAction = iconButton("Menu", "menu", "≡");
    menuAction->setToolTip("The main menu: File, Edit, Playback, Help");
    optionsAction = iconButton("Options", "options", "⚙");
    optionsAction->setToolTip("Options: audio, MIDI, skins, window frames…");
    viewAction = iconButton("View", "view", "👁");
    viewAction->setToolTip("View: the Explorer, the lanes, the command palette…");
    for (int i = 0; i < 3; i++) {
        TransportAction* a = i == 0 ? menuAction.get() : i == 1 ? optionsAction.get() : viewAction.get();
        a->triggered.connect([this, i, a] {
            if (!menus[i]) return;
            Point g = a->button->mapToGlobal(Point(0, 0));
            menus[i]->execBelow(Rect(g.x, g.y, a->button->width(), a->button->height()), a->button);
        });
    }
    drawAction = iconButton("Draw tool", "draw", "✎");
    drawAction->setCheckable(true);
    drawAction->setToolTip("The draw tool: a click on an empty spot of a MIDI track makes a clip there, on an "
                           "automation lane a point (as a double-click does)");
    playAction = iconButton("Play", "play", "▶");
    playAction->setShortcut("Space");
    playAction->setToolTip("Play (Space), from the selection cursor");
    recordAction = iconButton("Rec", "record", "●");
    recordAction->setShortcut("R");
    recordAction->setToolTip("Record (R) onto the selected audio track, from the selection cursor; again to "
                             "stop. Right-click for the input and a count-in");
    recordButton = static_cast<IconButton*>(recordAction->button);
    recordButton->setProperty("toggle", "record");  // red while recording
    stopAction = iconButton("Stop", "stop", "■");
    stopAction->setToolTip("Stop, the playhead back to the selection cursor");
    for (auto* action : {playAction.get(), stopAction.get()})  // also from the plugins (FX) windows
        action->setShortcutContext(ui::ShortcutScope::ApplicationWide);
    playButton = static_cast<IconButton*>(playAction->button);
    metronome = add<MetronomeToggle>();
    // the window's own buttons (shown while it has Exbit's frame)
    minimiseAction = iconButton("Minimise", "minimise", "_");
    maximiseAction = iconButton("Maximise", "maximise", "□");
    closeAction = iconButton("Close", "close", "✕");
    minimiseAction->triggered.connect([this] { window()->minimizeWindow(); });
    maximiseAction->triggered.connect([this] { window()->setWindowMaximized(!window()->isWindowMaximized()); });
    closeAction->triggered.connect([this] { window()->close(); });  // (as the window manager's ✕: it asks first)

    // hidden: their actions and keys stay (≡ → Playback has them)
    addFileAction = hiddenButton("Add file…");
    addFileAction->setToolTip("Add audio or MIDI files (Ctrl+I)");
    addFileAction->setShortcut("Ctrl+I");
    addAudioTrackAction = hiddenButton("Audio track");
    addAudioTrackAction->setShortcut("Ctrl+T");
    addMidiTrackAction = hiddenButton("MIDI track");
    addMidiTrackAction->setShortcut("Ctrl+Shift+T");
    addReturnTrackAction = hiddenButton("Return track");
    addReturnTrackAction->setShortcut("Ctrl+Alt+T");
    startAction = hiddenButton("Back to the start");
    startAction->setShortcut("Home", ui::ShortcutScope::ApplicationWide);
    loopAction = hiddenButton("Loop");
    loopAction->setCheckable(true);
    loopAction->setShortcut("L");
    followAction = hiddenButton("Follow the playhead");
    followAction->setCheckable(true);
    followAction->setCheckedSilently(true);
    followAction->setShortcut("F");
    keysAction = hiddenButton("Computer keyboard");
    keysAction->setCheckable(true);
    keysAction->setShortcut("Ctrl+K", ui::ShortcutScope::ApplicationWide);  // (from the MIDI editor too)
    captureAction = hiddenButton("Capture");
    captureAction->setShortcut("Ctrl+Alt+R", ui::ShortcutScope::ApplicationWide);
    buildTimingControls();
    showWindowButtons();
}

TransportBar::~TransportBar() = default;

// a button never shown: the action's keys and menu entry are what is left of it
std::unique_ptr<TransportAction> TransportBar::hiddenButton(const std::string& text) {
    auto* b = add<ui::Button>(text);
    b->hide();
    auto action = std::make_unique<TransportAction>(b, text);
    action->shortcutOwner = this;  // (its shortcut works while the button is hidden)
    return action;
}

std::unique_ptr<TransportAction> TransportBar::iconButton(const std::string& text, const std::string& icon,
                                                          const std::string& glyph) {
    auto* b = add<IconButton>(icon, glyph);
    b->setProperty("autoRaise", "true");
    b->setFocusPolicy(ui::FocusPolicy::None);
    auto action = std::make_unique<TransportAction>(b, text);
    action->shortcutOwner = this;
    return action;
}

void TransportBar::buildTimingControls() {
    // (hidden) the boxes the main window listens to; the fields below set them
    bpmBox = add<ui::SpinBox>();
    bpmBox->setRange(config::MIN_BPM, config::MAX_BPM);
    bpmBox->setDecimals(2);
    bpmBox->setKeyboardTracking(false);
    signatureBox = add<ui::SpinBox>();
    signatureBox->setRange(1, config::MAX_BEATS_PER_BAR);
    unitBox = add<ui::ComboBox>();
    for (int den : {1, 2, 4, 8, 16, 32}) unitBox->addItem(std::to_string(den), den);
    unitBox->setCurrentIndexSilently(unitBox->findData(4));
    for (ui::Widget* w : std::initializer_list<ui::Widget*>{bpmBox, signatureBox, unitBox}) w->hide();
    metronomeAction = hiddenButton("Metronome");
    metronomeButton = metronomeAction->button;
    metronomeAction->setCheckable(true);
    metronomeAction->setShortcut("Ctrl+M");
    metronomeButton->toggled.connect([this](bool on) { metronome->setOn(on); });
    metronome->toggled = [this] { metronomeAction->trigger(); };
    metronome->rightClicked = [this](ui::MouseEvent& e) { metronomeButton->rightClicked.emit(e); };
    signatureField = add<TitleField>("signature", "Time signature: beats per bar │ the note a beat is. Click to type "
                                                  "it (7/8, 6/8, 3/4…); the wheel changes the number under it");
    signatureField->stepped = [this](int part, int step) {
        if (part == 0) signatureBox->setValue(signatureBox->value() + step);
        else unitBox->setCurrentIndex(std::clamp(unitBox->currentIndex() + step, 0, unitBox->count() - 1));
    };
    signatureField->edit = [this](int) { askSignature(); };
    bpmField = add<TitleField>("bpm", "Tempo in beats (quarter notes) per minute. Click to type it; the wheel changes it "
                                      "by 1");
    bpmField->stepped = [this](int, int step) { bpmBox->setValue(std::round(bpmBox->value()) + step); };
    bpmField->edit = [this](int) { askTempo(); };
    // Tap counts on the button's press (the moment of the tap), not its click; T presses it too
    tapButton = add<ui::Button>("TAP");
    tapButton->objectName = "tap";
    tapButton->setFocusPolicy(ui::FocusPolicy::None);
    tapButton->setToolTip("Tap tempo (T): click in time with the music, at least twice; the BPM follows "
                          "the average of your last " + std::to_string(config::TAP_COUNT) + " taps. A pause of " +
                          g(config::TAP_RESET_S) + " s starts over");
    tapShortcut_ = std::make_unique<ui::Shortcut>(this, ui::KeySequence::parse("T"), [this] {
        tapButton->pressed.emit();  // (a tap counts when pressed)
        tapButton->released.emit();
        tapButton->clicked.emit();
    });
    positionField = add<TitleField>("position", "Where the playhead is: bar . beat . part");
    timeField = add<TitleField>("time", "Where the playhead is: minutes : seconds : milliseconds");
    titleLabel = add<ui::Label>();
    titleLabel->objectName = "title";
    titleLabel->setAlignment(AlignCenter);
    titleLabel->setElide(true);
    titleLabel->setText("Exbit - " + projectName_);
    cpu = add<TitleCpu>();
    beatsAction = hiddenButton("Bars and beats");
    beatsAction->setCheckable(true);
    beatsAction->setShortcut("B");
    beatsAction->setToolTip("Edit in bars and beats (B): bar ruler and grid, clicks snap to the grid "
                            "(hold Alt to place freely). Off: minutes and seconds");
    thirdsAction = hiddenButton("Triplets (thirds)");
    thirdsAction->setCheckable(true);
    thirdsAction->setShortcut("3");
    for (auto [name, keys] : {std::pair<const char*, const char*>{"finer", "Ctrl+1"}, {"coarser", "Ctrl+2"},
                              {"snap", "Ctrl+4"}, {"fixed", "Ctrl+5"}})  // (from the MIDI editor too)
        gridActions[name] = std::make_unique<KeyAction>(this, keys, ui::ShortcutScope::ApplicationWide);
}

void TransportBar::fillPlaybackMenu(ui::Menu& menu) {
    menu.clear();
    auto addAction = [&menu](TransportAction* a) {
        ui::Action* item = menu.addAction(a->text, [a] { a->trigger(); }, a->shortcut().text());
        item->checkable = a->isCheckable();
        item->checked = a->isChecked();
        item->setEnabled(a->isEnabled());
    };
    auto rightClick = [](ui::Button* b) {
        return [b] {
            ui::MouseEvent e;
            e.button = plat::RightButton;
            b->rightClicked.emit(e);  // (its right-click: the main window opens the settings)
        };
    };
    for (TransportAction* a : {startAction.get(), loopAction.get(), followAction.get()}) addAction(a);
    menu.addAction("Recording settings…", rightClick(recordButton));
    menu.addSeparator();
    addAction(metronomeAction.get());
    menu.addAction("Metronome sounds…", rightClick(metronomeButton));
    menu.addAction("Tempo…", [this] { askTempo(); });
    menu.addAction("Time signature…", [this] { askSignature(); });
    menu.addSeparator();
    addAction(beatsAction.get());
    addAction(thirdsAction.get());
    if (timing_) {
        ui::Menu* grid = menu.addMenu("Grid");
        transport_bar::fillGridMenu(*grid, *timing_, [this](const GridChange& c) { if (onGridChange) onGridChange(c); });
        menu.actions().back()->setEnabled(timing_->beats);
    }
    menu.addSeparator();
    std::pair<const std::string*, std::function<void(ui::Menu&)>*> songMenus[] = {
        {&keyText, &fillKeyMenu}, {&swingText, &fillSwingMenu}, {&syncText, &fillSyncMenu}};
    for (auto& [title, fill] : songMenus)
        if (*fill) (*fill)(*menu.addMenu(*title));
}

void TransportBar::askTempo() {
    double bpm = bpmBox->value();
    if (track_dialogs::getDouble(window(), "Tempo", "Beats (quarter notes) per minute:", bpm, bpmBox->minimum(),
                                 bpmBox->maximum(), 2))
        bpmBox->setValue(bpm);
}

void TransportBar::askSignature() {
    std::string text = std::to_string(signatureBox->intValue()) + "/" + unitBox->currentText();
    if (!track_dialogs::getText(window(), "Time signature", "Beats per bar / the note a beat is (7/8, 6/8, 3/4…):", text))
        return;
    TimeSig sig{signatureBox->intValue(), unitBox->currentDataInt(4)};  // (not one: as it was)
    if (!TimeSig::parse(text, sig)) util::debugf("transport: time signature \"%s\" read as %s\n", text.c_str(), sig.text().c_str());
    unitBox->setCurrentIndex(unitBox->findData(sig.den));
    signatureBox->setValue(sig.num);
}

namespace transport_bar {

void fillGridMenu(ui::Menu& menu, const Timing& timing, const std::function<void(const GridChange&)>& choose) {
    static int groupIds = 1000;
    int group = ++groupIds;
    auto fixed = timing.fixedStep();  // (the step in use, thirds counted)
    ui::Action* zoom = menu.addAction("Follows the zoom", [choose] { choose({GridChange::Grid, 0.0, true}); }, "Ctrl+5");
    zoom->checkable = true;
    zoom->checked = !fixed;
    zoom->group = group;
    Timing probe = timing;
    for (const Frac& step : timing::fixedSteps(timing.thirds)) {
        probe.grid = step.value();
        double value = step.value();
        ui::Action* a = menu.addAction(probe.gridName(), [choose, value] { choose({GridChange::Grid, value, true}); });
        a->checkable = true;
        a->checked = fixed && probe.fixedStep() == fixed;
        a->group = group;
    }
    menu.addSeparator();
    bool on = timing.snapOn;
    ui::Action* snap = menu.addAction("Snap to the grid", [choose, on] { choose({GridChange::Snap, 0.0, !on}); }, "Ctrl+4");
    snap->checkable = true;
    snap->checked = on;
    menu.addAction("Finer", [choose] { choose({GridChange::Finer, 0.0, true}); }, "Ctrl+1");
    menu.addAction("Coarser", [choose] { choose({GridChange::Coarser, 0.0, true}); }, "Ctrl+2");
    menu.addSeparator();
    bool follows = timing.automationFollows;
    ui::Action* follow = menu.addAction("Automation follows clips", [choose, follows] {
        choose({GridChange::Follow, 0.0, !follows});
    });
    follow->checkable = true;
    follow->checked = follows;
}

}  // namespace transport_bar

void TransportBar::registerCommands(commands::Registry& r) {
    // (ids: English, never translated — keymaps keep them)
    std::pair<TransportAction*, const char*> actions[] = {
        {addFileAction.get(), "Add file…"},        {addAudioTrackAction.get(), "Add an audio track"},
        {addMidiTrackAction.get(), "Add a MIDI track"}, {addReturnTrackAction.get(), "Add a return track"},
        {playAction.get(), "Play"},                {recordAction.get(), "Record"},
        {stopAction.get(), "Stop"},                {drawAction.get(), "Draw tool"},
        {startAction.get(), "Back to the start"},  {loopAction.get(), "Loop"},
        {followAction.get(), "Follow the playhead"}, {keysAction.get(), "Computer keyboard"},
        {captureAction.get(), "Capture"},          {metronomeAction.get(), "Metronome"},
        {beatsAction.get(), "Bars and beats"},     {thirdsAction.get(), "Triplets (thirds)"},
    };
    for (auto& [a, name] : actions) {
        commands::KeyCommand c;
        c.id = std::string("Transport/") + name;
        c.name = name;
        if (!a->shortcut().empty()) c.defaults.push_back(a->shortcut());
        c.run = [a] { a->trigger(); };
        c.active = [a] { return a->isEnabled(); };
        c.owner = this;  // (as its own shortcut: it works while the button is hidden too)
        c.scope = a->shortcutScope();
        c.shown = [a](const ui::KeySequence& k) { a->showShortcut(k); };
        r.add(std::move(c));
    }
    std::pair<const char*, const char*> grid[] = {{"finer", "Grid/Finer"}, {"coarser", "Grid/Coarser"},
                                                  {"snap", "Grid/Snap on or off"}, {"fixed", "Grid/Fixed or following the zoom"}};
    for (auto& [key, id] : grid) {
        auto it = gridActions.find(key);
        if (it == gridActions.end()) continue;
        KeyAction* a = it->second.get();
        commands::KeyCommand c;
        c.id = id;
        c.name = std::string(id).substr(5);
        c.defaults = {a->shortcut()};
        c.run = [a] { a->trigger(); };
        c.owner = this;
        c.scope = ui::ShortcutScope::ApplicationWide;  // (from the MIDI editor too)
        c.shown = [a](const ui::KeySequence& k) { a->showShortcut(k); };
        r.add(std::move(c));
    }
    commands::KeyCommand tap;
    tap.id = "Transport/Tap tempo";
    tap.name = "Tap tempo";
    tap.defaults = {ui::KeySequence::parse("T")};
    tap.run = [this] {
        tapButton->pressed.emit();  // (a tap counts when pressed)
        tapButton->released.emit();
        tapButton->clicked.emit();
    };
    tap.owner = this;
    tap.shown = [this](const ui::KeySequence&) { tapShortcut_.reset(); };
    r.add(std::move(tap));
}

void TransportBar::showTiming(const Timing& timing) {
    timing_ = &timing;
    bpmBox->setValueSilently(timing.bpm);
    signatureBox->setValueSilently(timing.beatsPerBar);
    unitBox->setCurrentIndexSilently(std::max(0, unitBox->findData(timing.beatUnit)));
    beatsAction->setCheckedSilently(timing.beats);
    thirdsAction->setCheckedSilently(timing.thirds);
    loopAction->setCheckedSilently(timing.looping);
    thirdsAction->setEnabled(timing.beats);
    signatureField->setParts({std::to_string(timing.beatsPerBar), std::to_string(timing.beatUnit)});
    char bpm[32];
    std::snprintf(bpm, sizeof bpm, "%s BPM", g(std::round(timing.bpm * 100) / 100).c_str());
    bpmField->setParts({bpm});
    keyText = timing.scale.empty() ? "Key"
                                   : std::string("Key: ") + midi_effects::KEYS[((timing.key % 12) + 12) % 12] + " " +
                                         (timing.scale == "Major" ? "major" : timing.scale == "Minor" ? "minor" : timing.scale);
    char swing[48];
    std::snprintf(swing, sizeof swing, "Swing %g %%%s", std::round(timing.swing * 10) / 10, timing.swingGrid ? "" : " 8ths");
    swingText = timing.swing > 0 ? swing : "Swing";
}

void TransportBar::setRecording(bool on) {
    recordAction->setCheckable(true);
    recordAction->setCheckedSilently(on);
    recordAction->setCheckable(on);  // (not checkable otherwise: a click only asks to record)
}

void TransportBar::setPlaying(bool playing) {
    playing_ = playing;
    if (!playing) metronome->stopped();
    playAction->setText(playing ? "Pause" : "Play");
    playAction->setToolTip(playing ? "Pause (Space)" : "Play (Space), from the selection cursor");
    if (playing) playButton->setIcon("pause", "⏸");
    else playButton->setIcon("play", "▶");
}

void TransportBar::setTime(double seconds, const Timing& timing) {
    positionField->setParts({transport_bar::positionText(seconds, timing)});
    timeField->setParts({transport_bar::clockText(seconds)});
    metronome->setOn(metronomeAction->isChecked());
    if (playing_) metronome->follow(seconds, timing, ui::App::get().now());
}

void TransportBar::setTitleText(const std::string& projectName) {
    projectName_ = projectName;
    message_ = "?";  // (shown afresh)
    showMessage("", kept_);
}

void TransportBar::showMessage(const std::string& message, const std::string& kept) {
    if (message == message_ && kept == kept_) return;
    message_ = message;
    kept_ = kept;
    std::string title = "Exbit - " + projectName_;
    titleLabel->setText(message.empty() ? title : message);
    titleLabel->setToolTip(message.empty() ? (kept.empty() ? title : title + "\n" + kept) : message);
    arrange();
}

void TransportBar::showWindowButtons() {
    ui::Window* w = window();
    bool framed = w && w->isFramed() && w->titleBarInside();
    for (auto* a : {minimiseAction.get(), maximiseAction.get(), closeAction.get()}) a->button->setVisible(framed);
}

// --- the bar ---------------------------------------------------------------------------------

void TransportBar::paint(Painter& p) { ui::style::box(p, rect(), computedStyle()); }

Point TransportBar::sizeHint() const { return minimumSizeHint(); }

Point TransportBar::minimumSizeHint() const {
    // the left group (to the time's end) and the window's three buttons
    const auto& places = transport_bar::PLACES;
    auto find = [&](const char* name) {
        for (auto& p : places)
            if (std::string(p.name) == name) return p;
        return places[0];
    };
    int left = transport_bar::placeAt(find("time"), 0).right() + transport_bar::PADDING;
    int right = (int)std::lround(transport_bar::DESIGN_WIDTH - find("minimise").x);
    return Point(left + right, theme::metric("title-row-height", (int)std::lround(transport_bar::DESIGN_HEIGHT)));
}

void TransportBar::arrange() {
    showWindowButtons();
    int W = width();
    std::map<std::string, ui::Widget*> widgets = {
        {"menu", menuAction->button},   {"options", optionsAction->button}, {"view", viewAction->button},
        {"draw", drawAction->button},   {"play", playButton},               {"record", recordButton},
        {"stop", stopAction->button},   {"metronome", metronome},           {"signature", signatureField},
        {"bpm", bpmField},              {"tap", tapButton},                 {"position", positionField},
        {"time", timeField},            {"spectrum", spectrum},             {"waveform", waveform},
        {"cpu", cpu},                   {"minimise", minimiseAction->button}, {"maximise", maximiseAction->button},
        {"close", closeAction->button},
    };
    int leftEnd = 0, rightStart = W;  // (where the left group ends, where the shown part of the right one starts)
    for (const auto& place : transport_bar::PLACES) {
        ui::Widget* w = widgets[place.name];
        if (!w) continue;
        Rect r = transport_bar::placeAt(place, W);
        w->setFixedSize(r.w, r.h);
        w->setGeometry(r);
        if (!place.fromRight) leftEnd = std::max(leftEnd, r.right());
    }
    // too narrow: the spectrum, the waveform and the CPU bar give way (in that order), never over the left group
    const int GAP = transport_bar::PADDING;
    for (const char* name : {"minimise", "cpu", "waveform", "spectrum"}) {
        ui::Widget* w = widgets[name];
        if (!w) continue;
        bool fits = w->geometry().x >= leftEnd + GAP;
        if (std::string(name) != "minimise") w->setVisible(fits);
        if (fits && w->isVisible()) rightStart = std::min(rightStart, w->geometry().x);
    }
    // the title (or a message) in the window's middle, else in the middle of the room between the groups; a long
    // message cut short (…) to that room
    int titleW = std::min((int)std::ceil(titleLabel->font().width(titleLabel->text())) + 4, rightStart - leftEnd - 2 * GAP);
    Rect title(W / 2 - titleW / 2, 0, titleW, height());
    if (title.x < leftEnd + GAP || title.right() > rightStart - GAP) title.x = (leftEnd + rightStart - titleW) / 2;
    titleLabel->setGeometry(title);
    titleLabel->setVisible(title.x >= leftEnd + GAP && title.right() <= rightStart - GAP);
}

// a press on the bar itself (not on a control) goes to the window's frame title bar (hidden: this row is the title
// bar), placed where it has no button: it moves the window, a double click maximises, a right-click its menu
bool TransportBar::toFrame(ui::MouseEvent& e, bool (ui::Widget::*handler)(ui::MouseEvent&)) {
    ui::Window* w = window();
    ui::Widget* frameBar = w && w->isFramed() && w->titleBarInside() ? (ui::Widget*)w->titleBar() : nullptr;
    if (!frameBar) return false;
    ui::MouseEvent moved = e;
    moved.pos = Point(-1, -1);  // (none of its parts: the bar's empty room)
    return (frameBar->*handler)(moved);
}

bool TransportBar::mousePress(ui::MouseEvent& e) { return toFrame(e, &ui::Widget::mousePress); }
bool TransportBar::mouseMove(ui::MouseEvent& e) { return toFrame(e, &ui::Widget::mouseMove); }
bool TransportBar::mouseRelease(ui::MouseEvent& e) { return toFrame(e, &ui::Widget::mouseRelease); }
bool TransportBar::mouseDoubleClick(ui::MouseEvent& e) { return toFrame(e, &ui::Widget::mouseDoubleClick); }
bool TransportBar::contextMenu(ui::MouseEvent& e) { return toFrame(e, &ui::Widget::contextMenu); }
