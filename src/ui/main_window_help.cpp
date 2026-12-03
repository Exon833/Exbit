// Ease of access (docs/research/ease-of-access.md), the same in the window and in the terminal (exbit --tui):
// - Help: Keys and commands… (F1), What does this do? (Shift+F1: the next click shows the control's whole tooltip,
//   as Qt's What's This mode; the terminal says what the part with the keyboard does), Manual… (README's sections,
//   built in: offline), Describe a key… (what a key does, without doing it), Report a problem…, About Exbit….
// - View → Messages…: the status bar's messages since the start, with their times (the bar forgets them in seconds);
//   those that sound like a problem marked "!", not by colour alone.
// - View → Focus ▸ the window's parts (Transport, Explorer, Timeline, Track panel, Master), F6 / Shift+F6 the next
//   and the one before: the keyboard moved there (its first control that takes it).
#include <algorithm>
#include <cctype>

#include "core/util.h"
#include "platform/platform.h"
#include "ui/commands.h"
#include "ui/explorer.h"
#include "ui/lane_panel.h"
#include "ui/main_window.h"
#include "ui/master_strip.h"
#include "ui/timeline.h"
#include "ui/toolkit/layout.h"
#include "ui/transport_bar.h"
#include "version.h"

namespace {

const char MANUAL[] =
#include "manual.inc"
    ;

// a status message that sounds like a problem (marked in View → Messages…)
bool soundsLikeAProblem(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    for (const char* word : {"fail", "can't", "couldn't", "cannot", "error", "missing", "not found", "crash", "unable"})
        if (text.find(word) != std::string::npos) return true;
    return false;
}

// a part's first shown control that takes the keyboard (by Tab or a click), null if none does
ui::Widget* firstFocusable(ui::Widget* part) {
    if (part->focusPolicy() != ui::FocusPolicy::None) return part;
    for (auto& child : part->children())
        if (child->isVisible() && child->isEnabled())
            if (ui::Widget* found = firstFocusable(child.get())) return found;
    return nullptr;
}

// the manual's lines: README's, a paragraph's lines joined into one (its list items, table rows and code kept apart),
// Markdown's ** and ` left out, the code fences too
std::vector<std::string> manualLines() {
    std::vector<std::string> lines;
    bool code = false, lastWasCode = false;
    for (const std::string& raw : util::split(MANUAL, '\n')) {
        std::string line = util::replaceAll(raw, "**", ""), trimmed = util::trim(line);
        if (trimmed.rfind("```", 0) == 0) {
            code = !code;
            continue;
        }
        line = util::replaceAll(line, "`", "");
        trimmed = util::trim(line);
        bool startsOwnLine = trimmed.empty() || std::string("-*|#>").find(trimmed[0]) != std::string::npos ||
                             (std::isdigit((unsigned char)trimmed[0]) && trimmed.find(". ") < 4);
        bool joins = !code && !lastWasCode && !startsOwnLine && !lines.empty() && !lines.back().empty() &&
                     util::trim(lines.back())[0] != '|';
        if (joins) lines.back() += " " + trimmed;
        else lines.push_back(line);
        lastWasCode = code;
    }
    return lines;
}

// the manual's sections: README's "## " and "### " headings, each with its lines wrapped at `columns`
std::vector<std::pair<std::string, std::vector<std::string>>> manualSections(int columns) {
    std::vector<std::pair<std::string, std::vector<std::string>>> sections;
    for (std::string line : manualLines()) {
        if (line.rfind("## ", 0) == 0 || line.rfind("### ", 0) == 0) {
            sections.push_back({util::trim(line.substr(line.find(' ') + 1)), {}});
            continue;
        }
        if (sections.empty()) sections.push_back({"Exbit", {}});
        if (line.rfind("# ", 0) == 0) continue;  // (the title)
        auto& lines = sections.back().second;
        if (line.empty() && (lines.empty() || lines.back().empty())) continue;
        // (wrapped at a space before `columns`, a longer word cut; a list item's next lines under its text)
        size_t lead = line.find_first_not_of(' ');
        size_t indentWidth = lead == std::string::npos ? 0 : lead + (line.compare(lead, 2, "- ") == 0 ? 2 : 0);
        std::string indent(std::min(indentWidth, (size_t)columns / 2), ' ');  // (each line shorter: the wrapping ends)
        do {
            size_t cut = line.size() <= (size_t)columns ? line.size() : line.rfind(' ', (size_t)columns);
            if (cut == std::string::npos || cut <= indent.size()) cut = (size_t)columns;  // (not inside the indent)
            lines.push_back(line.substr(0, cut));
            line = cut < line.size() ? indent + util::trim(line.substr(cut)) : "";
        } while (!line.empty());
    }
    return sections;
}

// Help → Describe a key…: every key pressed in it named with the commands it runs (nothing run); Esc closes
class KeyDescriber : public ui::Dialog {
public:
    KeyDescriber(MainWindow* window) : Dialog(window, "Describe a key", 460, 150), main(window) {
        ui::VBox* box = ui::vbox(this, 11, 8);
        said = add<ui::Label>("Press a key (with Ctrl, Shift or Alt too): what it does is said here, without doing it. "
                              "Esc closes this.");
        said->setWordWrap(true);
        said->setAlignment(AlignLeft | AlignTop);
        said->setFocusPolicy(ui::FocusPolicy::Strong);  // (the keys come here, not to a button)
        box->addWidget(said, 1);
        auto* buttons = add<ui::ButtonBox>(ui::ButtonBox::Close);  // (for the mouse: the keys are described)
        buttons->rejected.connect([this] { reject(); });
        box->addWidget(buttons);
        setMinimumSize(360, 150);
        said->setFocus();
    }
    bool overridesShortcut(const ui::KeyEvent&) const override { return true; }  // (described, not run)
    bool keyPress(ui::KeyEvent& e) override {
        if (e.key == plat::Key_Escape && !e.mods) return Dialog::keyPress(e);
        if (e.key == plat::Key_Shift || e.key == plat::Key_Control || e.key == plat::Key_Alt || e.key == plat::Key_Meta)
            return true;
        std::string name = ui::KeySequence(e.key, e.mods).text(), text;
        for (const commands::Command& c : main->commands->list())
            for (const ui::KeySequence& k : c.keys)
                if (k.matches(e))
                    text += "\n" + c.where + " → " + c.name + (c.tooltip.empty() ? "" : ": " + c.tooltip);
        said->setText(name + (text.empty() ? ": nothing (it is free: Options → Keyboard shortcuts… can give it a command)"
                                            : " runs:" + text) +
                      "\n\n(Another key: said the same way. Esc closes this.)");
        util::debugf("describe a key: %s%s\n", name.c_str(), text.c_str());
        return true;
    }

private:
    MainWindow* main;
    ui::Label* said;
};

// Help → What does this do?: every window's events (App::eventFilter) looked at first; while the main window waits
// for a click, a press shows the whole tooltip of what is under it instead of reaching it, and Esc stops waiting
struct ExplainFilter {
    std::function<bool(ui::Window*, const plat::Event&)> before;  // (the filter already set: the test script's)

