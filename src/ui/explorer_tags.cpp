#include "ui/explorer_tags.h"

#include <algorithm>
#include <map>
#include <set>

#include "core/util.h"

namespace explorer_tags {

const char* const KEY = "explorer/tags";
const char* const FAVOURITE = "favourite";

namespace {

using Store = std::map<std::string, std::vector<std::string>>;
Store storeFromSettings() {
    Store tagsByPath;
    Json stored = settings::get(KEY);  // (a copy: the settings may change)
    for (auto& [path, tags] : stored.members()) {
        std::vector<std::string> words;
        for (const Json& tag : tags.items())
            if (tag.isString()) words.push_back(tag.toString());
        if (!words.empty()) tagsByPath[path] = words;
    }
    return tagsByPath;
}

// the tags, read from the settings when first asked
Store& store() {
    static Store tagsByPath = storeFromSettings();
    return tagsByPath;
}

// the store written back to the settings
void save() {
    Json object = Json::object();
    for (auto& [path, tags] : store()) {
        std::vector<Json> items(tags.begin(), tags.end());
        object.set(path, Json::array(items));
    }
    settings::set(KEY, object);
}

}  // namespace

std::vector<std::string> of(const std::string& path) {
    auto found = store().find(path);
    return found == store().end() ? std::vector<std::string>{} : found->second;
}

void set(const std::string& path, const std::vector<std::string>& tags) {
    std::vector<std::string> cleaned = parse(join(tags));
    if (cleaned.empty()) store().erase(path);
    else store()[path] = cleaned;
    util::debugf("explorer: tags of %s: %s\n", path.c_str(), join(cleaned).c_str());
    save();
}

std::vector<std::string> parse(const std::string& text) {
    std::vector<std::string> tags;
    for (const std::string& piece : util::split(text, ',')) {
        std::string tag = util::lower(util::trim(piece));
        if (!tag.empty() && std::find(tags.begin(), tags.end(), tag) == tags.end()) tags.push_back(tag);
    }
    return tags;
}

std::string join(const std::vector<std::string>& tags) {
    std::string text;
    for (const std::string& tag : tags) text += (text.empty() ? "" : ", ") + tag;
    return text;
}

bool isFavourite(const std::string& path) {
    std::vector<std::string> tags = of(path);
    return std::find(tags.begin(), tags.end(), FAVOURITE) != tags.end();
}

void setFavourite(const std::string& path, bool on) {
    std::vector<std::string> tags = of(path);
    tags.erase(std::remove(tags.begin(), tags.end(), FAVOURITE), tags.end());
    if (on) tags.insert(tags.begin(), FAVOURITE);
    set(path, tags);
}

std::string shown(const std::string& path) {
    std::string text;
    for (const std::string& tag : of(path))
        if (tag != FAVOURITE) text += (text.empty() ? "#" : " #") + tag;
    return text;
}

std::vector<std::string> all() {
    std::set<std::string> every;
    for (auto& [path, tags] : store()) every.insert(tags.begin(), tags.end());
    return std::vector<std::string>(every.begin(), every.end());
}

std::vector<std::string> files(const std::string& tag) {
    std::vector<std::string> paths;
    for (auto& [path, tags] : store())
        if (std::find(tags.begin(), tags.end(), tag) != tags.end() && util::fileExists(path)) paths.push_back(path);
    std::stable_sort(paths.begin(), paths.end(), [](const std::string& a, const std::string& b) {
        return util::lower(util::baseName(a)) < util::lower(util::baseName(b));
    });
    return paths;
}

void reload() { store() = storeFromSettings(); }

}  // namespace explorer_tags
