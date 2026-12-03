# Progress: control, export and monitoring (wave 1)

From docs/research/ableton-mixing-groove-control.md (items 2, 3, 4) and fl-studio-instruments-workflow.md
(items 7, 8, 9, 12).

## Done

- MIDI learn beyond absolute CCs (`src/ui/midi_learn.*`, `MidiLink` in `src/model/model.h`): notes (toggle,
  momentary), relative encoders (two's complement, binary offset, sign bit), 14-bit CCs (learnt from the pair),
  pitch bend, minimum/maximum (inverted when upside down), pick-up, feedback to the controller's output, links that
  run a command (Options → MIDI controller links… → Link a command…). Saved in `midi_links` only when not the
  defaults; older files read as absolute CCs. Tests: `tests/test_midi_learn.cpp`.
- Render options (`src/ui/mix_export.*`): sample rate (windowed-sinc), mono, TPDF dither on 16-bit files, tail
  ring out / cut / wrap. Stems: format, rate, dither, selected tracks only, with the returns' and master's effects.
  Tests: `tests/test_export_options.cpp`.
- `exbit --render` (`src/ui/render_cli.*`, `src/main.cpp`).
- Cue output (`src/ui/cue_output.*`, `Engine::previewOutput` / `clickOutput`): Explorer preview and metronome on
  another output pair.
- File → Save new version (`project_io::nextVersion`), Options → Autosave and backups (`src/ui/autosave.*`).

## Left for wave 2

- Mackie Control / HUI, Ableton Link, Tempo Follower, crossfader (excluded from wave 1).
- Solo/Cue mode for tracks (cue a track to the cue pair) and a cue volume knob on the master strip.
- WAV `cue `/`LIST adtl` markers and `acid` tempo chunks in renders (FL item 7, second half).
- Feedback for commands' states (Loop, Metronome LEDs); Live's "Value scaling" takeover and a global default.
- Autosave held off while playing (FL).
