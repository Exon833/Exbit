#include "ui/explorer.h"

#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>

#include "audio/file_io.h"
#include "audio/sound_features.h"
#include "audio/tempo_detect.h"
#include "audio/warp.h"
#include "core/util.h"
#include "model/presets.h"
#include "model/project_io.h"
#include "ui/explorer_tags.h"
#include "ui/toolkit/menu.h"
#include "ui/theme.h"
#include "ui/toolkit/dialogs.h"
#include "ui/toolkit/layout.h"
#include "ui/toolkit/style.h"
#include "ui/transport_bar.h"

namespace explorer {

const char* const FOLDERS_KEY = "explorer/folders";
const char* const PREVIEW_KEY = "explorer/preview";
const char* const LOOP_KEY = "explorer/loop";
const char* const SYNC_KEY = "explorer/sync";

std::vector<std::string> loadFolders() {
    Json stored = settings::get(FOLDERS_KEY);
    std::vector<std::string> out;
    if (stored.isNull()) {  // first run: the Music folder, if there is one
        std::string music = util::joinPath(util::expandUser("~"), "Music");
        if (util::isDir(music)) out.push_back(music);
        return out;
    }
    std::vector<std::string> all;
    if (stored.isString()) all.push_back(stored.toString());  // (a one-item list stored as a plain string)
    for (const Json& j : stored.items())
        if (j.isString()) all.push_back(j.toString());
    for (auto& f : all)
        if (util::isDir(f)) out.push_back(f);
    return out;
}

void saveFolders(const std::vector<std::string>& folders) {
    std::vector<Json> items;
    for (auto& f : folders) items.push_back(Json(f));
    settings::set(FOLDERS_KEY, Json::array(items));
}

namespace {

// os.walk (top-down, not into symlinked folders), hidden folders skipped; false: stop
bool walk(const std::string& dir, std::vector<Indexed>& found, size_t limit, const std::atomic<bool>* cancel) {
    if (cancel && cancel->load()) return false;
    DIR* d = opendir(dir.c_str());
    if (!d) return true;
    std::vector<std::string> subdirs;
    while (dirent* e = readdir(d)) {
        const char* name = e->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        std::string path = util::joinPath(dir, name);
        bool isDir = false, isLink = false;
#ifdef _WIN32
        isDir = util::isDir(path);  // (MinGW's dirent has no d_type; links read as what they point at)
        if (false) {
#else
        if (e->d_type == DT_DIR) {
            isDir = true;
        } else if (e->d_type == DT_LNK || e->d_type == DT_UNKNOWN) {
            struct stat st;
            if (lstat(path.c_str(), &st) == 0 && S_ISLNK(st.st_mode)) {
                isLink = true;
                isDir = stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
            } else {
                isDir = S_ISDIR(st.st_mode);
            }
#endif
        }
        if (isDir) {
            if (name[0] != '.' && !isLink) subdirs.push_back(path);  // (os.walk doesn't follow links)
        } else if (file_io::isSample(name)) {
            found.push_back({util::lower(name), path});
        }
    }
    closedir(d);
    if (found.size() >= limit) return false;
    std::sort(subdirs.begin(), subdirs.end());
    for (auto& s : subdirs)
        if (!walk(s, found, limit, cancel)) return false;
    return true;
}

// does a file match one term of a search (lower case: tag:name, type:kind, or a word of its name or its tags)?
bool matchesTerm(const Indexed& entry, const std::vector<std::string>& tags, const std::string& term) {
    if (util::startsWith(term, "tag:")) return std::find(tags.begin(), tags.end(), term.substr(4)) != tags.end();
    if (util::startsWith(term, "type:")) {
        std::string kind = term.substr(5);
        if (kind == "midi") return file_io::isMidi(entry.name);
        if (kind == "audio") return !file_io::isMidi(entry.name);
        return util::extension(entry.name) == "." + kind;
    }
    if (entry.name.find(term) != std::string::npos) return true;
    for (const std::string& tag : tags)
        if (tag.find(term) != std::string::npos) return true;
    return false;
}

size_t codepoints(const std::string& s) {
    size_t n = 0;
    for (unsigned char c : s)
        if ((c & 0xC0) != 0x80) ++n;
    return n;
}

}  // namespace

std::vector<Indexed> indexFolders(const std::vector<std::string>& folders, size_t limit, const std::atomic<bool>* cancel) {
    std::vector<Indexed> found;
    for (auto& folder : folders)
        if (!walk(folder, found, limit, cancel)) break;
    if (found.size() > limit) found.resize(limit);
    return found;
}

std::vector<std::string> search(const std::vector<Indexed>& index, const std::string& text, size_t limit,
                                size_t& total) {
    // the query: alternatives (OR) of terms that must all match (or, negated, must not)
    struct Term {
        std::string text;
        bool negated;
    };
    std::vector<std::vector<Term>> alternatives(1);
    bool negateNext = false;
    for (const std::string& word : util::splitWords(text)) {
        if (word == "OR" || word == "|") {
            if (!alternatives.back().empty()) alternatives.emplace_back();
        } else if (word == "NOT") {
            negateNext = true;
        } else {
            bool minus = word.size() > 1 && word[0] == '-';
            alternatives.back().push_back({util::lower(minus ? word.substr(1) : word), negateNext || minus});
            negateNext = false;
        }
    }
    if (alternatives.size() > 1 && alternatives.back().empty()) alternatives.pop_back();  // ("kick OR": as "kick")
    std::vector<const Indexed*> hits;
    for (const Indexed& entry : index) {
        std::vector<std::string> tags = explorer_tags::of(entry.path);
        for (auto& terms : alternatives)
            if (std::all_of(terms.begin(), terms.end(),
                            [&](const Term& t) { return matchesTerm(entry, tags, t.text) != t.negated; })) {
                hits.push_back(&entry);
                break;
            }
    }
    std::stable_sort(hits.begin(), hits.end(), [](const Indexed* a, const Indexed* b) {
        size_t la = codepoints(a->name), lb = codepoints(b->name);
        if (la != lb) return la < lb;
        return a->name < b->name;
    });
    total = hits.size();
    std::vector<std::string> out;
    for (size_t i = 0; i < hits.size() && i < limit; ++i) out.push_back(hits[i]->path);
    return out;
}

AudioPtr synced(const std::string& path, const AudioPtr& audio, int sr, double songBpm, key_detect::FileKey songKey,
                std::string& what) {
    what = "\xe2\x99\xa9 Sync: ";
    if (!audio || file_io::isMidi(path) || songBpm <= 0) {
        what += file_io::isMidi(path) ? "a MIDI file plays as it is" : "as it is";
        return audio;
    }
    tempo_detect::Acid acid = tempo_detect::acid(path);
    double bpm = acid.oneShot ? 0 : acid.bpm;
    std::string from = "acid chunk";
    if (!acid.oneShot && bpm <= 0 && (bpm = tempo_detect::nameTempo(path)) > 0) from = "file name";
    key_detect::FileKey fileKey = key_detect::fileKey(path);
    int semitones = key_detect::semitonesBetween(fileKey, songKey);
    if (bpm <= 0 && semitones == 0) {
        what += "no tempo or key to change: as it is";
        return audio;
    }
    warp::Job job;
    job.source = audio;
    job.sourceSr = job.sr = sr;
    job.bpm = bpm > 0 ? bpm : songBpm;
    job.mode = fileKey.key >= 0 ? warp::Mode::Complex : warp::Mode::Beats;  // (a key: something tonal)
    job.semitones = semitones;
    job.map = std::make_shared<const TempoMap>(songBpm);
    char text[160];
    if (bpm > 0) std::snprintf(text, sizeof text, "%.1f BPM (%s) at %.1f", bpm, from.c_str(), songBpm);
    else std::snprintf(text, sizeof text, "its tempo kept");
    what += text;
    if (semitones) what += ", " + std::string(semitones > 0 ? "+" : "") + std::to_string(semitones) + " semitones into the song's key";
    util::debugf("explorer: %s: %s\n", util::baseName(path).c_str(), what.c_str());
    AudioPtr played = warp::render(job);
    return played && played->frames() > 0 ? played : audio;  // (a failed rendering: as it is)
}

ui::DragData fileUrls(const std::vector<std::string>& paths) {
    ui::DragData d;
    d.files = paths;
    d.kind = "files";
    return d;
}

std::string resultFolder(const std::string& path, const std::vector<std::string>& folders) {
    std::string folder = util::dirName(path);
    for (auto& f : folders) {
        std::string prefix = util::endsWith(f, "/") ? f : f + "/";
        if (util::startsWith(path, prefix)) {
            std::string root = prefix.size() > 1 ? prefix.substr(0, prefix.size() - 1) : prefix;
            if (folder == root || folder + "/" == prefix) return ".";
            return folder.substr(prefix.size());
        }
    }
    return folder;
}

}  // namespace explorer

// =================================================================================================
// FileView
// =================================================================================================

namespace {

// small pictures for the rows: a folder, a file
void folderIcon(Painter& p, float x, float y, Color c, int fillAlpha) {
    Path path;
    path.moveTo(x + 1.5f, y + 4);
    path.lineTo(x + 6, y + 4);
    path.lineTo(x + 7.5f, y + 5.5f);
    path.lineTo(x + 14.5f, y + 5.5f);
    path.lineTo(x + 14.5f, y + 13);
    path.lineTo(x + 1.5f, y + 13);
    path.close();
    p.fillPath(path, c.withAlpha(fillAlpha));
    p.strokePath(path, c, 1);
}

void fileIcon(Painter& p, float x, float y, Color c) {
    Path path;
    path.moveTo(x + 3.5f, y + 2.5f);
    path.lineTo(x + 9.5f, y + 2.5f);
    path.lineTo(x + 12.5f, y + 5.5f);
    path.lineTo(x + 12.5f, y + 13.5f);
    path.lineTo(x + 3.5f, y + 13.5f);
    path.close();
    p.strokePath(path, c, 1);
    // a little waveform inside
    p.drawVLine((int)x + 6, (int)y + 8, (int)y + 12, c);
    p.drawVLine((int)x + 8, (int)y + 6, (int)y + 12, c);
    p.drawVLine((int)x + 10, (int)y + 9, (int)y + 12, c);
}

// the stack of the tree and the results: one shown, filling it all
class Stack : public ui::Widget {
public:
    Stack() { setSizePolicy(ui::SizePolicy::Expanding, ui::SizePolicy::Expanding); }
    void resized() override {
        for (auto& c : children()) c->setGeometry(rect());
    }
    Point sizeHint() const override { return Point(200, 200); }
    Point minimumSizeHint() const override { return Point(40, 40); }
};

// a word-wrapped label as tall as its text needs at its width (QLabel's height-for-width)
class WrapLabel : public ui::Label {
public:
    explicit WrapLabel(const std::string& text = "") : ui::Label(text) { setWordWrap(true); }
    int heightFor(int width) const {
        Font f = font();
        int lines = 0;
        for (const std::string& para : util::split(text(), '\n')) {
            std::string line;
            int n = 1;
            for (const std::string& word : util::split(para, ' ')) {
                std::string cand = line.empty() ? word : line + " " + word;
                if (!line.empty() && f.width(cand) > width) {
                    ++n;
                    line = word;
                } else {
                    line = cand;
                }
            }
            lines += n;
        }
        if (lines <= 0) return 0;
        return (int)std::ceil((lines - 1) * f.lineSpacing() + f.ascent() + f.descent()) + 2 * margin;
    }
    Point sizeHint() const override {
        Point h = ui::Label::sizeHint();
        h.y = heightFor(width() > 0 ? width() - 2 * margin : 360);
        return h;
    }
    Point minimumSizeHint() const override { return Point(16, sizeHint().y); }
    void resized() override {
        if (width() != laidFor_) {
            laidFor_ = width();
            if (heightFor(width() - 2 * margin) != height()) updateGeometry();
        }
    }
private:
    int laidFor_ = -1;
};

}  // namespace

int FileView::headerH() { return theme::metric("explorer-header-height", HEADER_H); }

FileView::FileView(Mode mode, ui::Widget* parent) : ui::Widget(parent), mode_(mode) {
    setStyleType("FileView");
    rowHeight = std::max(1, theme::metric("explorer-row-height", rowHeight));
    indent = std::max(0, theme::metric("explorer-indent", indent));
    bar_ = add<ui::ScrollBar>(ui::Orientation::Vertical);
    bar_->setVisible(false);
    bar_->valueChanged.connect([this](int) { update(); });
    setFocusPolicy(ui::FocusPolicy::Strong);
    setMouseTracking(true);
    setSizePolicy(ui::SizePolicy::Expanding, ui::SizePolicy::Expanding);
    root_.depth = -1;
    root_.expanded = root_.filled = true;
}

void FileView::fill(Item* item) {
    item->filled = true;
    item->children.clear();
    std::vector<util::DirEntry> entries = util::listDir(item->path);  // (sorted naturally)
    std::stable_partition(entries.begin(), entries.end(), [](const util::DirEntry& e) { return e.isDir; });  // folders first
    for (auto& e : entries) {
        if ((!e.name.empty() && e.name[0] == '.') || e.hidden) continue;  // (hidden)
        // only audio and MIDI files (and track presets, in the presets' place: presets.h)
        bool presetPlace = util::startsWith(item->path, presets::tracksFolder());
        if (!e.isDir && !file_io::isSample(e.name) && !(presetPlace && util::extension(e.name) == ".json")) continue;
        if (e.isDir && presetPlace && util::endsWith(e.name, "_audio")) continue;  // (a preset's sample)
        auto child = std::make_unique<Item>();
        child->path = util::joinPath(item->path, e.name);
        child->name = e.name;
        child->isDir = e.isDir;
        child->depth = item->depth + 1;
        child->parent = item;
        item->children.push_back(std::move(child));
    }
}

void FileView::collect(Item* item) {
    for (auto& c : item->children) {
        rows_.push_back(c.get());
        if (c->expanded) collect(c.get());
    }
}

void FileView::rebuildRows() {
    rows_.clear();
    collect(&root_);
    std::set<const Item*> visible(rows_.begin(), rows_.end());
    auto gone = [&](Item*& p) {
        if (p && !visible.count(p)) p = nullptr;
    };
    // (rows inside a closed folder keep nothing: a click there is impossible)
    for (auto it = selected_.begin(); it != selected_.end();)
        it = visible.count(*it) ? std::next(it) : selected_.erase(it);
    gone(anchor_);
    gone(hover_);
    gone(pressItem_);
    if (current_ && !visible.count(current_)) current_ = nullptr;
    syncBar();
}

void FileView::setRootPath(const std::string& folder) {
    root_.children.clear();
    rows_.clear();
    selected_.clear();
    current_ = anchor_ = hover_ = pressItem_ = nullptr;
    rootPath_ = folder;
    root_.path = folder;
    if (!folder.empty()) fill(&root_);
    bar_->setValue(0);
    rebuildRows();
}

void FileView::reload() {
    if (mode_ != Mode::Tree) return;
    std::set<std::string> open, chosen;
    std::function<void(Item*)> remember = [&](Item* it) {
        for (auto& c : it->children) {
            if (c->expanded) open.insert(c->path);
            remember(c.get());
        }
    };
    remember(&root_);
    for (auto* s : selected_) chosen.insert(s->path);
    std::string currentPath = current_ ? current_->path : "";
    int scroll = bar_->value();
    setRootPath(rootPath_);
    std::function<void(Item*)> reopen = [&](Item* it) {
        for (auto& c : it->children) {
            if (c->isDir && open.count(c->path)) {
                fill(c.get());
                c->expanded = true;
                reopen(c.get());
            }
        }
    };
    reopen(&root_);
    rebuildRows();
    for (Item* r : rows_) {
        if (chosen.count(r->path)) selected_.insert(r);
        if (r->path == currentPath) current_ = anchor_ = r;
    }
    bar_->setValue(scroll);
    update();
}

void FileView::clear() {
    root_.children.clear();
    rows_.clear();
    selected_.clear();
    current_ = anchor_ = hover_ = pressItem_ = nullptr;
    bar_->setValue(0);
    syncBar();
}

void FileView::addResult(const std::string& path, const std::string& folderText) {
    auto item = std::make_unique<Item>();
    item->path = path;
    item->name = util::baseName(path);
    item->folder = folderText;
    item->tipName = path;
    item->tipFolder = util::dirName(path);
    item->depth = 0;
    item->parent = &root_;
    rows_.push_back(item.get());
    root_.children.push_back(std::move(item));
    syncBar();
}

void FileView::resizeColumnToContents() {
    const Font& f = look().font;
    int w = ui::style::textWidth(f, "Name") + 12;
    for (Item* r : rows_) {  // (with its ★ and tags)
        std::string tags = explorer_tags::shown(r->path);
        int extra = (explorer_tags::isFavourite(r->path) ? ui::style::textWidth(f, "\xe2\x98\x85 ") : 0) +
                    (tags.empty() ? 0 : ui::style::textWidth(f, tags) + 8);
        w = std::max(w, ui::style::textWidth(f, r->name) + extra + 12);
    }
    col0_ = w;
    update();
}

void FileView::setExpanded(Item* item, bool on) {
    if (!item || !item->isDir) return;
    if (on && !item->filled) fill(item);
    item->expanded = on;
    if (!on && current_) {
        for (Item* p = current_->parent; p; p = p->parent)
            if (p == item) {
                current_ = anchor_ = item;
                break;
            }
    }
    rebuildRows();
}

int FileView::rowOf(const Item* item) const {
    for (size_t i = 0; i < rows_.size(); ++i)
        if (rows_[i] == item) return (int)i;
    return -1;
}

int FileView::viewWidth() const { return width() - (bar_->isVisible() ? theme::scrollbarWidth() : 0); }

FileView::Item* FileView::itemAt(Point p) const {
    if (p.x < 0 || p.x >= viewWidth() || p.y < top() || p.y >= height()) return nullptr;
    int row = (p.y - top() + bar_->value()) / std::max(1, rowHeight);
    return itemAtRow(row);
}

void FileView::syncBar() {
    int total = (int)rows_.size() * rowHeight, vh = height() - top();
    bool need = total > vh && vh > 0;
    bar_->setVisible(need);
    bar_->setGeometry(width() - theme::scrollbarWidth(), top(), theme::scrollbarWidth(), std::max(0, vh));
    bar_->setPageStep(std::max(1, vh));
    bar_->setSingleStep(rowHeight);
    bar_->setRange(0, std::max(0, total - vh));
    update();
}

void FileView::resized() { syncBar(); }

void FileView::scrollTo(const Item* item) {
    int row = rowOf(item);
    if (row < 0) return;
    int y = row * rowHeight, v = bar_->value(), vh = height() - top();
    if (y < v) v = y;
    else if (y + rowHeight > v + vh) v = y + rowHeight - vh;
    bar_->setValue(v);
}

std::vector<std::string> FileView::selectedPaths() const {
    std::vector<std::string> out;
    for (Item* r : rows_)
        if (selected_.count(r)) out.push_back(r->path);
    return out;
}

void FileView::selectRange(Item* a, Item* b) {
    int ra = rowOf(a), rb = rowOf(b);
    if (ra < 0) ra = rb;
    if (rb < 0) return;
    selected_.clear();
    for (int i = std::min(ra, rb); i <= std::max(ra, rb); ++i) selected_.insert(rows_[i]);
}

void FileView::setCurrent(Item* item, int mods) {
    if (!item) return;
    if (mods & plat::ModShift) {
        selectRange(anchor_ ? anchor_ : item, item);
    } else if (!(mods & plat::ModCtrl)) {
        selected_ = {item};
        anchor_ = item;
    }
    bool changed = item != current_;
    current_ = item;
    scrollTo(item);
    update();
    if (changed) currentChanged.emit(item->path);
}

const FileView::Look& FileView::look() {
    if (!parts_.refresh()) return look_;
    Look l;
    const css::Style& self = parts_.get("");
    l.self = &self;
    l.text = ui::style::foreground(self);
    l.font = ui::style::font(self, theme::uiFont());
    const css::Style& hover = parts_.get("row", "hover");
    l.hover = &hover;
    l.hoverText = ui::style::foreground(hover);
    const css::Style& selected = parts_.get("row", "selected");
    l.selected = &selected;
    l.selectedText = ui::style::foreground(selected);
    const css::Style& icon = parts_.get("icon");
    l.icon = ui::style::foreground(icon);
    l.iconSelected = ui::style::foreground(parts_.get("icon", "selected"));
    l.branch = &parts_.get("branch");
    l.branchOpen = &parts_.get("branch", "open");
    l.folderAlpha = (int)std::lround(std::min(1.0, std::max(0.0, icon.number("fill-opacity", 90 / 255.0))) * 255);
    const css::Style& header = parts_.get("header");
    l.header = &header;  // (its bottom border: the line under it)
    l.headerText = ui::style::foreground(header);
    l.headerFont = ui::style::font(header, theme::uiFont());
    l.headerEdgeH = std::max(0, panel_style::px(header, "border-bottom-width", 1));
    look_ = l;
    return look_;
}

// a row's name: ★ before it when the file is a favourite, its tags after it (in the icons' colour)
void FileView::drawName(Painter& p, Rect r, const Item& it, Color c, bool selected) {
    const Look& look = this->look();
    std::string name = !it.isDir && explorer_tags::isFavourite(it.path) ? "\xe2\x98\x85 " + it.name : it.name;
    ui::style::text(p, r, AlignLeft | AlignVCenter, name, look.font, c, true);
    std::string tags = it.isDir ? "" : explorer_tags::shown(it.path);
    int used = ui::style::textWidth(look.font, name) + 8;
    if (!tags.empty() && used < r.w)
        ui::style::text(p, Rect(r.x + used, r.y, r.w - used, r.h), AlignLeft | AlignVCenter, tags, look.font,
                        selected ? look.iconSelected : look.icon, true);
}

void FileView::paint(Painter& p) {
    const Look& look = this->look();
    ui::style::box(p, rect(), *look.self);
    int vw = viewWidth();
    const Font& f = look.font;
    int scroll = bar_->value();
    int head = top();
    p.save();
    p.setClip(Rect(0, head, vw, height() - head));
    int first = std::max(0, scroll / std::max(1, rowHeight));
    for (int row = first; row < (int)rows_.size(); ++row) {
        int y = head + row * rowHeight - scroll;
        if (y >= height()) break;
        Item* it = rows_[row];
        Rect r(0, y, vw, rowHeight);
        bool sel = selected_.count(it) > 0;
        if (sel) ui::style::box(p, r, *look.selected);
        else if (it == hover_) ui::style::box(p, r, *look.hover);
        Color tc = sel ? look.selectedText : it == hover_ ? look.hoverText : look.text;
        if (mode_ == Mode::Tree) {
            int x = it->depth * indent;
            Color ic = sel ? look.iconSelected : look.icon;
            if (it->isDir && !(it->filled && it->children.empty()) &&
                !ui::style::glyph(p, RectF((float)x, (float)y, (float)indent, (float)rowHeight),
                                  it->expanded ? *look.branchOpen : *look.branch))
                ui::style::icon(p, x + (indent - 10) / 2.f, y + (rowHeight - 10) / 2.f, 10, it->expanded ? "down" : "right", ic);
            x += indent;
            if (it->isDir) folderIcon(p, (float)x, y + (rowHeight - 16) / 2.f, ic, look.folderAlpha);
            else fileIcon(p, (float)x, y + (rowHeight - 16) / 2.f, ic);
            x += 16 + 4;
            drawName(p, Rect(x, y, std::max(0, vw - x - 4), rowHeight), *it, tc, sel);
        } else {
            int c0 = std::min(col0_, std::max(40, vw - 40));
            drawName(p, Rect(4, y, std::max(0, c0 - 8), rowHeight), *it, tc, sel);
            ui::style::text(p, Rect(c0 + 6, y, std::max(0, vw - c0 - 10), rowHeight), AlignLeft | AlignVCenter, it->folder,
                            f, tc, true);
        }
    }
    p.restore();
    if (mode_ == Mode::Results) {  // the header: QHeaderView::section
        int c0 = std::min(col0_, std::max(40, vw - 40));
        int edge = look.headerEdgeH;
        ui::style::box(p, Rect(0, 0, width(), head), *look.header);  // (its bottom border: the line under it)
        Color hc = look.headerText;
        const Font& hf = look.headerFont;
        ui::style::text(p, Rect(6, 0, std::max(0, c0 - 12), head - edge), AlignLeft | AlignVCenter, "Name", hf, hc, true);
        ui::style::text(p, Rect(c0 + 6, 0, std::max(0, width() - c0 - 12), head - edge), AlignLeft | AlignVCenter,
                        "Folder", hf, hc, true);
    }
}

bool FileView::mousePress(ui::MouseEvent& e) {
    if (e.button != plat::LeftButton && e.button != plat::RightButton) return true;
    Item* it = itemAt(e.pos);
    pressItem_ = nullptr;
    pressDeferred_ = false;
    if (!it) {
        if (e.pos.y >= top() && e.button == plat::LeftButton && !(e.mods & (plat::ModCtrl | plat::ModShift))) {
            selected_.clear();  // a click below the rows: nothing selected
            update();
        }
        return true;
    }
    if (e.button == plat::LeftButton && mode_ == Mode::Tree && it->isDir) {
        int x = it->depth * indent;
        if (e.pos.x >= x && e.pos.x < x + indent) {  // the arrow: open or close it
            setExpanded(it, !it->expanded);
            return true;
        }
    }
    bool changed = it != current_;
    if (e.button == plat::RightButton) {
        if (!selected_.count(it)) {
            selected_ = {it};
            anchor_ = it;
        }
    } else if (e.mods & plat::ModCtrl) {
        if (selected_.count(it)) selected_.erase(it);
        else selected_.insert(it);
        anchor_ = it;
    } else if (e.mods & plat::ModShift) {
        selectRange(anchor_ ? anchor_ : it, it);
    } else if (selected_.count(it)) {
        pressDeferred_ = true;  // (it may be the start of dragging all of them)
    } else {
        selected_ = {it};
        anchor_ = it;
    }
    current_ = it;
    update();
    if (e.button == plat::LeftButton) {
        pressItem_ = it;
        pressPos_ = e.pos;
    }
    if (changed) currentChanged.emit(it->path);
    if (e.button == plat::RightButton) menuRequested.emit(e.globalPos);
    return true;
}

bool FileView::mouseMove(ui::MouseEvent& e) {
    Item* it = itemAt(e.pos);
    if (it != hover_) {
        hover_ = it;
        update();
    }
    if (pressItem_ && (e.buttons & plat::LeftButton)) {
        int d = std::abs(e.pos.x - pressPos_.x) + std::abs(e.pos.y - pressPos_.y);
        if (d >= 10) {  // (QApplication::startDragDistance)
            pressItem_ = nullptr;
            pressDeferred_ = false;
            std::vector<std::string> paths = selectedPaths();
            if (!paths.empty()) startDrag(explorer::fileUrls(paths));
        }
    }
    return true;
}

bool FileView::mouseRelease(ui::MouseEvent& e) {
    Item* pressed = pressItem_;
    pressItem_ = nullptr;
    if (pressed && pressDeferred_) {
        selected_ = {pressed};
        anchor_ = pressed;
        update();
    }
    pressDeferred_ = false;
    if (pressed && e.button == plat::LeftButton && itemAt(e.pos) == pressed) {
        std::string path = pressed->path;
        clicked.emit(path);
    }
    return true;
}

bool FileView::mouseDoubleClick(ui::MouseEvent& e) {
    if (e.button != plat::LeftButton) return mousePress(e);
    Item* it = itemAt(e.pos);
    if (!it) return true;
    pressItem_ = nullptr;
    pressDeferred_ = false;
    if (mode_ == Mode::Tree && it->isDir) setExpanded(it, !it->expanded);  // (expands on double-click)
    std::string path = it->path;
    doubleClicked.emit(path);
    return true;
}

bool FileView::wheel(ui::WheelEvent& e) {
    int old = bar_->value();
    bar_->setValue(old - (int)std::lround(e.dy * 3 * rowHeight));
    return true;
}

bool FileView::keyPress(ui::KeyEvent& e) {
    int n = (int)rows_.size();
    if (!n) return false;
    if (e.key == 'A' && (e.mods & plat::ModCtrl)) {
        selected_ = std::set<const Item*>(rows_.begin(), rows_.end());
        update();
        return true;
    }
    int row = current_ ? rowOf(current_) : -1;
    int page = std::max(1, (height() - top()) / std::max(1, rowHeight) - 1);
    int mods = e.mods & (plat::ModShift | plat::ModCtrl);
    switch (e.key) {
    case plat::Key_Up: row = row < 0 ? 0 : std::max(0, row - 1); break;
    case plat::Key_Down: row = std::min(n - 1, row + 1); break;
    case plat::Key_PageUp: row = std::max(0, row - page); break;
    case plat::Key_PageDown: row = std::min(n - 1, std::max(0, row) + page); break;
    case plat::Key_Home: row = 0; break;
    case plat::Key_End: row = n - 1; break;
    case plat::Key_Right:
        if (mode_ != Mode::Tree || !current_) return false;
        if (current_->isDir && !current_->expanded) {
            setExpanded(current_, true);
            update();
            return true;
        }
        if (current_->expanded && !current_->children.empty()) row = rowOf(current_->children[0].get());
        mods = 0;
        break;
    case plat::Key_Left:
        if (mode_ != Mode::Tree || !current_) return false;
        if (current_->expanded) {
            setExpanded(current_, false);
            update();
            return true;
        }
        if (current_->parent && current_->parent != &root_) row = rowOf(current_->parent);
        mods = 0;
        break;
    default:
        return false;
    }
    if (row >= 0 && row < n) setCurrent(rows_[row], mods);
    return true;
}

std::string FileView::toolTipAt(Point p) const {
    Item* it = itemAt(p);
    if (it && mode_ == Mode::Results) {
        int c0 = std::min(col0_, std::max(40, viewWidth() - 40));
        return p.x < c0 ? it->tipName : it->tipFolder;
    }
    return toolTip();
}

// =================================================================================================
// Explorer
// =================================================================================================

namespace {
// a part of a widget drawn as its style's box: the dock's title bar (ExplorerDock::title-bar), the list's (Explorer::list)
class PartBox : public ui::Widget {
public:
    PartBox(const ui::Widget& owner, std::string part) : owner_(owner), part_(std::move(part)) {}
    void paint(Painter& p) override { ui::style::box(p, rect(), owner_.computedStyle(part_)); }

private:
    const ui::Widget& owner_;
    std::string part_;
};

// a small square button of the Explorer's (--explorer-button-size)
ui::Button* smallButton(ui::Widget* parent, const std::string& text, const std::string& tip, std::function<void()> slot) {
    ui::Button* b = ui::toolButton(parent, text, std::move(slot), tip);
    int size = theme::metric("explorer-button-size", explorer::SMALL_BUTTON);
    b->setFixedSize(size, size);
    return b;
}
}  // namespace

Explorer::Explorer(std::function<void(const std::string&)> addFile_, audio::Engine& engine_, ui::Widget* parent)
    : ui::Widget(parent), addFile(std::move(addFile_)), engine(engine_), life_(std::make_shared<int>(0)) {
    setStyleType("Explorer");
    waveform = add<SampleWaveform>();
    waveform->clicked.connect([this](double f) { playFrom(f); });
    // (Explorer::waveform's height: the Exbit skin's taller one; else --sample-waveform-height, as everywhere)
    if (int waveformHeight = ui::style::px(computedStyle("waveform"), "height", 0); waveformHeight > 0)
        waveform->setFixedHeight(waveformHeight);
    // ▶ under the waveform: hear the sample shown (data/icons/play.svg, Explorer::play's height)
    int playSize = std::max(8, ui::style::px(computedStyle("play"), "height", 11));
    playButton = ui::toolButton(this, "", [this] { playFrom(0); }, "Hear the sample shown (from its start)");
    std::string playSvg;
    if (util::readFile(transport_bar::iconDir() + "/play.svg", playSvg)) playButton->setIconSvg(playSvg, playSize);
    else playButton->setText("\xe2\x96\xb6");  // (the icon's file missing: its glyph)
    playButton->setProperty("autoRaise", "true");
    playButton->addStyleClass("explorer-play");
    playButton->setFixedSize(playSize + 2, playSize + 2);  // (its 1 px edge around the icon: the keyboard focus)
    folders = explorer::loadFolders();

    // the list's box (Explorer::list): its header rows (the folders, the search, the preview's switches), the list,
    // the status and the hint
    ui::Widget* list = add<PartBox>(*this, "list");

    folderBox = list->add<ui::ComboBox>();
    folderBox->setToolTip("Folder to browse");
    folderBox->hPolicy = ui::SizePolicy::Expanding;
    // (long folder names give way to the buttons: Explorer::folder's min-width)
    folderBox->setMinimumWidth(std::max(0, ui::style::px(computedStyle("folder"), "min-width", 60)));
    folderBox->currentIndexChanged.connect([this](int) {
        if (!filling_) showFolder();
    });
    addButton = smallButton(list, "+", "Add a folder with samples", [this] { addFolder(); });
    removeButton = smallButton(list, "\xe2\x88\x92", "Remove this folder from the explorer (nothing is deleted)",
                               [this] { removeFolder(); });
    rescanButton = smallButton(list, "\xe2\x9f\xb3", "Look for new samples in the folders", [this] {
        tree->reload();  // (the tree has no watcher of its own: read it again too)
        reindex();
    });
    auto top = std::make_unique<ui::HBox>();
    top->spacing = ui::style::px(computedStyle("folder-row"), "column-gap", 3);
    top->addWidget(folderBox, 1);
    for (ui::Button* b : {addButton, removeButton, rescanButton}) top->addWidget(b);

    searchBox = list->add<ui::LineEdit>();
    searchBox->setPlaceholder("Search samples\xe2\x80\xa6");
    searchBox->setToolTip("Every word in a file's name or tags. kick OR snare: either; -loop or NOT loop: without; "
                          "tag:drums: that tag; type:midi, type:audio, type:wav: that kind");
    searchBox->setClearButton(true);
    searchBox->textChanged.connect([this](const std::string&) {  // search once typing pauses
        if (searchTimer_ >= 0) ui::App::get().cancelTimer(searchTimer_);
        std::weak_ptr<int> alive = life_;
        searchTimer_ = ui::App::get().singleShot(150, [this, alive] {
            if (!alive.lock()) return;
            searchTimer_ = -1;
            runSearch();
        });
    });
    filterButton = smallButton(list, "\xe2\x96\xbe", "Add a filter to the search: audio or MIDI files, \xe2\x98\x85 favourites, a tag", nullptr);
    filterMenu_ = std::make_unique<ui::Menu>();
    filterMenu_->aboutToShow = [this](ui::Menu* menu) {
        menu->clear();
        fillFilterMenu(*menu);
    };
    filterButton->clicked.connect([this] {  // (not setMenu: its own ▾ indicator would be drawn beside the text's)
        Point at = filterButton->mapToGlobal(Point(0, 0));
        filterMenu_->popupBelow(Rect(at.x, at.y, filterButton->width(), filterButton->height()), filterButton);
    });
    auto searchRow = std::make_unique<ui::HBox>();
    searchRow->spacing = top->spacing;
    searchRow->addWidget(searchBox, 1);
    searchRow->addWidget(filterButton);

    stack_ = list->add<Stack>();
    tree = stack_->add<FileView>(FileView::Mode::Tree);
    results = stack_->add<FileView>(FileView::Mode::Results);
    for (FileView* view : {tree, results}) {
        view->doubleClicked.connect([this](const std::string& path) { openPath(path); });
        view->clicked.connect([this](const std::string& path) { preview(path); });
        view->currentChanged.connect([this](const std::string& path) { preview(path); });
        view->menuRequested.connect([this, view](Point at) {
            std::vector<std::string> paths = view->selectedPaths();
            if (paths.empty()) return;
            fileMenu_ = std::make_unique<ui::Menu>();
            fillFileMenu(*fileMenu_, paths);
            fileMenu_->popup(at, view);
        });
    }
    results->setVisible(false);
    status = list->add<WrapLabel>();

    // the preview's switches, glyphs in the search row (their names in their tooltips)
    previewButton = smallButton(list, "\xf0\x9f\x94\x8a", "Preview: play a sample when you click it (or move to it with the arrow keys)", nullptr);
    previewButton->setCheckable(true);
    previewButton->setCheckedSilently(settings::value(explorer::PREVIEW_KEY, Json(true)).toBool(true));
    previewButton->setProperty("accent", "true");  // lit in the skin's accent colour when on
    previewButton->toggled.connect([this](bool on) { setPreviewOn(on); });
    stopButton = smallButton(list, "\xe2\x96\xa0", "Stop the preview", [this] { stopPreview(); });
    loopButton = smallButton(list, "\xe2\x9f\xb2", "Loop: play previews over and over, until \xe2\x96\xa0 or another sample", nullptr);
    loopButton->setCheckable(true);
    loopButton->setCheckedSilently(settings::value(explorer::LOOP_KEY, Json(false)).toBool(false));
    loopButton->setProperty("accent", "true");
    loopButton->toggled.connect([this](bool on) { setLoopOn(on); });
    syncButton = smallButton(list, "\xe2\x99\xa9",
                             "Sync: play loops at the song's tempo, and in its key when both keys are known (the tempo and key "
                             "from the file's acid chunk or its name, as \"Loop 120bpm Am.wav\")", nullptr);
    syncButton->setCheckable(true);
    syncButton->setCheckedSilently(settings::value(explorer::SYNC_KEY, Json(false)).toBool(false));
    syncButton->setProperty("accent", "true");
    syncButton->toggled.connect([this](bool on) { settings::set(explorer::SYNC_KEY, Json(on)); });
    for (ui::Button* b : {previewButton, loopButton, syncButton, stopButton}) searchRow->addWidget(b);

    hint = list->add<WrapLabel>("Click a sample to hear it. Drag samples onto a track, or double-click to add it at the cursor.");
    hint->setEnabled(false);  // dimmed

    const css::Style& own = computedStyle();
    ui::VBox* col = ui::vbox(this, 0, ui::style::px(own, "row-gap", 5));
    ui::style::Insets pad = ui::style::insets(own, "padding");
    col->setContentsMargins(pad.left, pad.top, pad.right, pad.bottom);
    col->addWidget(waveform);
    col->addWidget(playButton, 0, AlignLeft);
    col->addWidget(list, 1);
    const css::Style& listStyle = computedStyle("list");
    ui::VBox* inside = ui::vbox(list, 0, ui::style::px(listStyle, "row-gap", 5));
    ui::style::Insets listPad = ui::style::insets(listStyle, "padding");
    inside->setContentsMargins(listPad.left, listPad.top, listPad.right, listPad.bottom);
    inside->addLayout(std::move(top));
    inside->addLayout(std::move(searchRow));
    inside->addWidget(stack_, 1);
    inside->addWidget(status);
    inside->addWidget(hint);
    fillFolderBox();
    reindex();
}

Explorer::~Explorer() {
    ui::App& app = ui::App::get();
    if (positionTimer_ >= 0) app.cancelTimer(positionTimer_);
    if (searchTimer_ >= 0) app.cancelTimer(searchTimer_);
    if (indexCancel_) indexCancel_->store(true);
    if (similarCancel_) similarCancel_->store(true);
}

// --- folders ---

void Explorer::fillFolderBox(const std::string& current) {
    filling_ = true;
    folderBox->clear();
    for (auto& folder : folders) {
        std::string trimmed = folder;
        while (trimmed.size() > 1 && trimmed.back() == '/') trimmed.pop_back();
        std::string name = util::baseName(trimmed);
        folderBox->addItem(name.empty() ? folder : name, folder);
    }
    if (folders.empty()) folderBox->addItem("No folders yet: add one with +");
    // the track presets (presets.h): drag one onto a track, or double-click it for the selected track
    std::string presetPlace = presets::tracksFolder();  // (made when the first one is saved)
    folderBox->addItem("Presets (track presets)", presetPlace);
    // the lists: favourites, the song's samples, a collection per tag
    folderBox->addItem("\xe2\x98\x85 Favourites", ":favourites");
    folderBox->addItem("This project", ":project");
    for (const std::string& tag : explorer_tags::all())
        if (tag != explorer_tags::FAVOURITE) folderBox->addItem("# " + tag, ":tag:" + tag);
    int at = current.empty() ? -1 : folderBox->findData(current);
    folderBox->setCurrentIndexSilently(std::max(0, at));
    filling_ = false;
    removeButton->setEnabled(!folders.empty());
    showFolder();
}

void Explorer::showFolder() {
    std::string place = folderBox->currentData();
    std::string folder = isListPlace(place) ? "" : place;
    if (folder != tree->rootPath()) tree->setRootPath(folder);
    runSearch();  // (a list's files; the tree or a search's results shown)
}

void Explorer::addFolder() {
    std::string folder = ui::files::folder(window(), "Add a folder with samples", "");
    if (folder.empty()) return;
    addFolderPath(folder);
}

void Explorer::addFolderPath(const std::string& chosen) {
    std::string folder = chosen;
    while (folder.size() > 1 && folder.back() == '/') folder.pop_back();  // (os.path.normpath)
    if (std::find(folders.begin(), folders.end(), folder) == folders.end()) {
        folders.push_back(folder);
        explorer::saveFolders(folders);
        reindex();
    }
    fillFolderBox(folder);
}

void Explorer::removeFolder() {
    std::string folder = folderBox->currentData();
    auto it = std::find(folders.begin(), folders.end(), folder);
    if (it != folders.end()) {
        folders.erase(it);
        explorer::saveFolders(folders);
        fillFolderBox();
        reindex();
    }
}

// --- searching ---

void Explorer::reindex() {
    int generation = ++generation_;
    std::vector<std::string> list = folders;
    indexing = true;
    showStatus();
    if (indexCancel_) indexCancel_->store(true);  // a newer request wins
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    indexCancel_ = cancel;
    std::weak_ptr<int> alive = life_;
    std::thread([this, alive, generation, list, cancel] {
        auto found = std::make_shared<std::vector<explorer::Indexed>>(
            explorer::indexFolders(list, config::EXPLORER_MAX_FILES, cancel.get()));
        if (cancel->load()) return;
        plat::postToMain([this, alive, generation, found] {
            if (alive.lock()) onIndexed(generation, std::move(*found));
        });
    }).detach();
}

void Explorer::onIndexed(int generation, std::vector<explorer::Indexed> found) {
    if (generation != generation_) return;  // the folders changed meanwhile; a newer index is on its way
    index = std::move(found);
    indexing = false;
    runSearch();
}

bool Explorer::showingResults() const {
    return !util::trim(searchBox->text()).empty() || isListPlace(folderBox->currentData()) || !listTitle_.empty();
}

void Explorer::runSearch() {
    listTitle_.clear();
    std::string text = util::trim(searchBox->text()), place = folderBox->currentData();
    bool list = isListPlace(place);
    results->setVisible(!text.empty() || list);
    tree->setVisible(text.empty() && !list && !place.empty());
    results->clear();
    if (!text.empty() || list) {
        std::vector<explorer::Indexed> listed;  // (a list place: only its files are searched)
        if (list)
            for (const std::string& path : placeFiles(place)) listed.push_back({util::lower(util::baseName(path)), path});
        size_t total = 0;
        std::vector<std::string> paths = explorer::search(list ? listed : index, text, config::EXPLORER_MAX_RESULTS, total);
        for (auto& path : paths) results->addResult(path, explorer::resultFolder(path, folders));
        results->resizeColumnToContents();
        showStatus((long)paths.size(), (long)total);
    } else {
        showStatus();
    }
}

void Explorer::fillFilterMenu(ui::Menu& menu) {
    auto addTerm = [this](const std::string& term) {
        std::string text = util::trim(searchBox->text());
        std::vector<std::string> words = util::splitWords(text);
        if (std::find(words.begin(), words.end(), term) == words.end()) searchBox->setText(text.empty() ? term : text + " " + term);
    };
    menu.addAction("Audio files", [addTerm] { addTerm("type:audio"); });
    menu.addAction("MIDI files", [addTerm] { addTerm("type:midi"); });
    menu.addAction("\xe2\x98\x85 Favourites", [addTerm] { addTerm(std::string("tag:") + explorer_tags::FAVOURITE); });
    for (const std::string& tag : explorer_tags::all())
        if (tag != explorer_tags::FAVOURITE) menu.addAction("# " + tag, [addTerm, tag] { addTerm("tag:" + tag); });
    menu.addSeparator();
    menu.addAction("Clear the search", [this] { searchBox->setText(""); });
}

// --- lists, tags, favourites, similar sounds ---

std::vector<std::string> Explorer::placeFiles(const std::string& place) const {
    if (place == ":favourites") return explorer_tags::files(explorer_tags::FAVOURITE);
    if (util::startsWith(place, ":tag:")) return explorer_tags::files(place.substr(5));
    std::vector<std::string> paths;
    if (place == ":project" && project)
        for (const ClipPtr& clip : project_io::allAudioHolders(*project))
            if (!clip->sourcePath.empty() && util::fileExists(clip->sourcePath) &&
                std::find(paths.begin(), paths.end(), clip->sourcePath) == paths.end())
                paths.push_back(clip->sourcePath);
    return paths;
}

void Explorer::showList(const std::string& title, const std::vector<std::string>& paths) {
    results->clear();
    for (auto& path : paths) results->addResult(path, explorer::resultFolder(path, folders));
    results->resizeColumnToContents();
    results->setVisible(true);
    tree->setVisible(false);
    listTitle_ = title;
    status->setText(title);
}

void Explorer::fillFileMenu(ui::Menu& menu, const std::vector<std::string>& paths) {
    bool allFavourite = std::all_of(paths.begin(), paths.end(), [](const std::string& p) { return explorer_tags::isFavourite(p); });
    menu.addCheckable("\xe2\x98\x85 Favourite", allFavourite, [this, paths](bool on) { setFavourite(paths, on); });
    menu.addAction(paths.size() == 1 ? "Tags\xe2\x80\xa6" : "Tags of the " + std::to_string(paths.size()) + " files\xe2\x80\xa6",
                   [this, paths] { editTags(paths); });
    std::string first = paths.front();
    ui::Action* similar = menu.addAction("Find similar sounds", [this, first] { findSimilar(first); });
    similar->setEnabled(paths.size() == 1 && file_io::isSample(first) && !file_io::isMidi(first));
}

void Explorer::setFavourite(const std::vector<std::string>& paths, bool on) {
    for (const std::string& path : paths) explorer_tags::setFavourite(path, on);
    tagsChanged();
}

void Explorer::editTags(const std::vector<std::string>& paths) {
    if (paths.empty()) return;
    std::string text = explorer_tags::join(explorer_tags::of(paths.front()));
    std::string label = paths.size() == 1 ? "Tags of " + util::baseName(paths.front()) + ", with commas between them:"
                                          : "Tags of the " + std::to_string(paths.size()) + " files, with commas between them:";
    if (!ui::getText(window(), "Tags", label, text)) return;
    for (const std::string& path : paths) explorer_tags::set(path, explorer_tags::parse(text));
    tagsChanged();
}

void Explorer::tagsChanged() {
    std::string title = listTitle_;
    std::vector<std::string> listed;  // (similar sounds shown: kept)
    for (int row = 0; !title.empty() && row < results->rowCount(); ++row) listed.push_back(results->itemAtRow(row)->path);
    fillFolderBox(folderBox->currentData());  // (its collections; a list's files afresh)
    if (!title.empty()) showList(title, listed);
    tree->update();
}

void Explorer::findSimilar(const std::string& path) {
    std::vector<std::string> candidates;
    if (showingResults())
        for (int row = 0; row < results->rowCount(); ++row) candidates.push_back(results->itemAtRow(row)->path);
    else
        for (const explorer::Indexed& entry : index) candidates.push_back(entry.path);
    candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
                                    [&](const std::string& c) { return c == path || file_io::isMidi(c); }),
                     candidates.end());
    if (candidates.size() > explorer::SIMILAR_MOST) candidates.resize(explorer::SIMILAR_MOST);
    status->setText("Comparing the sound of " + util::baseName(path) + " with " + std::to_string(candidates.size()) +
                    " files\xe2\x80\xa6");
    if (similarCancel_) similarCancel_->store(true);  // a newer request wins
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    similarCancel_ = cancel;
    std::weak_ptr<int> alive = life_;
    std::thread([this, alive, path, candidates, cancel] {
        std::vector<float> target = sound_features::ofFile(path);
        std::vector<std::vector<float>> features(candidates.size());
        std::atomic<size_t> next{0};
        std::vector<std::thread> workers;  // (every core)
        for (unsigned t = 0; t < std::max(1u, std::thread::hardware_concurrency()); ++t)
            workers.emplace_back([&] {
                for (size_t i; (i = next++) < candidates.size() && !cancel->load();) features[i] = sound_features::ofFile(candidates[i]);
            });
        for (auto& worker : workers) worker.join();
        if (cancel->load()) return;
        std::vector<std::string> nearest;
        for (size_t i : sound_features::nearest(target, features, explorer::SIMILAR_SHOWN)) nearest.push_back(candidates[i]);
        util::debugf("explorer: %zu sounds like %s\n", nearest.size(), path.c_str());
        bool analysed = !target.empty();
        plat::postToMain([this, alive, path, nearest, cancel, analysed] {
            if (!alive.lock() || cancel->load()) return;
            if (!analysed) status->setText(util::baseName(path) + ": no sound to compare (silent or unreadable).");
            else showList("Sounds like " + util::baseName(path) + " (" + std::to_string(nearest.size()) + ")", nearest);
        });
    }).detach();
}

