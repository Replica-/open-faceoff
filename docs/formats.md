# Original file formats (FACE OFF! 1989)

## FACEOFF.EXE

- 151,857 bytes, 16-bit real-mode DOS MZ executable, **not packed**.
- Built with Microsoft C 5.1 ("MS Run-Time Library - Copyright (c) 1988, Microsoft Corp").
- Readable strings include sprite/animation tags (`puk0`, `skse`, `slp0`...), credits, menu text,
  the keyboard scan table, and sound driver names: Internal Speaker, Tandy 1000, AdLib, Roland MT-32.
- `FACEOFF.BA` is the launcher batch file (installed as `FACEOFF.BAT`): `cd \FACEOFF` then `FACEOFF %1..%4`.
  Command-line arguments probably pick the video/sound driver. TODO: find out which ones.

## Video variants

Each graphic exists once per video card. The port uses the MCGA/VGA set:

| Ext | Card | Contents |
|---|---|---|
| `.PCG` / `.PEG` / `.PMC` | CGA / EGA / MCGA | full-screen pictures (FACE, FIGHT, MAINRINK, PRESENT, SHOTCAM0/1, VICTORY) |
| `.PCS` / `.PES` / `.PMS` | CGA / EGA / MCGA | sprite banks (FIGHT, MISC, PLAYERS, SCRIPT, SHOTCAM, TEXT) |
| `.PMU` | ? | COACH, FIGHT, HOCKEY, ROUND, VICTORY. Packed; the byte after the header is `0xEC`, not `0xC6` |

## Compression

Packed files start with a **uint32 LE unpacked size**, then the compressed stream.
Graphics streams start with byte `0xC6`, `.PMU` with `0xEC`, `.PAK` with other values.

**Known plaintext pairs** (use these to crack the scheme):

| Packed | Unpacked | Size |
|---|---|---|
| `GPLAYERS.PAK` | `GPLAYERS.BIN` | 18,163 |
| `GTEAMS.PAK` | `GTEAMS.BIN` | 1,300 |

`GTSTAT.PAK` (2,041 bytes) does not have this header, and `GTSTAT.BIN` is only 238 bytes, so it is
something else. TODO.

## Other data

- `*.MUS`: plain Standard MIDI files (`MThd`).
- `GPARMS.BIN` (42 B), `PLAYBOOK.BIN` (1,824 B), `GTEAMS.BIN`, `GPLAYERS.BIN`: game tables, not yet decoded.
