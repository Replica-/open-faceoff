# Face Off: project notes

A source port of the 1989 DOS hockey game FACE OFF! (MindSpan/Gamestar) to C17 + SDL3. The goals
are portability, widescreen, and high frame rates.

- Toolchain: MSYS2 UCRT64 at `C:/msys64` (gcc, cmake, ninja, SDL3 via pkg-config). Build with `./build.sh Debug|Release`
  from a UCRT64 shell, or the VS Code build task. Output: `build/<type>/faceoff.exe`, with SDL3.dll copied next to it.
- Original data lives in `game/`. It is copyrighted, git-ignored, and must never be committed. The exe runs with cwd = `game/`.
- Reverse-engineering notes go in `docs/` (start with `docs/formats.md`). Analysis scripts go in `tools/` (Python 3.12).
- Rendering model: 8-bit framebuffer, 200 lines high, variable width (320..480). Game code draws in original
  320-wide coordinates plus `VID_ORIGIN_X()`. The sim runs at a fixed `GAME_TICK_HZ`; render interpolates with `alpha`.
  `GAME_TICK_HZ` is a placeholder until the original tick rate is recovered from the EXE.
- Music: `src/music.c` (sequencer + MT-32->GM translation), `midi_file.c` (SMF parser), `midi_adl.c` (libADLMIDI OPL3),
  `midi_win.c` (winmm). Notes are in `docs/music.md`. Check changes offline with `faceoff --render-wav SONG out.wav`.
- Assets: `src/lzhuf.c` (packed files), `src/assets.c` (MCGA pictures and sprite banks). Python reference decoders live in
  `tools/` (`unpack.py`, `picture.py`, `sprites.py`). Keep the two in sync; `ctest` compares the C LZHUF against Python.
- Check visual changes headless: `faceoff --headless --frames N --screenshot out.bmp`, then `tools/bmp2png.py` to view.
  Runs are deterministic, so the printed checksum is a regression signal.
- `src/game.c` is a test scene (a skater chasing the puck on MAINRINK). It will be replaced as real game logic is reimplemented.
