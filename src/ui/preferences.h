// Options from the Options menu, remembered between runs (preferences.py). Most of them trade
// detail for lower CPU use; see MainWindow::buildOptionsMenu(). Stored in the settings as
// "options/<name>", as the Python program's QSettings keys.
#pragma once
#include <map>
#include <string>

#include "core/json.h"
#include <vector>

namespace prefs {
// frames per audio buffer; 0 = the driver's own setting
const std::vector<int>& bufferSizes();
// screen updates per second for the playhead and meters
const std::vector<int>& refreshRates();
// % (Options → Interface size; main() applies it at the start)
const std::vector<int>& interfaceSizes();
// the interface size chosen (%, one of interfaceSizes()), read before the program's window exists
int interfaceScale();
// Options → Window frames: Exbit's own (true) or the system's, read before the program's window exists
bool ownWindowFrames();
// Options → Window frames → Transparency (on by default), read before the program's window exists
bool transparentWindows();
}  // namespace prefs

struct Preferences {
    std::string driverType = "PulseAudio";  // audio/devices.h driverTypes(); a missing type falls back to another
    std::string deviceName;                 // output device to open; "" or a missing one = the type's default
    bool wasapiExclusive = false;           // (kept for the settings' sake: "exclusive" where a driver has it)
    int bufferSize = 512;
    int processingCores = 0;                // the tracks worked out on this many cores; 0 = all (Engine::cores)
    bool levelMeters = true;
    bool loudnessMeters = true;
    int loudnessTarget = -14;               // Options → Loudness target: the master's LUFS chip and bar measure against it
    int refreshFps = 60;
    bool metronome = false;
    std::string skin = "Exbit";             // a skin's name, or "Automatic" (skin::AUTOMATIC: Dark or Light, as the system)
    int gridContrast = 100;                 // Options → Grid contrast: % of the grid lines' distance from the lane
    std::string skinAdjustments;            // Options → Skin → Adjust colours…: skin::Adjustments::toText ("" = none)
    int overviewH = 44;
    int overview = -1;                      // View → Project overview: 1 shown, 0 hidden, -1 as the skin says (--overview-shown)
    bool randomTrackColors = false;
    bool clipsFollowTrack = false;
    bool roundedCorners = true;
    std::string recordInput = "1";          // "1" (mono) or "1/2" (a pair)
    int countInBars = 0;
    bool loopTakes = true;                  // recording audio with the loop on: a take each pass (ui/recording.h)
    bool midiLoopTakes = false;             // recording MIDI round the loop: each pass a take (else merged into one clip)
    bool lowLatencyMonitoring = false;      // Options → Audio properties: effects with look-ahead left out while recording
    bool recordEffectsNotes = false;        // recording MIDI keeps the notes the track's MIDI effects make, not the keys
    std::string vst2Folders;                // separated by "|"
    std::string winePrefixes;               // the Wine prefixes Windows plugins are found in, separated by "|"
                                            // (not set yet: the default prefix, ~/.wine, if there is one)
    std::string winePrograms;               // …the wine program chosen for some of them: JSON {"prefix": "program"}
                                            // (the others: automatic, wine::winePathFor)
    std::string midiInput;                  // the MIDI keyboard played into the selected MIDI track; "" = none
                                            // (before MIDI ports: turned on in them, midi_input::savedName)
    std::string midiPorts;                  // Options → MIDI ports…: JSON (midi_ports::Hub::settings); "" = none yet
    std::string sync = "Internal";          // the transport bar's Sync ▾: "Internal", "MIDI clock", "JACK" (midi_sync.h)
    bool computerKeyboard = false;          // the computer keyboard plays the selected MIDI track
    int keyboardOctave = 4;                 // …its A key plays C of this octave (C4 = MIDI note 60)
    int keyboardVelocity = 100;             // …at this velocity (1…127)
    std::string recentProjects;             // the last projects opened or saved, newest first (a JSON list; templates.h)
    std::string defaultTemplate;            // the template new projects start from; "" = an empty project
    std::string renderFormat = "WAV, 24-bit (*.wav)";  // File → Render…: the format chosen last (mix_export)
    std::string renderNormalize = "Off: as it is";     // …and the normalizing
    std::string favouritePlugins;           // the effect chooser's favourites, "path|plugin name" a line
    std::string recentPlugins;              // …and the plugins chosen last, newest first
    std::string recordOffsets;              // Options → Recording offset: JSON {"driver|device": ms}
    bool trackCpu = false;                  // Options → CPU per track
    bool tempoLane = true;                  // View → Tempo lane: the tempo lane shown under the ruler ("Master - BPM")
    bool signatureLane = false;             // View → Time signature lane: the time-signature lane under it
    std::string scope;                      // the master scope's options: JSON (ScopeSettings::toJson); "" the defaults
    int interfaceScale = 100;               // % the whole interface is drawn at (from the next start: main.cpp)
    bool nativeWayland = true;              // (the Python program's Qt-on-Wayland choice; kept for its settings)
    bool reloadCrashedPlugins = false;      // a Windows plugin whose Wine host crashed is started afresh by itself
    std::string ghostNotes = "all";         // the MIDI editor shows other clips' notes: "all" tracks, this "track", or "off"
    bool statusHints = true;                // Options → Hints in the status bar: the first line of the tooltip under the pointer
    bool screenReader = false;              // Options → Screen-reader mode (terminal): exbit --tui's cursor on the focus, no redraws between keys
    bool warpNewFiles = false;              // Options → Warp new audio files: dropped in, their tempo detected and warp on
    std::string windowFrames = "own";       // Options → Window frames: "own" (drawn by Exbit, as the skin says) or "system"
    bool transparency = true;               // Options → Window frames → Transparency: windows may be see-through
    bool discordPresence = true;            // Options → Discord status → Show in Discord (on unless turned off and saved)
    std::string discordApplicationId;       // …the Discord application's ID (made in Discord's developer portal); "" = none

    std::vector<std::string> vst2List() const;
    void setVst2List(const std::vector<std::string>& folders);
    std::vector<std::string> wineList() const;
    void setWineList(const std::vector<std::string>& prefixes);
    std::map<std::string, std::string> wineProgramMap() const;
    void setWineProgramMap(const std::map<std::string, std::string>& programs);
    static Preferences load();
    void save() const;  // (writes only the values changed since load() or the last save())

private:
    mutable std::map<std::string, Json> known_;  // key (without "options/") -> the value in the settings
};
