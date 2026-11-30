# Face Off

A portable source port of **FACE OFF!** (MindSpan Technologies / Gamestar, 1989), a DOS hockey game,
with widescreen and high-frame-rate rendering.

The original game data is **not** in this repository. Put your own copy in `game/` (it is git-ignored).

## Status

Scaffold only. The SDL3 shell runs with a placeholder rink to exercise the frame pipeline:

- 8-bit indexed 320x200 framebuffer with a VGA palette, shown with the correct 4:3 pixel aspect.
- **Widescreen:** the framebuffer grows past 320 wide (up to 480) to fill the window. Original-space
  coordinates are offset by `VID_ORIGIN_X()`, so the 320-wide play area stays centred.
- **Frame rate:** the simulation runs at a fixed tick (`GAME_TICK_HZ`). Rendering runs at display
  rate (vsync) and interpolates between the last two ticks.

- **Music:** plays the game's MIDI music (written for a Roland MT-32) through a built-in OPL3 synth,
  a Windows MIDI device, or a real or emulated MT-32. See [docs/music.md](docs/music.md).

Keys: `F2` widescreen on/off, `F11` fullscreen, `M` next music track, `N` stop music, `Esc` quit.

Options: `--music opl|midi|none`, `--midi-device N`, `--mt32`, `--list-midi`, `--opl-bank N`, `--data DIR`.

## Build (Windows, MSYS2 UCRT64)

Needs `mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,sdl3,libadlmidi}`. In VS Code: **Ctrl+Shift+B** (Debug build), **F5** to debug.
From a UCRT64 shell:

```sh
./build.sh Debug     # -> build/debug/faceoff.exe
./build.sh Release
```

## Layout

| Path | What |
|---|---|
| `src/` | The port (C17 + SDL3) |
| `tools/` | Python scripts for studying the original files |
| `docs/` | Reverse-engineering notes |
| `game/` | Original DOS files (local only) |

## Original files

See [docs/formats.md](docs/formats.md). Run `python tools/inventory.py` for a per-file summary.
