# MIDI editor tools: progress (wave 1)

From the FL Studio and Ableton research reports (piano roll, clip editing, MIDI tools). Every item is
reachable in the GUI and in `exbit --tui` (the same MidiEditor widget; F2 → the tools' menu).

## Done
- Generators in the Tools panel, previewed before Apply, seeded, on the clip's scale (none: C major):
  Rhythm, Euclidean (Bresenham, the same rhythms as Bjorklund), Seed, Shape (rise, fall, arch, valley,
  wave, random walk), Stacks (a voice-led progression, a chord a bar), Riff (FL's Riff Machine: progression,
  broken into a seeded motif). They replace the selected notes, or add to the clip. New seed rolls the dice.
  `src/model/note_generators.cpp`.
- Chords: naming (`chords::name`), progressions, chords on a degree, voice
  leading (Stamp ▾ → Voice-led); the chord name shows over the keys (the terminal: its hint line). `src/model/chords.{h,cpp}`.
- Paint tool (B, Tools ▾; the hint shows it is on): drag paints grid-step notes (Shift: monophonic); in the terminal the arrows paint.
- Steps rows: Fill every 1/2/3/4/8 steps, Euclidean…, rotate left/right, clear.
- One-click transforms: Reverse, Invert (on the scale), Double (*), Halve (/), Stretch (panel), rotate
  (Ctrl+Shift+Left/Right). Select by pitch, velocity, every Nth, on/off the beat.
- Step input from a MIDI keyboard (I, Tools ▾): chords gathered until all keys are released.
- Note properties: velocity range (lane), release velocity (lane; sent as the note-off velocity to plugins),
  play-all / play-one groups (lane's right-click menu, Tools ▾).

## Wave 2 (not done)
- Per-note colour / MIDI channel (multitimbral piano roll): needs plugin channel routing and skin colours.
- Chord progression from an analysed melody (fitMelody), chord nudge by drag/wheel.
- Stretch handles drawn on the selection, insert/delete space inside a clip, scrub tool, a waveform behind
  the notes, Alt+wheel velocity, renamable keys, grouped-note selection (FL's Shift+G), editable ghosts.
- Live 12 Connect, Recombine, Span, Time Warp; per-row Steps length/rate/direction; multi-clip editing.
- Clip launcher, clip envelopes for CC, several arrangements, scripting (other waves).
