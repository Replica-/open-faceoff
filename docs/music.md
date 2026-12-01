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
  - `7A ...`, `7E ...`, `7F ...`: messages for the game's own sound drivers. Each driver checks for
    its own manufacturer ID (byte 2 of the active driver's descriptor at `DS:1982`). `7A` is the
    **AdLib** driver; `7E`/`7F` are probably the speaker and Tandy drivers (not decoded).

## The AdLib driver's SysEx (manufacturer 7A)

The parser is a byte-at-a-time state machine at `1c26:0d55`. A message is
`F0 7A cmd reclen record record ... F7`. Each `reclen`-byte record goes to the handler at
`DS:1d80[cmd]`:

| cmd | Handler | Record |
|---|---|---|
| 0 | `1c26:0dc6` | 6 bytes: MIDI channel (0-based), two unknown bytes, voice count, instrument slot, flags. Sets the channel's instrument to `DS:1bd8 + slot*12` |
| 1 | `1c26:0e6b` | 12 bytes: slot, then 11 bytes passed to the driver's set-instrument entry (`[desc+12h]`, AdLib = `1c26:1304`) |
| 2 | `1c26:0e87` | 1 byte: stored at `[desc+17h]` (probably the voice count), then the voices are re-initialised |

SysEx data must be 7-bit, so `1c26:1304` repacks the 11 bytes `s[0..10]` into OPL registers:

| Register | Value |
|---|---|
| mod 20h | `s0 \| (s4 & 40h) << 1` |
| mod 40h | `(s2 & 60h) << 1 \| (s5 & 3Fh)` |
| mod 60h | `(s1 & 78h) << 1 \| (s2 & 0Fh)` |
| mod 80h | `(s3 & 78h) << 1 \| (s4 & 0Fh)` |
| mod E0h | `s1 & 3` |
| C0h | `(s3 & 7) << 1`: feedback only, connection always FM |
| car 20h | `s6 \| (s10 & 40h) << 1` |
| car 40h | `(s8 & 60h) << 1`: KSL only; the voice code (`1c26:11e1`) fills in TL from note volume |
| car 60h | `(s7 & 78h) << 1 \| (s8 & 0Fh)` |
| car 80h | `(s9 & 78h) << 1 \| (s10 & 0Fh)` |
| car E0h | `s7 & 3` |

Every song gives each channel it uses exactly one voice, **channel 10 included**. The AdLib driver
plays the drum part as one pitched FM voice, not a drum kit, and it doesn't use OPL rhythm mode.
The note table at `DS:1fa0` (OPL block/F-number per MIDI note) is standard pitch, about 9 cents
flat, so voices need no note offset.

| Songs | MT-32 timbre | GM program used |
|---|---|---|
| anthem, charges, marches, title | A-13 Pipe Organ 2 | 19 Church Organ |
| FGT_INTR, FGT_WIN | B-32 Brass Sect 2 | 61 Brass Section |
| FGT_LOST | B-26 Trombone | 57 Trombone |

## The port's player (`src/music.c`)

- One sequencer for all outputs. There are two clocks: the OPL synth is driven from the audio
  callback, so events land on the exact sample, and a MIDI device is driven by a 1 ms timer thread.
- Outputs:
  - `--music adlib` (default): libADLMIDI OPL3 emulation playing **the game's own AdLib voices**
    from the `7A` SysEx. They're loaded into a runtime bank (MSB 1, LSB 99; program N = channel N's
    voice). Channel 10 is moved to channel 16 so the synth plays it as a melodic voice, the way the
    original driver did. Needs no files.
  - `--music opl`: the same synth with a General MIDI bank (`--opl-bank N`) and the MT-32 patches
    translated to GM. This sounds like a modern AdLib MIDI player rather than the game.
  - `--music midi`, `--midi-device N`: a winmm MIDI output (Microsoft GS synth, VirtualMIDISynth,
    a hardware port). `--list-midi` lists the devices.
  - `--mt32`: the device is an MT-32 or Munt. The Roland SysEx is sent untranslated, so you hear the
    original patches.
- In General MIDI mode, the MT-32 patch-temp SysEx is translated into program changes and channel
  volume (`k_mt32_to_gm`). All other SysEx is dropped.
- `--render-wav SONG OUT.wav` renders a song offline through the OPL synth, for checks (game
  voices; put `--music opl` first for the GM bank). `SDL_LOGGING=app=debug` logs the MT-32 to GM
  mapping and the game voice assignments.

## Match cues

The match calls `0000:cc22(song, force)`: with `force` it stops the current song first, then plays
the song only if nothing is still playing (so an unforced cue never cuts another one off).

| When | Code | Song | force |
|---|---|---|---|
| Faceoff setup, first of the game | `0000:7276` | ANTHEM | 1 |
| Faceoff setup, otherwise | `0000:7276` | `DS:adda[rand() & 3]`: MARCH1, CHARGE1, CHARGE4, MARCH2 (names at `DS:03ee`) | 1 |
| Puck drop | `0000:9432` | FACEOFF (`DS:ad12`) | 0 |
| Goal | `0000:87f2` (from goal_scored `b985`) | `DS:adda[rand() & 3]` | 0 |
| Fight intro / fight / won / lost | `match_fight.c` | FGT_INTR, FIGHT, FGT_WIN, FGT_LOST | 1 |

The port plays the faceoff, drop and goal cues once (`match_sim.c` `music_cc22`): they're 4-14 s
stings, and a looped one would block the unforced cues after it. A goal comes about 10 s before the
next faceoff, whose forced cue cuts off the longer goal tunes, as in the original.

## Not done yet

- Whether the driver loops a song when it ends (`1c26:0894`'s second argument is 1 at every call).
- Note volume to carrier level: the port uses libADLMIDI's default volume curve, not the driver's
  own. The driver's curve is in the note-on path that calls `1c26:11ae` and hasn't been traced yet.
- The meaning of cmd 0's two unknown bytes (the second ranges 01-63h: maybe priority) and of the
  `7E`/`7F` messages.
