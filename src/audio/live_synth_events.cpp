// The built-in synth's tracks played block by block (the audio thread's side of live_synth_tracks.h).
#include <algorithm>

#include "audio/automation.h"
#include "audio/live_synth_tracks.h"
#include "audio/midi_cc.h"

namespace live_synth {

// MIDI messages as the synth's events, sorted by frame
void toEvents(const plugin_audio::MidiMsg* messages, size_t count, int frames, std::vector<subsynth::NoteEvent>& out) {
    using plugin_audio::MidiMsg;
    using subsynth::NoteEvent;
    out.clear();
    for (size_t i = 0; i < count; i++) {
        const MidiMsg& m = messages[i];
        NoteEvent e;
        e.frame = (int)std::min<int64_t>(std::max(0, frames - 1), std::max<int64_t>(0, m.frame));
        e.key = std::min(127, std::max(0, m.pitch));
        e.channel = m.channel & 15;
        switch (m.type) {
            case MidiMsg::NoteOn:
                e.kind = m.velocity > 0 ? NoteEvent::On : NoteEvent::Off;
                e.velocity = std::min(127, std::max(1, m.velocity));
                e.pan = m.pan, e.fine = m.fine, e.slide = m.slide;
                break;
            case MidiMsg::NoteOff: e.kind = NoteEvent::Off; break;
            case MidiMsg::AllOff: e.kind = NoteEvent::AllOff; break;
            case MidiMsg::PitchBend: e.kind = NoteEvent::Bend, e.value = m.value < 0 ? m.value / 8192.0 : m.value / 8191.0; break;
            case MidiMsg::Pressure: e.kind = NoteEvent::Pressure, e.value = std::min(127, std::max(0, m.value)) / 127.0; break;
            case MidiMsg::Control:
                if (m.pitch == midi_cc::MOD_WHEEL) {
                    e.kind = NoteEvent::ModWheel, e.value = std::min(127, std::max(0, m.value)) / 127.0;
                } else if (m.pitch == 74 || m.pitch == 6 || m.pitch == 100 || m.pitch == 101) {  // (timbre; MPE's RPNs)
                    e.kind = NoteEvent::Control, e.value = std::min(127, std::max(0, m.value));
                } else {
                    continue;
                }
                break;
        }
        if (out.size() == out.capacity()) break;  // (full: never grown here)
        out.push_back(e);
        // (by frame: insertion keeps equal frames in their order and needs no memory)
        for (size_t k = out.size() - 1; k > 0 && out[k - 1].frame > out[k].frame; k--) std::swap(out[k - 1], out[k]);
    }
}

// each synth lane with points, at the block's start (the lanes of the track's own controls named for the synth)
int automated(const Track& track, bool hasStart, int64_t start, int sr, subsynth::Automated* out, int room) {
    if (!hasStart || room <= 0) return 0;
    auto lanes = track.automation.get();
    const PluginSlot* controls = track.controls.get();
    int count = 0;
    for (auto& lane : *lanes) {
        if (count == room) break;
        if (lane->slot.get() != controls || lane->touched.load(std::memory_order_acquire)) continue;
        const int what = subsynth::laneOf(lane->param);
        auto points = lane->points.get();
        if (what < 0 || points->empty()) continue;
        out[count++] = {what, automation::valueAt(*points, (double)start / sr)};
    }
    return count;
}

// the events played on the synth, in pieces of at most PIECE frames
void play(subsynth::LiveSynth& synth, const subsynth::PatchPtr& patch, const std::vector<subsynth::NoteEvent>& events,
          float* left, float* right, int frames, double beatSeconds, int bendRange, const subsynth::Automated* automated,
          int automatedCount) {
    double range = std::min(24, std::max(1, bendRange));
    size_t first = 0;
    for (int done = 0; done < frames; done += PIECE) {
        int n = std::min(PIECE, frames - done);
        size_t last = first;
        while (last < events.size() && events[last].frame < done + n) last++;
        // (each piece's events timed from its own start: a copy only when there are pieces, which is rare)
        if (done == 0) {
            synth.render(patch, events.data(), (int)(last - first), left, right, n, beatSeconds, range, automated,
                         automatedCount);
        } else {
            // shortcut: at most 64 events in a later piece (buffers over PIECE frames); grow it if such buffers get busy
            subsynth::NoteEvent piece[64];
            int count = 0;
            for (size_t i = first; i < last && count < 64; i++) piece[count] = events[i], piece[count++].frame -= done;
            synth.render(patch, piece, count, left + done, right + done, n, beatSeconds, range, automated, automatedCount);
        }
        first = last;
    }
}

}  // namespace live_synth
