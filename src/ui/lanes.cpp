#include "ui/lanes.h"

#include <algorithm>

#include "model/routing.h"
#include "ui/theme.h"

namespace lanes {

namespace {
void automationLanes(std::vector<Lane>& out, int& y, const TrackPtr& track) {
    if (!track->showAutomation) return;
    for (auto& a : track->automation) {
        Lane al;
        al.top = y;
        al.height = a->height;
        al.automation = a;
        al.owner = track;
        out.push_back(al);
        y += a->height;
    }
}
}  // namespace

std::vector<Lane> layout(const Project& project, int top) {
    std::vector<Lane> out;
    int y = top;
    const int takeH = takeHeight();
    std::vector<GroupPtr> open;  // the headers above the track now: outer first (nested groups)
    for (auto& track : project.tracks) {
        std::vector<GroupPtr> path;  // its groups, outer first
        for (GroupPtr g = track->group; g && path.size() < 1000; g = std::atomic_load(&g->parent)) path.insert(path.begin(), g);
        size_t same = 0;
        while (same < open.size() && same < path.size() && open[same] == path[same]) same++;
        open.resize(same);
        bool hidden = false;  // (inside a folded group)
        for (size_t k = 0; k < same; k++) hidden = hidden || path[k]->folded;
        for (size_t k = same; k < path.size(); k++) {
            const GroupPtr& g = path[k];
            open.push_back(g);
            if (!hidden) {
                Lane l;
                l.top = y;
                l.height = headerHeight(*g);
                l.group = g;
                out.push_back(l);
                y += l.height;
                if (routing::busOn(*g)) automationLanes(out, y, g->bus);  // (its bus's, under its header)
            }
            hidden = hidden || g->folded;
        }
        if (hidden) continue;
        Lane l;
        l.top = y;
        l.height = track->height;
        l.track = track;
        out.push_back(l);
        y += track->height;
        automationLanes(out, y, track);
        if (track->showTakes) {
            for (auto& take : track->takes) {
                Lane tl;
                tl.top = y;
                tl.height = takeH;
                tl.take = take;
                tl.owner = track;
                out.push_back(tl);
                y += takeH;
            }
        }
    }
    Lane master;
    master.top = y;
    master.height = 0;  // (the master is at the top now: under the ruler, lanes.h; this is where the lanes end)
    out.push_back(master);
    return out;
}

namespace {
int scopeHeight = 0;
bool tempoShown = false;
bool signatureShown = false;
}

bool tempoLaneShown() { return tempoShown; }
void setTempoLaneShown(bool on) { tempoShown = on; }
int tempoLaneHeight() { return tempoShown ? theme::metric("--tempo-lane-height", config::TEMPO_LANE_H) : 0; }
bool signatureLaneShown() { return signatureShown; }
void setSignatureLaneShown(bool on) { signatureShown = on; }
int signatureLaneHeight() {
    return signatureShown ? theme::metric("--signature-lane-height", config::SIGNATURE_LANE_H) : 0;
}
int tempoLaneTop() { return masterHeight(); }
int signatureLaneTop() { return tempoLaneTop() + tempoLaneHeight(); }
int masterLanesTop() { return signatureLaneTop() + signatureLaneHeight(); }
std::vector<Lane> masterLanes(const Project& project) {
    std::vector<Lane> out;
    int y = masterLanesTop(), h = tempoLaneHeight();  // (0 while hidden: none)
    for (auto& a : project.master->automation)
        if (h > 0) {
            Lane l;
            l.top = y;
            l.height = h;
            l.automation = a;
            l.owner = project.master;
            out.push_back(l);
            y += h;
        }
    return out;
}
// (the master's two lanes: model.h)
int lanesTop() { return masterLanesTop() + 2 * tempoLaneHeight() + dividerHeight(); }
int dividerHeight() { return theme::metric("--master-divider-height", 0); }

int masterHeight() { return rulerHeight() + scopeHeight; }
int groupHeight() { return theme::metric("--group-height", config::GROUP_H); }
int headerHeight(const Group& g) { return routing::busOn(g) ? std::max(groupHeight(), g.bus->height) : groupHeight(); }
int takeHeight() { return theme::metric("--take-height", config::TAKE_H); }
int rulerHeight() { return theme::metric("--ruler-height", config::RULER_H); }

void setMasterScopeHeight(int px) { scopeHeight = px > 0 ? px : 0; }

}  // namespace lanes
