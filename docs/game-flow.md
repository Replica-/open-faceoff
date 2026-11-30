# Game flow (FACEOFF.EXE, unpacked)

Addresses are `seg:off` in the unpacked image (`python tools/unexepack.py`). `DS` = `2016`.
`python tools/disasm.py --show SEG:OFF` prints an annotated listing; names live in `tools/names.txt`.

## Timer

- `0000:c578` installs an INT 8 handler (`0000:c5e1`) and sets PIT channel 0 to divisor `0x2000`
  (1193182 / 8192 = 145.65 Hz).
- Every interrupt adds `0x6975` to the word at `DS:5b0a`. On carry, the **game tick** `DS:5b06`
  (dword) is incremented: 145.65 × 27000 / 65536 = **60.0 Hz**. The old BIOS handler is still
  called every 8 interrupts, so `0040:006c` keeps running at 18.2 Hz.
- `0000:caac(n)` waits `n` game ticks. Intro and menu timeouts use BIOS ticks.

## Main loop: `0000:c45e` (main)

State word `DS:baac`:

| State | Handler | Port |
|---|---|---|
| 0 | `0dfe:0008` title sequence | `src/intro.c` |
| 1 | `0000:0000` the match (also the attract demo when `DS:5cc1` = 1) | not yet; `src/rinktest.c` stands in for the demo |
| 2 | "Quit to DOS? (Y/N)" (`0dfe:a6dc`) then state 3 | `src/game.c` |
| 3 | `0dfe:08e8` main menu | `src/game.c`, `src/ui.c` |
| 4 | `0dfe:7824` + `0dfe:5a8a` | ? |

## Title sequence: `0dfe:0008`

Plays `HOCKEY.MUS` (shipped as `HOCKEY.PMU`) looped, then runs 4 stages. Each stage polls
`0dfe:0126`: a key or joystick button sets the skip flag `DS:5b24`, Esc sets state 2, and the
function returns false once the BIOS deadline `DS:5ca8` has passed.

1. `01dc`: `PRESENT` picture for 54 BIOS ticks.
2. `029a`: `FACE` picture, drawn into a 456-wide back buffer at x = 136 (screen column 0).
3. `03c2`: TEXT bank `fac0..off2` (6 horizontal slices of the logo, with negative hotspots). After a
   23-tick wait, each slice starts at `DS:0e42`/`0e4e` and moves by `DS:0e5a`/`0e66` per tick
   (±2 px horizontally, ±1 px vertically) to (170, 72) in buffer coordinates. It holds for 120
   ticks, slides up 1 px per tick to y = 16, then waits 36 BIOS ticks.
4. `0676` → `06c4`: credits text `DS:0e72` in colour 5. It scrolls up 1 px every 3 ticks inside rows
   80..170, with lines centred at screen x 160 and 8 px apart. The deadline (36 BIOS ticks) is
   refreshed until the text runs out.

If a key skipped the intro, the next state is the menu. Otherwise `DS:5cc1` = 1 and the state is
1: the attract-mode demo match.

## Main menu: `0dfe:08e8` / `0dfe:096a`

- Backdrop `0dfe:0af8`: MAINRINK columns 0..319 plus the MISC sprite `ghl ` (the 320×27 GHL
  banner) at (0, 0), with the palette from `DS:9648`.
- Copy protection `0dfe:0ca4`: a manual-lookup quiz ("Type your answer here:") with questions
  from `gtstat.pak`. It must return `0x61a5`, and passing sets `DS:baae` = 8. The port skips it.
- Menu definition `DS:0ff0`: Exhibition Game (→ `0dfe:0a1e`), League Play (→ `0dfe:498e`),
  Adjust Joystick (→ `0dfe:7a20`).
- Idle timeout `DS:5cac`, in BIOS ticks: 0x1554 (5 min), or 0x90 (8 s) right after the demo. It
  returns to the title, so the attract loop is title → demo → menu → title.

## Window and menu system

- `0dfe:8a04 window_create(x, y, w, h, fill, border, shadow)`:
  - fill rect `(x, y, w, h)` (`8b2a`)
  - 1-px frame `(x+3, y+3)–(x+w-4, y+h-4)` (`8b78`)
  - shadow strips right `(x+w..x+w+7, y+6..y+h-1)` and bottom `(x+8..x+w+7, y+h..y+h+5)`
    (`8bd0`/`980e`); on MCGA a colour < 8 becomes colour + 8.
- Menu definition: `u8 count, u8 current (0xff = none), u16 x, y, window`, then
  `count × {u16 value, u16 text}` from +8.
  - `7d70` draws it: box `w = maxlen*8 + 16`, `h = count*16 + 8`, fill 1, border 3, shadow; items
    at `(x+8, y+i*16+8)` in colour 3 on 1; separators at `y+i*16+3`; the selected item in 0 on 3.
  - `7fce` runs it: returns `0x80 + value` on Enter, 1 on timeout, 2 on Esc, 11 on Ctrl+Enter,
    and printable characters as themselves.
- Text colours `0dfe:bc67(fg, bg)` (bg −1 = transparent) are stored at `DS:1920`/`1922`. The cursor is
  `0dfe:bc46(x, y)`, or `0dfe:8d08(x, y)` relative to the current window (x = −2 means centre).
  `bcae` prints centred on the cursor x.
- Font: `DS:2ae4`, 8×8, 8 bytes per glyph starting at ' '.
- Input `0dfe:8ee8(flags)` → `8f7a` → `900e` (keyboard) / `913a` (joystick). Codes:

  | Code | Meaning | Keys |
  |---|---|---|
  | 1 | timeout | — |
  | 2 | Esc | Esc |
  | 3 | Enter | Enter, F11 |
  | 4 | Space | Space (`0x20` with flag 1) |
  | 5 | left | Left, `\` |
  | 6 | right | Right, keypad + |
  | 7 | up | Up, `` ` `` |
  | 8 | down | Down, keypad − |
  | 9 | Backspace | Backspace |
  | 10 | Del | Del |
  | 11 | Ctrl+Enter | Ctrl+Enter |

  Flag 8 upper-cases letters.
- Prompt box `0dfe:a760(cx, cy, text)`: `w = maxlen*8 + 24`, `h = newlines*8 + 20`, centred and
  clamped, fill 3, border 1, shadow, text in colour 0 centred per line. `a6f6`/`a6dc` add a Y/N
  answer: 'Y' means yes, anything else no.

## Exhibition: `0dfe:0a1e`

- League table screen `0dfe:0e76`: window `(0, 24, 320, 176)` filled with colour 1, with headers
  from `DS:40c2`..`4100`. Each conference has Division 1 and Division 2.
- Team rows (`1038`): row `i` is at window `y = 64 + (i % 10)*8 (+24 after the 5th)` and
  `x = 0 / 168`. It shows name `%-11s` (record +0x2d) and `%2d%3d%3d` W L T (+0x0f..+0x11). Text is
  colour 3 on bg 2, the cursor row on bg 0, the picked team on bg 5 (0x0d if it is also under the cursor).
- Picker `1174`: Up/Down ±1, Left/Right ±10 (wrapping over 20), Enter/Space pick, Esc returns.
  The prompt is "Select Player 1/2 team:" at (160, 32). Esc on player 2 goes back to player 1, and
  picking player 1's team again also goes back. The picks go to `DS:8f8[2]`, then state 1.
- GTEAMS.BIN: 20 × 0x41-byte records, loaded at `DS:ae0a`.