    bool operator()(ui::Window* window, const plat::Event& e) const {
        if (before && before(window, e)) return true;
        auto* main = dynamic_cast<MainWindow*>(ui::App::get().mainWindow);  // (never a window already gone)
        if (!main || !main->explaining) return false;
        if (e.type == plat::Event::KeyDown && e.key == plat::Key_Escape) {
            main->explaining = false;
            main->showStatus("");
            return true;
        }
        if (e.type != plat::Event::MouseDown || window->isPopup()) return false;
        main->explaining = false;
        Point at((int)(e.x / window->scale()), (int)(e.y / window->scale()));
        Rect screen = window->screenGeometry();
        Point global = at + Point(screen.x, screen.y);
        ui::Widget* clicked = window->childAt(at);
        std::string text;
        for (ui::Widget* w = clicked ? clicked : window; w && text.empty(); w = w->parent())
            text = w->toolTipAt(w->mapFromGlobal(global));
        if (text.empty()) text = "This has no description yet. Help → Keys and commands… lists every command.";
        util::debugf("what does this do: %s\n", text.c_str());
        ui::App::get().showToolTip(global, text, clicked ? clicked : window);
        main->showStatus(text.substr(0, text.find('\n')), 8000);
        return true;  // (not clicked: only explained)
    }
};

}  // namespace

