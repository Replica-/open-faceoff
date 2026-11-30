# Testing

## Headless regression baseline

```sh
python tools/regress.py            # compare with tests/baseline.txt; exit 1 on any difference
python tools/regress.py --shots    # also write PNGs to build/shots/regress/
python tools/regress.py --update   # re-record after an intended change (look at the shots first)
```

Each scenario runs `faceoff.exe --headless` with scripted keys (`--press FRAME:KEY`) on a
deterministic clock, and compares the final state and a frame checksum. The scenarios cover:

- the intro at 4:3, 16:9 and 21:9, and at 144 fps
- the menus, the quit prompt and team selection
- the attract demo
- matches at several points, at 4:3 and 21:9, and at 144 fps

A run at 144 fps must give the same checksum as 60 fps at the same moment, so the frame
rate never changes the simulation.

The C LZHUF decoder has its own test: `python tools/unpack.py --all && ctest --test-dir build/debug`.

## Comparing with the original in DOSBox

DOSBox Staging comes from MSYS2: `pacman -S mingw-w64-ucrt-x86_64-dosbox-staging`.

- Copy `game/` to `build/dosbox/FACEOFF`, because the game writes GPARMS/GTSTAT on exit.
- `build/dosbox/faceoff.conf` mounts it, pins the window at (40, 40) at 960×720, and disables
  joysticks.
- Captures are screen grabs of that region (`tools/dosbox_shot.ps1`), so the display must be on
  and the window visible. Run the PowerShell inline if `powershell -File` hangs.
- `tools/measure_logo.py` measured the intro: the logo holds for 2.0 s and slides up in about
  0.9 s, which matches the port's 60 Hz tick.
- The original's Exhibition path asks the manual-lookup question, so use the attract demo
  (no input needed) for match comparisons.
