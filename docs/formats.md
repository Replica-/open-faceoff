# Original file formats (FACE OFF! 1989)

## FACEOFF.EXE

- 151,857 bytes, 16-bit real-mode DOS MZ executable, **compressed with Microsoft EXEPACK**
  (`RB` signature, "Packed file is corrupt" stub, entry 2482:0012, 0 relocations in the header).
  Strings survive because EXEPACK is only RLE.
- `python tools/unexepack.py` writes the unpacked program to `build/exe/FACEOFF.EXE`:
  171,072 bytes, real entry `1c26:1610`, stack `2bfc:0800`, 738 relocations.
  `tools/mz.py` (`info`, `find`, `dis`, `xref`) works on that file; `FACEOFF_EXE=<path>` overrides it.
- Built with Microsoft C 5.1 ("MS Run-Time Library - Copyright (c) 1988, Microsoft Corp").
  Code segments seen so far: `0000`, `0dfe`, `1c26`. DGROUP (DS) is `2016`.
- Readable strings include sprite/animation tags (`puk0`, `skse`, `slp0`...), credits, menu text,
  the keyboard scan table, and sound driver names: Internal Speaker, Tandy 1000, AdLib, Roland MT-32.
- `FACEOFF.BA` is the launcher batch file (installed as `FACEOFF.BAT`): `cd \FACEOFF` then `FACEOFF %1..%4`.
  Command-line arguments probably pick the video/sound driver. TODO: find out which ones.

All addresses below are in the unpacked image, written `seg:off` with the segments above.

## Compression: LZHUF

Packed files are a **uint32 LE unpacked size** followed by an **LZHUF** bitstream: the 1988
Yoshizaki/Okumura algorithm used by LHarc 1.x (`-lh1-`-style, but without the archive wrapper).
The decoder is reimplemented in `tools/unpack.py`:

```sh
python tools/unpack.py --verify          # GPLAYERS/GTEAMS .PAK -> .BIN byte-exact
python tools/unpack.py --all             # every packed file -> build/unpacked/
python tools/unpack.py FILE [OUT]
```

Parameters (all match stock LZHUF):

- LZSS: 4096-byte ring buffer pre-filled with spaces, write position starts at 4036 (N - F),
  lookahead F = 60, THRESHOLD = 2. Match length = symbol - 253.
- Adaptive Huffman tree: 314 symbols (256 literals + 58 lengths), 627 nodes, root 626.
  Bits are read MSB first, from a 16-bit bit buffer.
- Match position: 12 bits. The top 6 come from the `d_code`/`d_len` tables (DS:2e7d / DS:2f7d,
  identical to the stock tables), and the low 6 are read as raw bits.
- **Deviation:** the game's `update` never rebuilds the tree. It has no `MAX_FREQ` check and no
  `reconst`, and frequencies are 16-bit words that wrap. Stock LZHUF rebuilds at 0x8000, which would
  corrupt every file past about 32K symbols, so an off-the-shelf LZHUF decoder is not enough.

Integrity: there is no checksum. All 46 packed files decode to their stated size and use up their
input exactly, with 0 bytes to spare. A desynced decoder would not do that.

Routines (segment `0dfe`):

| Addr | What |
|---|---|
| `e257` | `lzhuf_decode(getbyte far fn, putbyte far fn)`: reads the 4-byte size, then calls `e1a5` |
| `e1a5` | main decode loop (literals / ring buffer copies) |
| `e0e6` | DecodeChar (walk tree, then `update`) |
| `e13d` | DecodePosition |
| `e089` | StartHuff (init tree) |
| `e029` | update (no reconst) |
| `e00c` | refill bit buffer |
| `d64a` | `load_packed(name, sink)`: opens the file, runs `e257` with the buffered getbyte `ded3` |
| `de04` / `de6f` | buffered file open / close (DOS int 21h) |
| `ded3`, `df5f` | buffered getbyte / getword (LE) |
| `7442` | picture loader: builds `"%s.%s"` from a name and the extension table for the current video mode |

## Decoded contents

Extension tables in DGROUP: `DS:183c` = `CGA EGA MCG`, `DS:1842` = `PCG PEG PMC`. The current video
mode is a BIOS mode number at `DS:5cb0`: `04` CGA, `0D` EGA, `13` MCGA. The port uses the MCGA set.

| Ext | Card | Contents | Unpacked header |
|---|---|---|---|
| `.PCG` / `.PEG` / `.PMC` | CGA / EGA / MCGA | full-screen pictures (FACE, FIGHT, MAINRINK, PRESENT, SHOTCAM0/1, VICTORY) | `00`, mode byte, then a mode-specific block. MCGA: 24-bit LE length `000300`, then a 768-byte palette (6-bit DAC values) |
| `.PCS` / `.PES` / `.PMS` | CGA / EGA / MCGA | sprite banks (FIGHT, MISC, PLAYERS, SCRIPT, SHOTCAM, TEXT) | `01`, mode byte, uint16 sprite count, uint32 size, then 4-char tags (`bblk`, `blsp`, `rink`, `neth`, `fac0`...) that match names in the EXE |
| `.PMU` | all | COACH, FIGHT, HOCKEY, ROUND, VICTORY | packed Standard MIDI files (`MThd`) |
| `.PAK` | all | `GPLAYERS`, `GTEAMS` | packed copies of the matching `.BIN` tables |

TODO: the picture pixel layout after the palette, and the sprite bank directory.

The game itself opens `GTEAMS.BIN` / `GPLAYERS.BIN` (and `OPLAYERS.BIN`, `GTSTAT.BIN`, `OTSTAT.BIN`,
plus `.AKK` variants) directly. The `.PAK` copies are probably originals or backups for league resets. TODO.

`GTSTAT.PAK` (2,041 bytes) has no packed header, and `GTSTAT.BIN` is only 238 bytes, so it is
something else. TODO.

## Other data

- `*.MUS`: plain Standard MIDI files (`MThd`), not packed.
- `GPARMS.BIN` (42 B), `PLAYBOOK.BIN` (1,824 B), `GTEAMS.BIN`, `GPLAYERS.BIN`: game tables, not yet decoded.