void Explorer::showStatus(long shown, long total) {
    std::string text;
    if (indexing) text = "Looking through the folders\xe2\x80\xa6";
    else if (folders.empty()) text = "Add a folder with your samples (+).";
    else if (shown < 0)
        text = std::to_string(index.size()) + " samples in " + std::to_string(folders.size()) + " folder" +
               (folders.size() != 1 ? "s" : "");
    else if (total == 0) text = "No samples found.";
    else text = std::to_string(total) + " found" + (shown < total ? ", showing the first " + std::to_string(shown) : "");
    status->setText(text);
}

// --- previewing ---

void Explorer::setPreviewOn(bool on) {
    settings::set(explorer::PREVIEW_KEY, Json(on));
    if (!on) stopPreview();
}

void Explorer::setLoopOn(bool on) {
    settings::set(explorer::LOOP_KEY, Json(on));
    std::shared_ptr<audio::PreviewVoice> voice = engine.previewVoice();
    if (voice_ && voice == voice_) voice->loop = on;  // the preview playing now follows at once
}

void Explorer::preview(const std::string& path, bool hearAnyway) {
    if (path.empty() || !file_io::isSample(path) || !util::fileExists(path) || util::isDir(path)) return;
    double now = ui::App::get().now();
    if (lastPreviewPath_ == path && now - lastPreviewTime_ < explorer::REPEAT_GAP_S) return;  // (a press and its click both ask)
    lastPreviewPath_ = path;
    lastPreviewTime_ = now;
    hearAnyway_ = hearAnyway;
    int generation = ++previewGeneration_;
    int sr = engine.sr;
    // ♩ Sync: the song's tempo where it is heard, and its key (major or minor; another scale: its root)
    double songBpm = 0;
    key_detect::FileKey songKey;
    if (syncButton->isChecked() && project) {
        songBpm = project->timing.map()->bpmAt((double)engine.heardPos() / sr);
        const std::string& scale = project->timing.scale;
        if (!scale.empty()) songKey = {project->timing.key, scale == "Minor" ? 1 : scale == "Major" ? 0 : -1};
    }
    std::string playedFor = path + "|" + std::to_string(songBpm) + "|" + std::to_string(songKey.key) + std::to_string(songKey.minor);
    AudioPtr have = shownPath_ == path && shownSr_ == sr ? shownAudio_ : nullptr;
    if (have && playedFor == playedFor_) {
        onPreviewLoaded(generation, path, have, playedAudio_, playedFor, "");
        return;
    }
    std::weak_ptr<int> alive = life_;
    std::thread([this, alive, generation, path, sr, have, songBpm, songKey, playedFor] {
        AudioPtr audio = have;
        std::string error, what;
        if (!audio && !file_io::loadPlayable(path, sr, audio, error)) audio.reset();  // unreadable: no waveform, stay silent
        AudioPtr played = songBpm > 0 ? explorer::synced(path, audio, sr, songBpm, songKey, what) : audio;
        plat::postToMain([this, alive, generation, path, audio, played, playedFor, what] {
            if (alive.lock()) onPreviewLoaded(generation, path, audio, played, playedFor, what);
        });
    }).detach();
}