void MainWindow::buildHelpMenu() {
    ui::Menu* menu = menuBar->addMenu("&Help");
    menu->addAction("&Keys and commands…", [this] { showShortcuts(); }, "F1")->tooltip =
        "Every command and its keys (in the terminal F1 lists the keys of each part)";
    menu->addAction("&What does this do?", [this] { explainControl(); }, "Shift+F1")->tooltip =
        "Then click a control: its whole description, without using it (Esc: never mind). In the terminal: what the "
        "part with the keyboard does (also ?)";
    menu->addAction("&Manual…", [this] { showManual(); })->tooltip = "How Exbit works, section by section (offline)";
    menu->addAction("&Describe a key…", [this] { describeKey(); })->tooltip =
        "Press a key: the commands it runs are named, nothing is done";
    menu->addSeparator();
    menu->addAction("&Report a problem…", [this] { reportProblem(); })->tooltip =
        "The version and the system copied, for a report on the project's page";
    menu->addAction("&About Exbit…", [this] { showAbout(); });
}

void MainWindow::addFocusMenu(ui::Menu* view) {
    ui::Menu* menu = view->addMenu("&Focus");
    const char* parts[] = {"&Transport", "&Explorer", "T&imeline", "Track &panel", "&Master"};
    for (int pane = 0; pane < 5; pane++) menu->addAction(parts[pane], [this, pane] { focusPane(pane); });
    menu->addSeparator();
    menu->addAction("&Next part", [this] { cyclePane(1); }, "F6")->tooltip = "The keyboard to the next part of the window";
    menu->addAction("P&revious part", [this] { cyclePane(-1); }, "Shift+F6");
}

void MainWindow::focusPane(int pane) {
    pane = std::clamp(pane, 0, 4);
    if (terminalFocus && terminalFocus(pane, 0)) return;
    if (pane == 1 && !explorerDock->isVisible()) setExplorerVisible(true);
    ui::Widget* parts[] = {transport, explorerDock, timeline, panel, master->frame};
    ui::Widget* target = pane == 2 ? timeline : firstFocusable(parts[pane]);
    if (!target) target = parts[pane];  // (none takes the keyboard: the part itself)
    target->setFocus();
    util::debugf("focus: part %d\n", pane);
}

int MainWindow::focusedPane() const {
    ui::Widget* parts[] = {transport, explorerDock, timeline, panel, master->frame};
    for (int pane = 0; pane < 5; pane++)
        if (focusWidget() && parts[pane]->isAncestorOf(focusWidget())) return pane;
    return -1;
}

void MainWindow::cyclePane(int step) {
    if (terminalFocus && terminalFocus(-1, step)) return;
    int pane = focusedPane() < 0 ? 2 : focusedPane();
    do pane = ((pane + step) % 5 + 5) % 5;
    while (pane == 1 && !explorerDock->isVisible());  // (a hidden Explorer is passed over)
    focusPane(pane);
}

void MainWindow::explainControl() {
    if (terminalExplain) {
        terminalExplain();
        return;
    }
    ui::App& app = ui::App::get();
    if (!app.eventFilter.target<ExplainFilter>()) app.eventFilter = ExplainFilter{app.eventFilter};  // (once; it stays)
    explaining = true;
    showStatus("What does this do? Click a control (Esc: never mind)");
}

