#include "model/midi_envelopes.h"

#include <algorithm>
#include <cmath>

#include "audio/automation.h"

namespace midi_envelopes {

// a controller's name as menus and lists show it
std::string controllerName(int controller) {
    if (controller == PITCH_BEND) return "Pitch bend";
    const char* known = controller == 1 ? "Modulation" : controller == 2 ? "Breath" : controller == 7 ? "Volume"
                        : controller == 10 ? "Pan" : controller == 11 ? "Expression" : controller == 64 ? "Sustain"
                        : controller == 71 ? "Resonance" : controller == 74 ? "Brightness" : nullptr;
    return "CC " + std::to_string(controller) + (known ? std::string(" (") + known + ")" : "");
}

// an envelope's value as its MIDI message carries it
int messageValue(int controller, double value) {
    value = std::min(1.0, std::max(0.0, value));
    if (controller != PITCH_BEND) return (int)std::lround(value * 127);
    double centred = value * 2 - 1;
    return (int)std::lround(centred < 0 ? centred * 8192 : centred * 8191);
}

// the envelope at a timeline frame of its clip: its time from the notes' time 0, wrapped by its loop
double valueAt(const Clip& clip, const MidiEnvelope& envelope, int64_t frame, int sr) {
    double seconds = (double)(frame - clip.start + clip.offset) / sr;
    double loop = envelope.loopS > 0 ? envelope.loopS : clip.loop && clip.lengthS > 0 ? clip.lengthS : 0;
    if (loop > 0) seconds = std::fmod(std::max(0.0, seconds), loop);
    return automation::valueAt(envelope.points, seconds);
}

// a message put among the others by its frame (after the all-notes-off at the start, before notes at that frame)
static void insertInOrder(plugin_audio::Messages& out, const plugin_audio::MidiMsg& message) {
    auto at = std::find_if(out.begin(), out.end(), [&](const plugin_audio::MidiMsg& m) {
        return m.type != plugin_audio::MidiMsg::AllOff && m.frame >= message.frame;
    });
    out.insert(at, message);
}

// the clips' envelope messages for a buffer
void addMessages(const Clip* const* clips, size_t count, bool hasStart, int64_t start, int frames, int sr,
                 plugin_audio::Messages& out) {
    if (!hasStart) return;
    const int64_t end = start + frames;
    for (size_t k = 0; k < count; ++k) {
        const Clip& clip = *clips[k];
        Envelopes envelopes = std::atomic_load(&clip.midiEnvelopes);
        if (!envelopes || clip.kind != Kind::Midi) continue;
        int64_t from = std::max(start, clip.start), until = std::min(end, clip.end());
        for (const MidiEnvelope& envelope : *envelopes) {
            if (envelope.points.empty()) continue;
            plugin_audio::MidiMsg message;
            message.type = envelope.controller == PITCH_BEND ? plugin_audio::MidiMsg::PitchBend : plugin_audio::MidiMsg::Control;
            message.pitch = envelope.controller;  // (a control change's number, as the live controls carry it)
            for (int64_t frame = from; frame < until; frame += STEP) {
                message.frame = frame - start;
                message.value = messageValue(envelope.controller, valueAt(clip, envelope, frame, sr));
                insertInOrder(out, message);
            }
            if (envelope.controller == PITCH_BEND && clip.end() >= start && clip.end() < end) {  // (let go at its end)
                message.frame = clip.end() - start;
                message.value = 0;
                insertInOrder(out, message);
            }
        }
    }
}

// the envelopes as a project file keeps them
Json describe(const std::vector<MidiEnvelope>& envelopes) {
    Json list = Json::array();
    for (const MidiEnvelope& envelope : envelopes) {
        Json points = Json::array();
        for (const AutoPoint& p : envelope.points)
            points.push(p.bend != 0 ? Json::array({Json(p.t), Json(p.v), Json(p.bend)}) : Json::array({Json(p.t), Json(p.v)}));
        Json entry = Json::object({{"controller", Json(envelope.controller)}, {"points", points}});
        if (envelope.loopS > 0) entry.set("loop", Json(envelope.loopS));
        list.push(entry);
    }
    return list;
}

// the envelopes a project file keeps (none, or anything unreadable: null)
Envelopes read(const Json& entries) {
    std::vector<MidiEnvelope> envelopes;
    for (const Json& entry : entries.items()) {
        if (!entry.isObject()) continue;
        MidiEnvelope envelope;
        envelope.controller = std::min(PITCH_BEND, std::max(0, (int)entry.integer("controller", 1)));
        envelope.loopS = std::max(0.0, entry.num("loop", 0.0));
        Automation lane;  // (kept in time order, values within 0…1, bends within -1…1, as a lane's)
        std::vector<AutoPoint> points;
        for (const Json& p : entry["points"].items())
            if (p.isArray() && (p.size() == 2 || p.size() == 3) && p[size_t(0)].isNumber() && p[size_t(1)].isNumber())
                points.push_back({p[size_t(0)].toDouble(), p[size_t(1)].toDouble(),
                                  p.size() == 3 && p[size_t(2)].isNumber() ? p[size_t(2)].toDouble() : 0.0});
        lane.setPoints(std::move(points));
        envelope.points = lane.points.copy();
        envelopes.push_back(std::move(envelope));
    }
    if (envelopes.empty()) return nullptr;
    return std::make_shared<const std::vector<MidiEnvelope>>(std::move(envelopes));
}

}  // namespace midi_envelopes