void Explorer::onPreviewLoaded(int generation, const std::string& path, AudioPtr audio, AudioPtr played,
                               const std::string& playedFor, const std::string& what) {
    if (generation != previewGeneration_) return;  // only the latest one asked for
    if (shownPath_ != path || shownAudio_ != audio) {
        shownPath_ = path;
        shownSr_ = engine.sr;
        shownAudio_ = audio;
        waveform->setAudio(audio, util::baseName(path), engine.sr);
    }
    playedAudio_ = played;
    playedFor_ = playedFor;
    if (!what.empty()) status->setText(what);
    if (played && (previewButton->isChecked() || hearAnyway_)) playFrom(0.0);
}

void Explorer::playFrom(double fraction) {
    AudioPtr audio = playedAudio();
    if (!audio) return;
    int64_t first = (int64_t)(fraction * audio->frames());
    engine.preview(audio, first, loopButton->isChecked(), config::PREVIEW_GAIN);  // (a loop starts over from the beginning)
    voice_ = engine.previewVoice();
    ui::App& app = ui::App::get();
    if (positionTimer_ >= 0) app.cancelTimer(positionTimer_);
    std::weak_ptr<int> alive = life_;
    positionTimer_ = app.every(30, [this, alive] {
        if (alive.lock()) showPosition();
    });
    showPosition();
}

