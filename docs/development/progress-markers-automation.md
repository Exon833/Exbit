# Progress: markers, automation and clip envelopes (wave 1)

Sources: docs/research/fl-studio-editing-arrangement.md §5, fl-studio-mixer-effects-audio.md §6,
ableton-session-arrangement.md §2, §9, §14; Image-Line's Playlist manual (time marker actions).

## Done
- Markers you can jump to (model/markers.h): Edit → Markers → Add a marker at the playhead (Ctrl+Shift+M),
  Previous / Next marker (Alt+← / Alt+→), Loop to the next marker, Go to marker 1–9 (Alt+1…9). Menu entries:
  commands in the palette and the keymap, in the window and the TUI.
- Marker actions (right-click a marker → Action): Loop (the section loops at the next marker), Skip, Pause,
  Start (Back to the start goes there). The transport jumps at the exact frame (Engine::advance). Saved beside the
  markers ("marker_actions"), so older versions still read the markers. Test: tests/test_markers.cpp.
- Mixer lanes (audio/automation.h MIXER LANES): Mute, "Send: <return>" on the track's controls; "Slot mix" and
  "Slot on" on each effect. Chooser, drawing, TUI text, Write from the M button, the sends' knobs and the FX
  window's Mix fader / bypass. Test: tests/test_mixer_automation.cpp.
- MIDI clip envelopes (model/midi_envelopes.h): CC 0…127 and pitch bend per MIDI clip, linked to the clip's loop or
  unlinked (own length); sent to VST instruments, the live built-in synth and External synths; drawn over the clip;
  edited in right-click → MIDI envelopes… (window and TUI); saved; undone. Test: tests/test_midi_envelopes.cpp.
- Cut time (Ctrl+Shift+X) and Paste time (Ctrl+Shift+V) in the Edit menu (model/song_time.h HeldTime).
  Test: tests/test_time_clipboard.cpp.

## Left for wave 2
- Clip launcher / Session view, multiple arrangements, groove pool (out of this wave's scope).
- Marker jumps queued to the next bar (FL's live mode) and MIDI-learning the marker commands (MIDI learn's owner).
- Clip envelopes for any device parameter (Live's "any parameter"), and drawing envelopes with the mouse on the clip.
- Envelopes heard through instruments rendered ahead of time (classic synth, sampler, Pad Kit).
