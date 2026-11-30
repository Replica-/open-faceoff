# Face Off

A portable source port of **FACE OFF!** (MindSpan Technologies / Gamestar, 1989), a DOS hockey game,
with widescreen and high-frame-rate rendering.

The original game data is **not** in this repository. Put your own copy in `game/` (it is git-ignored).

## Status

Playable. Ported function by function from the original code (see [docs/game-flow.md](docs/game-flow.md)
and [docs/match.md](docs/match.md)):

- **Title sequence:** the PRESENT and FACE pictures, the logo flying in, and the credits roll, with
  the original timing and skip rules.
- **Main menu**, quit dialog, and the attract loop (title → demo match → menu → title).
- **Exhibition team selection** with the league table (GTEAMS.BIN).
- **The match:** skating, checking, passing and shooting, goalies, the team AI and its playbook, the
  referee, faceoffs, offside, penalties, fights, the shot-on-goal close-up, line changes, the period
  clock, the scoreboard and team panels, on-ice messages, pause/abort, and the box scores between
  periods. Keyboard controls are the original's (Kb1: arrows/Home/End/PgUp/PgDn + Ins/Enter, Kb2: QWE/AD/ZXC + S/Space).
- The game's window, menu, prompt and 8×8 text systems, read from the original EXE's tables at runtime.

Port extras: true-colour rendering with per-team jersey, scoreboard and box-score colours, widescreen (the rink view widens up to 21:9), and smooth
rendering at up to 60 fps (the original updates the match only about 9 times a second; the port
keeps that rate and interpolates between steps).

Also ported: **League Play** (seasons, schedule, playoffs, standings, GM functions; files saved like the original), **Game Options** (saved to GPARMS.BIN), the pre-game and coach menus with Modify Lines, **gamepads** (up to 2, as the original's joysticks; Adjust Joystick), and the PC-speaker **sound effects** (`--sfx none` to mute).

Everything the original game offers is ported, including the Playbook editor and the league Trade/Move/Retire/Coach Functions. Not verified yet: a side-by-side match comparison with the original in DOSBox (see [docs/testing.md](docs/testing.md)).

Tests: `python tools/regress.py` (headless baseline, 20 scenarios; see [docs/testing.md](docs/testing.md)).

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
