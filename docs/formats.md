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

| Ext | Card | Contents |
|---|---|---|
| `.PCG` / `.PEG` / `.PMC` | CGA / EGA / MCGA | pictures (FACE, FIGHT, MAINRINK, PRESENT, SHOTCAM0/1, VICTORY) |
| `.PCS` / `.PES` / `.PMS` | CGA / EGA / MCGA | sprite banks (FIGHT, MISC, PLAYERS, SCRIPT, SHOTCAM, TEXT) |
| `.PMU` | all | COACH, FIGHT, HOCKEY, ROUND, VICTORY: packed Standard MIDI files (`MThd`) |
| `.PAK` | all | `GPLAYERS`, `GTEAMS`: packed copies of the matching `.BIN` tables |

The game loads an unpacked `<name>.CGA/.EGA/.MCG` if one exists, otherwise the packed
`.PCG/.PEG/.PMC` (`0dfe:7442`). Both have the same layout once unpacked.

### Pictures (`.PMC`, MCGA)

Decoder: `tools/picture.py` (writes PNGs) and `pic_load()` in `src/assets.c`.

```
u8  0
u8  mode            0x13 (CGA files: 0x04, EGA: 0x0D)
u8  0               (not present in CGA files)
u24 palette length  768 (EGA: 16)
    palette         6-bit VGA DAC RGB triples
u8  type            2 = column RLE (the loader also accepts 1, unseen so far)
u24 length          bytes that follow, including width/height
u16 width, height   320x200; MAINRINK is 848x200: the whole scrolling rink
u16 column_offset[width]   relative to the start of this table
    column data
```

Each column is PackBits, top to bottom, until `height` pixels are written: a control byte `n < 0x80`
copies `n + 1` literal bytes, and `n >= 0x80` repeats the next byte `257 - n` times. A file may
end with one pad byte. The MCGA blit is `0dfe:b3f3`, called through the per-mode table `DS:297c`.
The scrolled version `0dfe:b34b` adds the scroll X from `DS:6022`.

CGA/EGA use the same column scheme over byte columns (CGA: 80, EGA: 40 per 320 pixels). Not decoded further.

### Sprite banks (`.PMS`, MCGA)

Decoder: `tools/sprites.py` (writes contact sheets) and `bank_load()` / `sprite_draw()` in `src/assets.c`.

```
u8  1
u8  mode            0x13
u16 count
u32 data size       file = 8 + count*8 + data size
count x { char name[4]; u32 offset }   sorted by name; offset from the start of the data
data:
  sprite = u16 w, h, hot_x, hot_y, unk8, flags, length; then `length` bytes (rounded up to even)
```

- `flags & 0x8000`: transparent RLE. Each row is `skip, count, pixels[count], skip, count, ...`,
  and a row ends on the skip byte that brings the column total to `w`. For example `puck` (5x2)
  is `00 05 [5 pixels] 00` per row. Row skip during clipping is `0dfe:c79b`.
- otherwise raw `w*h` bytes (e.g. the `dig0`..`dig9` score digits). Colour 0 is treated as
  transparent. TODO: confirm in the draw routine.
- The low flag byte (`0x42`, `0x49`, `0xb5`...) and `unk8` are not understood yet.
- The sprite clipper is `0dfe:c6e0`, with per-mode tables at `DS:2e2c` (RLE row skip),
  `DS:2e38` (raw row skip) and `DS:2e44`/`DS:2e50` (save/restore background).
- Only east-facing directions exist (`ea`, `ne`, `no`, `se`, `so` suffixes), so the game must mirror
  sprites for west-facing players. The port mirrors around the hotspot.

Sprite names in PLAYERS: `wea0-5`/`wne`/`wno`/`wse`/`wso` (skating), `pea`/`pne`/... (probably skating
with the puck), `glea`/`glne`/... (goalie), `rfr`/`rfd`/`rtr`/`rhd` (referee), `fal` (fall), `chr` (check),
`puck`, `puk0-2`, `stk0-1` (stick), `dig0-9`, `sbrd` (scoreboard), `ice0-1`, `slp0-5`.

Banks: FIGHT 34, MISC 1, PLAYERS 101, SCRIPT 19, SHOTCAM 23, TEXT 6 sprites.

The game itself opens `GTEAMS.BIN` / `GPLAYERS.BIN` (and `OPLAYERS.BIN`, `GTSTAT.BIN`, `OTSTAT.BIN`,
plus `.AKK` variants) directly. The `.PAK` copies are probably originals or backups for league resets. TODO.

`GTSTAT.PAK` (2,041 bytes) has no packed header, and `GTSTAT.BIN` is only 238 bytes, so it is
something else. TODO.

## Other data

- `*.MUS`: plain Standard MIDI files (`MThd`), not packed.
- `GPARMS.BIN` (42 B), `PLAYBOOK.BIN` (1,824 B), `GTEAMS.BIN`, `GPLAYERS.BIN`: game tables, not yet decoded.
