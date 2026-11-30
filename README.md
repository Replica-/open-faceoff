# Face Off

A portable source port of **FACE OFF!** (MindSpan Technologies / Gamestar, 1989), a DOS hockey game,
with widescreen and high-frame-rate rendering.

The original game data is **not** in this repository. Put your own copy in `game/` (it is git-ignored).

## Status

In progress. Ported from the original code so far (see [docs/game-flow.md](docs/game-flow.md)):

- **Title sequence:** the PRESENT and FACE pictures, the logo flying in, and the credits roll, with
  the original timing and skip rules.
- **Main menu**, quit dialog, and the attract loop (title → demo → menu → title).
- **Exhibition team selection** with the league table (GTEAMS.BIN).
- The game's window, menu, prompt and 8×8 text systems, read from the original EXE's tables at runtime.

**Not ported yet:** the match itself, League Play, and Adjust Joystick. A placeholder rink scene stands
in for the attract-mode demo match.

Engine:

- 8-bit indexed 320x200 framebuffer with the game's VGA palette, shown with the correct 4:3 pixel aspect.
- **Widescreen:** the framebuffer grows past 320 wide (up to 480) to fill the window. Original-space
  coordinates are offset by `VID_ORIGIN_X()`, so the 320-wide play area stays centred.
- **Frame rate:** the simulation runs at the original's 60 Hz tick (the game reprograms the PC timer;
  see the docs). Rendering runs at display rate (vsync) and interpolates between the last two ticks.

- **Music:** plays the game's MIDI music. By default it uses a built-in OPL3 synth with the game's
  own AdLib instruments. It can also play through a General MIDI bank, a Windows MIDI device, or a
  real or emulated MT-32. See [docs/music.md](docs/music.md).

Keys: the original game's keys (arrows, Enter, Esc, ...). Port extras: `F12` widescreen on/off,
`Alt+Enter` fullscreen. Options: `--max-fps N` (default 60), `--original-colors`, `--narrow`.

Options: `--music adlib|opl|midi|none`, `--midi-device N`, `--mt32`, `--list-midi`, `--opl-bank N`, `--data DIR`.

## Build (Windows, MSYS2 UCRT64)

Needs `mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,sdl3,libadlmidi}`. In VS Code: **Ctrl+Shift+B** (Debug build), **F5** to debug.
From a UCRT64 shell:

```sh
./build.sh Debug     # -> build/debug/faceoff.exe
./build.sh Release
```

## Testing without a window

`--headless` runs a fixed number of frames with no window or audio, on a deterministic clock, then
prints a frame checksum and can save screenshots:

```sh
build/debug/faceoff.exe --headless --frames 120 --screenshot build/shots/frame.bmp   # 16:9 (426 wide)
build/debug/faceoff.exe --headless --narrow --screenshot build/shots/43.bmp           # 4:3 (320 wide)
build/debug/faceoff.exe --headless --size 3440x1440 --fps 144 --frames 288            # 21:9 at 144 fps
python tools/bmp2png.py build/shots/frame.bmp     # aspect-corrected PNG for viewing
```

The same seconds of simulation give the same checksum at any `--fps`. Decoder test:
`python tools/unpack.py --all && ctest --test-dir build/debug` (checks the C LZHUF decoder
against the shipped `.BIN` files and the Python reference output).

## Layout

| Path | What |
|---|---|
| `src/` | The port (C17 + SDL3) |
| `tools/` | Python scripts for studying the original files |
| `docs/` | Reverse-engineering notes |
| `game/` | Original DOS files (local only) |

## Original files

See [docs/formats.md](docs/formats.md). Run `python tools/inventory.py` for a per-file summary.
`python tools/unpack.py --all` unpacks everything to `build/unpacked/`. Then `tools/picture.py` and
`tools/sprites.py` write PNGs of the pictures and sprite banks to `build/png/`.
