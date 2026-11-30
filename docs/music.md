# Music

## What the game ships

- `*.MUS`: nine short Standard MIDI files (format 0, 96 ticks/quarter). They're stadium organ
  cues: ANTHEM, CHARGE1, CHARGE4, FACEOFF (title), MARCH1/2, and the fight cues FGT_INTR/WIN/LOST.
- `*.PMU`: five longer songs (COACH, FIGHT, HOCKEY, ROUND, VICTORY), stored as LZHUF-packed MIDI.
  They're full arrangements from 13 to 54 seconds long, using up to 8 MT-32 parts plus drums on
  channel 10. The player unpacks them with `src/lzhuf.c`. The EXE also refers to `VICTORY.MUS`,
  which isn't shipped.
- The music is written for a **Roland MT-32**. Every file starts with SysEx:
  - `41 10 16 12 10 00 01 ...`: system area (partial reserve).
  - `41 10 16 12 03 00 p0 ...`: patch temp for parts 1-8 (timbre group/number, key shift, level, pan).
    Part 1 listens on MIDI channel 2, which is the channel every tune plays on.
  - `7A 00 06 ...`, `7A 01 0C 01` + 11 bytes, `7E ...`, `7F ...`: not MIDI-standard. These look like
    patch data for the game's own sound drivers. The 11 bytes after `7A 01 0C 01` are probably an
    OPL (AdLib) instrument. TODO: confirm against the AdLib driver in the EXE, then load those exact
    instruments into the OPL synth for the original AdLib sound.

| Songs | MT-32 timbre | GM program used |
|---|---|---|
| anthem, charges, marches, title | A-13 Pipe Organ 2 | 19 Church Organ |
| FGT_INTR, FGT_WIN | B-32 Brass Sect 2 | 61 Brass Section |
| FGT_LOST | B-26 Trombone | 57 Trombone |

## The port's player (`src/music.c`)

- One sequencer for all outputs. There are two clocks: the OPL synth is driven from the audio
  callback, so events land on the exact sample, and a MIDI device is driven by a 1 ms timer thread.
- Outputs:
  - `--music opl` (default): libADLMIDI OPL3 emulation, which needs no files. `--opl-bank N` picks
    the instrument bank.
  - `--music midi`, `--midi-device N`: a winmm MIDI output (Microsoft GS synth, VirtualMIDISynth,
    a hardware port). `--list-midi` lists the devices.
  - `--mt32`: the device is an MT-32 or Munt. The Roland SysEx is sent untranslated, so you hear the
    original patches.
- In General MIDI mode, the MT-32 patch-temp SysEx is translated into program changes and channel
  volume (`k_mt32_to_gm`). All other SysEx is dropped.
- `--render-wav SONG OUT.wav` renders a song offline through the OPL synth, for checks.
  `SDL_LOGGING=app=debug` logs the MT-32 to GM mapping.

## Not done yet

- When each song plays (and whether it loops) depends on game logic that isn't reimplemented yet.
  For now the shell is a jukebox: `M` plays the next track, `N` stops.
