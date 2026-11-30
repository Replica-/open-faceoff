# Face Off

A portable source port of **FACE OFF!** (MindSpan Technologies / Gamestar, 1989), a DOS hockey game,
with widescreen and high-frame-rate rendering.

The original game data is **not** in this repository. Put your own copy in `game/` (it is git-ignored).

## Status

Early port. The game's own graphics load and draw: the 848-pixel scrolling rink, the sprite banks,
and the LZHUF-packed data. Game logic is not ported yet. A test scene (a skater chasing a bouncing
puck, with a camera that follows the puck) exercises the frame pipeline:

- 8-bit indexed 320x200 framebuffer with the game's VGA palette, shown with the correct 4:3 pixel aspect.
- **Widescreen:** the framebuffer grows past 320 wide (up to 480) to fill the window. Original-space
  coordinates are offset by `VID_ORIGIN_X()`, so the 320-wide play area stays centred.
- **Frame rate:** the simulation runs at a fixed tick (`GAME_TICK_HZ`). Rendering runs at display
  rate (vsync) and interpolates between the last two ticks.

- **Music:** plays the game's MIDI music. By default it uses a built-in OPL3 synth with the game's
  own AdLib instruments. It can also play through a General MIDI bank, a Windows MIDI device, or a
  real or emulated MT-32. See [docs/music.md](docs/music.md).

Keys: `F2` widescreen on/off, `F11` fullscreen, `M` next music track, `N` stop music, `Esc` quit.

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