void Explorer::showPosition() {
    AudioPtr audio = playedAudio();
    if (!voice_ || engine.previewVoice() != voice_ || !audio || audio->frames() == 0) {
        voice_.reset();
        if (positionTimer_ >= 0) ui::App::get().cancelTimer(positionTimer_);
        positionTimer_ = -1;
        waveform->setPosition(std::nullopt);
        return;
    }
    waveform->setPosition(std::min(1.0, (double)voice_->pos.load() / audio->frames()));
}

void Explorer::stopPreview() {
    ++previewGeneration_;  // a preview still loading won't start either
    engine.stopPreview();
    showPosition();
}

void Explorer::openPath(const std::string& path) {
    if (openPreset && presets::isTrackPresetFile(path)) {  // (a track preset: onto the selected track)
        openPreset(path);
        return;
    }
    if (!path.empty() && file_io::isSample(path) && util::fileExists(path) && !util::isDir(path) && addFile) addFile(path);
}

void Explorer::presetsChanged() {
    if (!tree->rootPath().empty() && util::startsWith(tree->rootPath(), presets::tracksFolder())) tree->reload();
}

// ============================================================================================
// ExplorerDock
// ============================================================================================

ExplorerDock::ExplorerDock(ui::Widget* content, std::function<void()> onClose) {
    auto* col = ui::vbox(this, 0, 0);
    setStyleType("ExplorerDock");
    auto* bar = bar_ = add<PartBox>(*this, "title-bar");  // (none in the default look; a caption bar's gradient…)
    row_ = ui::hbox(bar, 0, 0);
    auto* row = row_;
    row->setContentsMargins(6, 0, 2, 0);
    auto* title = title_ = bar->add<ui::Label>("Explorer");
    row->addWidget(title, 1);
    auto* x = close_ = bar->add<ui::Button>("✕");
    x->setStyle(ui::Button::Style::Tool);
    x->setProperty("autoRaise", "true");
    x->setToolTip("Close the Explorer (View → Explorer, Ctrl+E shows it again)");
    x->clicked.connect(std::move(onClose));
    row->addWidget(x);
    col->addWidget(bar);
    adopt(std::unique_ptr<ui::Widget>(content));
    col->addWidget(content, 1);
    fit();
}

// the title bar's and the ✕'s sizes from the skin (--dock-title-height, --dock-close-size), the room around the
// title and ✕ (ExplorerDock::title-bar's padding); its title in the bar's color and font, when it sets them (else
// the Label's own)
void ExplorerDock::fit() {
    int gen = theme::styles().generation();
    if (gen != titled_) {
        titled_ = gen;
        css::Style own = panel_style::declared(*this, "title-bar");
        if (own.has("color")) title_->setColor(ui::style::color(own, "color", title_->color()));
        else title_->clearColor();
        title_->clearFont();
        if (own.has("font-family") || own.has("font-size") || own.has("font-weight"))
            title_->setFont(ui::style::font(own, title_->font()));
        bar_->update();
    }
    ui::styleRoom(row_, computedStyle("title-bar"));
    int h = theme::metric("dock-title-height", 22), x = theme::metric("dock-close-size", 18);
    bar_->setVisible(h > 0);  // (a skin without one: the Exbit skin; View → Explorer hides it)
    if (h > 0 && (bar_->minimumSize().y != h || bar_->maximumSize().y != h)) bar_->setFixedHeight(h);
    if (close_->minimumSize() != Point(x, x) || close_->maximumSize() != Point(x, x)) close_->setFixedSize(x, x);
}