void MainWindow::showMessages() {
    if (!messagesWindow) {
        messagesWindow = std::make_unique<ui::Dialog>(this, "Messages", 560, 300);
        ui::Dialog* window = messagesWindow.get();
        ui::VBox* box = ui::vbox(window, 11, 6);
        auto* list = window->add<ui::ListWidget>();
        list->setToolTip("The status bar's messages, oldest at the top (the last 200); ! marks those that sound like a "
                         "problem. Copy all puts them on the clipboard");
        box->addWidget(list, 1);
        auto* buttons = window->add<ui::ButtonBox>(ui::ButtonBox::Close);
        ui::Button* copy = buttons->addButton("Copy all", 2);
        box->addWidget(buttons);
        auto fill = [this, list] {
            list->clear();
            for (const auto& m : status->log()) {
                ui::ListWidget::Item row;
                row.text = m.time + (soundsLikeAProblem(m.text) ? "  ! " : "    ") + m.text;
                row.tooltip = m.text;  // (whole, where the row is cut short)
                row.bold = soundsLikeAProblem(m.text);  // (a problem: bold too, besides its !)
                list->addItem(std::move(row));
            }
            list->setCurrentRow(list->count() - 1);
            list->scrollToRow(list->count() - 1);
        };
        status->logged.connect([window, fill] {
            if (window->isWindowShown()) fill();
        });
        copy->clicked.connect([list] {
            std::string all;
            for (int row = 0; row < list->count(); row++) all += list->item(row).text + "\n";
            ui::setClipboard(all);
        });
        buttons->rejected.connect([window] { window->reject(); });
        window->setMinimumSize(320, 160);
    }
    messagesWindow->open();
    messagesWindow->raiseWindow();
    status->logged.emit();  // (shown as they are now)
}

void MainWindow::showManual() {
    auto* window = new ui::Dialog(this, "Manual", 820, 520);
    ui::VBox* box = ui::vbox(window, 11, 8);
    auto columns = std::make_unique<ui::HBox>();
    auto* sections = window->add<ui::ListWidget>();
    auto* text = window->add<ui::ListWidget>();
    sections->setToolTip("The manual's sections: Up/Down or a click shows one");
    text->setToolTip("The section's text: Up/Down, PgUp/PgDn read it");
    sections->setFixedWidth(200);
    columns->addWidget(sections);
    columns->addWidget(text, 1);
    box->addLayout(std::move(columns), 1);
    auto* buttons = window->add<ui::ButtonBox>(ui::ButtonBox::Close);
    buttons->rejected.connect([window] { window->reject(); });
    box->addWidget(buttons);
    auto all = std::make_shared<std::vector<std::pair<std::string, std::vector<std::string>>>>(manualSections(64));
    for (const auto& section : *all) sections->addItem(section.first, section.first);
    sections->currentRowChanged.connect([text, all](int row) {
        text->clear();
        if (row < 0 || row >= (int)all->size()) return;
        for (const std::string& line : (*all)[(size_t)row].second) text->addItem(line);
        text->scrollToRow(0);
    });
    sections->setCurrentRow(0);
    window->setMinimumSize(680, 300);
    window->deleteOnClose = true;
    window->open();
    sections->setFocus();
    util::debugf("manual: %d sections\n", (int)all->size());
}

void MainWindow::describeKey() {
    auto* window = new KeyDescriber(this);
    window->deleteOnClose = true;
    window->open();
}

void MainWindow::reportProblem() {
    std::string commit = std::string(version::COMMIT).substr(0, 8);
#ifdef _WIN32
    const char* system = "Windows";
#else
    const char* system = "Linux";
#endif
    std::string about = std::string("Exbit ") + version::VERSION + (commit.empty() ? "" : " (" + commit + ")") + ", " +
                        system + ", audio: " + engine.driverType + " " + device + ", diagnostics " +
                        (util::debug() ? "on (standard error; the terminal's in terminal.log)" : "off (EXBIT_DEBUG=0)");
    std::string page = std::string("https://github.com/") + version::REPOSITORY + "/issues/new";
    ui::setClipboard(about);
    bool opened = ui::App::get().paintWindows && plat::openUrl(page);
    ui::msg::information(this, "Report a problem",
                    "Copied, to paste into the report:\n" + about + "\n\n" +
                        (opened ? "The project's page opened: say what you did and what happened." : "Write it at " + page));
}

void MainWindow::showAbout() {
    ui::msg::information(this, "About Exbit",
                    std::string("Exbit ") + version::VERSION +
                        "\nA digital audio workstation, open source (see LICENSE.md).\nhttps://github.com/" +
                        version::REPOSITORY);
}
