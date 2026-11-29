// The built-in synth's tracks given their LiveSynths (the main thread's side of live_synth_tracks.h).
#include "audio/live_synth_tracks.h"

#include <algorithm>

#include "core/util.h"

namespace live_synth {

// does the track play its synth patch in real time?
bool playsLive(const Track& track) {
    return track.kind == Kind::Midi && !track.needsInstrument && subsynth::plays(track);
}

// a LiveSynth prepared for `sr`
std::shared_ptr<subsynth::LiveSynth> make(int sr) {
    auto synth = std::make_shared<subsynth::LiveSynth>();
    synth->prepare(sr, PIECE);
    return synth;
}

// every track playing the synth given its LiveSynth, the others' let go (through `keep`)
void update(Project& project, int sr, std::vector<std::weak_ptr<Track>>& given, const Keep& keep) {
    auto letGo = [&](Track& track, const char* why) {
        std::shared_ptr<subsynth::LiveSynth> old = std::atomic_load(&track.liveSynth);
        if (!old) return;
        std::atomic_store(&track.liveSynth, std::shared_ptr<subsynth::LiveSynth>());
        keep(old);
        util::debugf("synth: \"%s\" lets go of its live synth (%s)\n", track.name.c_str(), why);
    };
    std::vector<std::weak_ptr<Track>> playing;
    for (const TrackPtr& track : project.tracks) {
        if (!playsLive(*track)) {
            letGo(*track, "it plays something else");
            continue;
        }
        std::shared_ptr<subsynth::LiveSynth> synth = std::atomic_load(&track->liveSynth);
        if (!synth || synth->sampleRate() != sr) {
            std::shared_ptr<subsynth::LiveSynth> made = make(sr);
            std::atomic_store(&track->liveSynth, made);
            if (synth) keep(synth);
            util::debugf("synth: \"%s\" plays live at %d Hz\n", track->name.c_str(), sr);
            synth = made;
        }
        synth->idle();
        playing.push_back(track);
    }
    for (const std::weak_ptr<Track>& was : given)  // (deleted, or a project opened in its place)
        if (TrackPtr track = was.lock(); track && !project.tracks.contains(track)) letGo(*track, "it was removed");
    given.swap(playing);
}

}  // namespace live_synth
