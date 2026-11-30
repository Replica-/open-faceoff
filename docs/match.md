# The match (state 1, `0000:0000`)

Addresses are `seg:off` in the unpacked image, `DS` = `2016`. Read `game-flow.md` and `formats.md`
first. "(guess)" marks things inferred but not confirmed in code.

**Important:** the main call tree (`tools/disasm.py --tree-depth`) misses most of the match. The game
simulation is not called from `state_match`: it runs **inside the timer interrupt** (`0000:c5e1` →
`0000:02e6`). Several `jmp cs:[bx+N]` tables (`0418`, `3364`, `44d6`, `4858`, `4c7e`, `899c`) and the
action-handler table `DS:262e` also hide code. To get an index that includes it, run `disasm.py` with
the extra roots `0000:c5e1`, `0000:02e6` and the `DS:262e` handlers, and follow the jump tables. The
sizes below come from such an index.

## 1. Top-level structure

### Two threads: interrupt-driven sim + foreground renderer

- Timer ISR `0000:c5e1` (145.65 Hz, see game-flow.md). Besides the 60 Hz tick `DS:5b06`, it keeps a
  second accumulator: `DS:5b02 += DS:5b04` (the step is doubled while `g_phase` `DS:565c` == 1). On
  carry it calls **`0000:02e6 match_sim_tick`**, but only if `DS:0042` (sim enabled) != 0,
  `DS:5997` == 0, the ISR is not re-entered (`DS:5b0e`) and SS == DGROUP. Interrupts are re-enabled
  around the call.
- Sim rate: `0000:c77a` sets `DS:5b04 = word DS:0e00[DS:08ee]` (`DS:08ee` = game speed from GPARMS).
  Table: `0x0aaa, 0x0fff, 0x1554` → **6.07 / 9.10 / 12.13 sim ticks per second** (×2 in phase 1).
  The table goes on (`0x4718, 0xbf60, 0x20a8`), but probably only 0..2 are used (guess).
- The ISR also polls input every game tick (60 Hz): `0dfe:bb49` (sound/keyboard queue (guess)) and
  `0dfe:b0d2 controllers_update` (see §4).
- At the end of each sim tick `02e6` sets **`DS:a646` = 1** ("new state ready").

### `state_match` setup (`0000:0000`–`00c4`)

1. `DS:baa0` (exit flag) = 0, `DS:ad96` = 1.
2. Demo (`DS:5cc1`): `DS:08f4/08f5` = 0xff (no human side). The teams are `rand()&15`
   (`1c26:1d12`), drawn until they differ, stored in `DS:08f8/08f9`. Also `08f3`=1 (shot cam on),
   `090f`=1 (fights on), `08f2`=6, `08f0`=2.
3. `6cbc` loads the team/roster data (`cdec`/`ce6a` read GTEAMS/GPLAYERS); `0d3a` clears the 8
   on-ice text slots.
4. If not the demo and `DS:bd36` == 0: pre-game coach menu `0dfe:17d2`; a result ≤ 2 means
   back to the menu (state 3).
5. `DS:5998`=1, `6e52` (init players/state, guess), `0a5c period_clock_init`.
6. If `g_phase` != 7: `5b74 match_load_assets` then `7276 faceoff_setup`. Otherwise (resuming into a
   fight): `627c fight_intro`, with fighters `DS:5922/5924` = `0x542b/0x553f`, then `a968`.
7. `c77a` sets the sim rate, `DS:a646`=0, then **`DS:0042` = 1, which starts the sim**.

`5b74 match_load_assets` shows "Loading..." and calls:

- `6138`: MAINRINK picture → far ptr `DS:8fc2`, plus palette copy `DS:9648` → `DS:5cc2` (0x300 bytes, MCGA).
- `5c4c`: the PLAYERS bank → `DS:babe`, with frame tables built by `0dfe:a260` from name lists at
  `DS:023e`/`026c`/`3382`. Single sprites: `puck`→`a95e`, `thex`→`a8aa` (marker under the human
  player), `pksh`→`a4d2` (puck shadow), `sbrd`→`93a4`, `ebar`→`ad2e`, `prd1..3`→`9384+4n`, `dig0..9`.
  It loads music `FACEOFF.MUS`, `FGT_INTR.MUS`, `ANTHEM.MUS` (`66ae`) and allocates the back buffers
  `DS:aa80`, `ae02` (scoreboard strip), `aad2`, `ad08` (`0dfe:8292`).
- `60a6` (only if `DS:08f3` shot cam enabled): pictures SHOTCAM0 → `DS:ad18`, SHOTCAM1 → `DS:ad22`, bank
  SHOTCAM → `DS:baf6`.
- Faceoff organ tune: `7276` picks one of 4 at random from `DS:adda` (MARCH1, CHARGE1, CHARGE4, MARCH2).

### Per-frame loop (`00c6`–`01ad`)

```
loop:
  wait until DS:a646 != 0 (or DS:baa0 set)        ; idle_nop spin, i.e. 1 frame per sim tick
  980e snapshot_state: cli; copy 0x288 bytes DS:53d6 -> DS:565e; clear dirty flags 53fa..53fc;
       DS:5950/5952/5954 = DS:58e6/58ea/58e8 + 0x288 (pointers rebased into the copy); sti
  a646 = 0; first frame: force redraw 5682..5684 = 1
  if DS:9354 (period over):  g_phase=6, coach menu 0dfe:17d2, 5868, 7276 (new faceoff), 70c6
  elif snapshot phase (58e4) == 7 and DS:ad10 == 0:  627c fight_intro
  elif DS:aa84 == 0:  5b74 (reload assets after the fight screen)
  else: 0678 scoreboard, 1066 HUD panels, 06c2 match_render, 528e match_keyboard; DS:baa4++ (frame count)
```

The renderer only reads the **snapshot** at `DS:565e` (= `53d6 + 0x288`). Every sim address has its
render twin at +0x288 (`53f7`→`567f`, `53f8`→`5680`, `565c`→`58e4`, players `53fd`→`5685`).
A port can run sim and render in one thread: step the sim at the rate above, snapshot, draw.

### How a match ends

- The loop runs until `DS:baa0` != 0. It is set by: game over (phase 5 → `8916` sets `DS:9a78` |= 0x40
  → `DS:599b`=1, `baa0`=1), Ctrl+Q + Y (state 3), the coach menu's abort (0x11), or any key /
  joystick button in the demo.
- Exit path `01b0`: `DS:0042`=0 (sim off), screen calls `0dfe:d2fb`/`cb9c`, CGA palette reset, `6680`
  (music off, guess).
  - `DS:599b` == 0 (aborted) → state 2 ("Quit to DOS?").
  - Demo → state 0 (title), unless a key already set state 3. The menu's 8-second timeout then
    loops back to the title (game-flow.md).
  - Game over: if a human side (`08f4`/`08f5` ≥ 0) has score ≥ the other side's, VICTORY.MUS plays.
    Then `0dfe:1d22` (box score, guess) and state 3. In league play (`DS:add8` = 1/2) it also runs
    `733a`, `0dfe:5614`, `menu_backdrop`, `0dfe:3fb8` and saves stats (`d1ee`, `d148`).

## 2. Game-state data model

### The sim block `DS:53d6`..`565d` (0x288 bytes, snapshotted each frame)

| DS | What |
|---|---|
| `53d6` | puck: `+0` x, `+2` y, `+4` vx, `+6` vy, `+8` z (height), `+a` vz (words) |
| `53e2..53f6` | shot-cam state: goalie x `53e2` (clamped 0x780..0xc80), pose `53f4`, controller of the goalie `53f6` (4 = CPU) |
| `53f7` | puck owner, player index (0xff = loose, 0..5 team 0, 6..11 team 1, 12 = referee) |
| `53f8` | camera/HUD mode: 0 normal, 3 faceoff, 4 fight, 5 full-screen rink without the HUD (F2) |
| `53f9` | view mode: 0 rink, 1 shot cam, 2 fight |
| `53fa..53fc` | dirty flags for the render (`5682..5684`: scoreboard, panels, full redraw) |
| `53fd` | **13 players × 0x2e**: team 0 = 0..5, team 1 = 6..11 (`DS:5511`), referee = 12 (`DS:5625`) |
| `565c` | `g_phase` (table below) |

Player record (`bp` = record; offsets confirmed by use unless marked):

| Off | Field |
|---|---|
| `+00` | action (index into `DS:262e` handlers and the `DS:25c0` anim length table; 0xff = none). Seen: 1 pass/idle-after-shot, 2 turning, 3 skating, 4 dir-double-tap move (guess: hockey stop), 5–7 down/falling (19 frames), 8 body check, 9 stick check (guess: hook), 0xb shot wind-up, 0xc shoot, 16 (`9c83`, launches puck) |
| `+01` | facing angle (byte, 256 per turn; the 8 sprite directions are `(a+0x10)>>5`) |
| `+02,+04` | x, y (world, signed words) |
| `+06,+08` | vx, vy, recomputed every tick from speed and facing (`0dfe:afa9`) |
| `+0c,+0e` | AI target x, y |
| `+14` | anim frame counter |
| `+15` | flags: 1 = at target/ready, 2 = ?, 4 = skating backwards, 8 = striding/accelerating, 0x20 = in penalty box/off ice (guess), 0x40 = ?, 0x80 = ? |
| `+16` | speed (0..`+2d`) |
| `+17` | controller: 0..3 = human (Joy1, Joy2, Kb1, Kb2), 4 = computer, 0xff = not on ice. Draws the `thex` marker when < 4 |
| `+18` | queued action (set by input/AI, taken by `98e4`) |
| `+19` | target heading (angle) |
| `+1a` | turn rate, +5 per tick up to 0x12 (0x0a backwards, 0x3c for late-game CPU) |
| `+1b,+1c` | shot aim angle (`|0x80`), stick direction code at release |
| `+1d` | team 0/1 |
| `+1e` | own index 0..12 (compared with `53f7`; 0x0c = referee) |
| `+1f,+20` | AI order (new / current: jump table `3364`, 12 cases) |
| `+21` | AI target facing |
| `+22` | position slot in the team, 0..5 (0 = goalie, guess) |
| `+24` | max speed (rating, guess); `+2d` = current speed cap |
| `+27` | flags: 4/8 = leaving/changing (guess), 0x10 = in the net/behind the goal (clipped at row 0x12 when drawn) |
| `+2c` | decays by 0x10 per tick (hit/fatigue, guess) |

### Other state

| DS | What |
|---|---|
| `565c` | phase: 1 skate to faceoff spots (sim ×2 speed), 2–3 faceoff (`93be`), 4 live play, 5 whistle (stoppage, ~180 BIOS ticks), 6 menus (sim idle), 7 fight, 8 fighters skate together, 9 after the fight |
| `58e6` | ptr to the puck carrier; `58e8`/`58ea` other player ptrs (goalies?, guess) |
| `58f0` | ptr to the pass receiver (the puck homes on it: angle `5aae`, speed `5aaf`) |
| `5912/5913` | score team 0/1 (wraps at 99); `5916[team+2*period]` = goals per period |
| `592c[12]` | penalty time per player (words) |
| `5910[2]` | current line 0..2 per team (`5530`) |
| `5922/5924` | fighter ptrs; `5926` fight-challenge window |
| `595b[2]` | "call for pass" request per team (`slot|0x80`) |
| `598e[2]` | per-team block counters (penalty kill?, guess) |
| `9355` | period (1..3, > 3 = overtime) |
| `8fb6` | period clock, seconds left; `DS:bab4` sub-second counter (60 per s) |
| `9a78` | 0x80 = period over, 0x40 = game over |
| `9a6a/9a6b` | current play per team (index 0..9 into the play-AI jump tables); plays at `DS:b324`, 16 × 0x72 (= PLAYBOOK.BIN, 1824 bytes): name at +0, 5 skater slots × 0x14 from +0x0e |
| `bab0` | team in possession/attacking (AI and camera use it) |
| `08ee..0917` | GPARMS.BIN (42 bytes, `ca64`): `08ee` speed, `08ef` CPU skill, `08f1` period minutes, `08f3` shot cam on, `08f4/08f5` human side flags, `08f8/08f9` teams, `08fa[2]` uniform set, `0900/0901` control type of player 1/2 (0 Joy1, 1 Joy2, 2 Kb1, 3 Kb2, 4 Computer), `0904/0905` index into the ptr table `DS:0a0c` (guess), `090f` fights on, `0910` scroll mode |

Clock (`0abe`, each sim tick in phases 3–4): elapsed = 60 Hz ticks since the last call (capped at 100).
It subtracts from `bab4`, and each time that goes negative: `8fb6`--, `bab4` += 60, `8404` (penalty
timers). Period length = `60*DS:08f1` s (demo 60 s). In league overtime it is divided by 4, minimum
120 s (`0a5c`). At 0: `9a78`=0x80, `8916`, whistle message 0x0d.

## 3. Render path (`06c2 match_render`)

World → rink-picture coordinates (perspective trapezoid, `09d2`/`0a22`):

```
sx = x * (0x490 - y/16) / 0x2192 + 0x1a8     ; 0x1a8 = 424 = centre of the 848-px MAINRINK
sy = 0x77 - (y/16 + y/128)                    ; y > 0 is the far boards (top of the picture)
```

(`/` is C division toward zero; it uses `lmul` `1c26:1e7c` and `ldiv` `1c26:1de0`.) The world is
x ±0xbc0 (end boards), y ±0x500 (side boards), with 45° corners where |x|+|y| > 0xe80 (`a3e7`). Goal
lines are at x = ±0xa90, the goal mouth is |y| ≤ 0x92 with height ≤ 0xc6, and a scored puck is put at
±0xae8 (`b112`). So x = ±3008 maps to sx ≈ 15..833.

Camera:
- `0ece` (sim): target `939c` = sx(puck) + 2·vx lead, clamped ±0x50 → `9a6e`. Vertical:
  `9a84 = 0x6f - |puck y|/64` (sign kept); `942c` eases toward 0x7d (0x64 in mode 5).
- `1a58` (render): scroll `9a8e` (rink px, left edge) chases `9a6e-160` with velocity `943c`, snapped
  to 8/4/2 px on EGA/CGA/MCGA. It is kept within [target-0x12c, target-0x14]. Vertical offset
  `a62c = 9a84 - 942c + 0x36`. `DS:0910` (F1) picks smooth vs. jump scrolling.
- `DS:6022` is the generic picture scroll from formats.md. The match uses its own `9a8e`.

Frame (`5681` == 0):
1. `0dfe:c1ae`: rink → back buffer, a 368×200 window (0x170 wide; Tandy uses the whole 0x350).
2. `20a2 draw_rink_sprites`: build a list of the 13 players (skipping those outside x ∈
   [`ba90`,`aad0`) or sx outside [`9a8e`-16, `9a8e`+336]) plus the puck (node -1). Insertion-sort it
   by sy ascending (back to front). Draw each with `0dfe:c617(sprite far, x, y)` in rink coordinates:
   - frame = `8f60 player_sprite_frame` (action, anim, facing; tables at `DS:0776`) → far ptr
     `DS:9db0[frame]` (0x72 frames; +0x72 = the second uniform set on CGA/EGA). The referee uses
     `DS:9356`.
   - MCGA team colours: `2512` points `DS:6030` at a 256-byte remap LUT `DS:994c` (colours
     0x10..0x15 → 0x1c..0x21) when the uniform set `08fa[team]` != 2.
   - extra stick sprite `DS:9dc0` for action 2; `thex` marker (`a8aa`) for human players.
   - puck: shadow `pksh` at (sx,sy), then `puck` at sy − z/16. While carried (`567f` != 0xff) the
     puck is at the carrier + a per-direction offset (`DS:0068`/`0084` tables, `244a`).
3. `1fa2`: foreground pieces (nets/boards, guess) `DS:bd26..bd34` at x 0 / 0x350, y 0xc7, only when
   near the ends.
4. `0e2e`: on-ice text messages (linked list `DS:baaa`, 8 slots × 0x36 at `DS:ab3c`, expire at a
   `5b06` tick).
5. `0dfe:ce6b`: copy back buffer (`9a8e`, `a62c`) → screen rows 0x36..199 (rows 0..199 in mode 5),
   then `0dfe:c243` (present, guess).

HUD (rows 0..0x35): `0678` → `0b5e`. It draws `sbrd` at (96,0), `prd1..3` at (0x92,10), and the
score/clock digits only when they change (caches `53b0`–`53b3`). `1066`/`13b4`/`1700`/`189e` draw the
left/right team panels ("Line", "Penalties:", "Select:"), cycling every 6 frames. The strip is kept
in `DS:ae02`.

Other views:
- `5681` == 1, shot cam: blit SHOTCAM0 (`ad18`) or SHOTCAM1 (`ad22`), mirrored by `0dfe:b4a7`
  depending on `DS:5ab6`, then `4ffa` draws the SHOTCAM bank sprites.
- `5681` == 2, fight: `afce` (FIGHT bank).

## 4. Input

`0dfe:b0d2 controllers_update` runs in the ISR at 60 Hz. There are 4 controllers at `DS:8e4c`, 0x15
bytes each (ptr table `DS:2974`): 0 Joy1, 1 Joy2 (`8e61`), 2 Kb1 (`8e76`), 3 Kb2 (`8e8b`). Joystick
buttons come from port 0x201 (`1c26:010d`), axes from `1c26:0008` every 4th tick.

The keyboard ISR `0dfe:7084` keeps `DS:a8d8[scancode]` = down. `0dfe:aff0`/`b01f` map scancodes
from `DS:18d0`:

| Pad | Directions UL U UR L R DL D DR | Button A | Button B |
|---|---|---|---|
| Kb1 | Home Up PgUp Left Right End Down PgDn (alt: Home ` PgUp \ + End − PgDn) | Ins, keypad 5, Enter, F11 | Backspace |
| Kb2 | Q W E A D Z X C | S, Space, LShift | Tab |

Direction code → angle: `DS:18f5`. Controller fields: `+0` A down, `+1` B down, `+2` dir code (0 =
none), `+3` dir angle, `+6` A pressed, `+7` A released, `+8` dir double-tap, `+9` A double-click,
`+a/+b` dir/angle latched on axis ticks, `+e` latch, `+f` A hold ticks, `+10` ticks since release.
`0dfe:afce controller_read(n)` copies 16 bytes to `DS:5fc2` (ptr `5fd4`). `b1e4`/`b1f5`/`b206`/`b217`
clear events.

Human player: `0418` calls `a6c2(DS:0904[side])` for each side with `DS:0900[side]` < 4. That calls
`a6d9` on the player ptr `DS:0a0c[n]`; it skips players with `+17` ≥ 4.
- Direction held → `+19` = angle, flag 8 (skate), speed cap = max. No direction → glide (flags &= ~0x0a).
- Live play, carrying the puck: A press → wind up (action 0xb; power `5991` +1/tick, at 7 → `bc8f`
  slap shot / shot cam). A release → shoot (0xc; `9c35` → wrist shot `b61a` if power < 7 at frame 1,
  slap `bb00` at frame 3).
- Without the puck: a quick A press while a CPU teammate has it → call for a pass (`595b`). Otherwise
  body check (8). A held ≥ 18 ticks → action 9.
- Dir double-tap → action 4. A double-click by fighter `5922` during `5926` → `8bae` start fight (if
  `090f`).
- B (in phases 1/4/5) → `5530`: next line (`5910[team]` cycles 0..2) → `5576`.
- Phase 1: A + direction → `a920`, switch to another skater (guess).
- Shot cam (`c0de`): the goalie's controller moves `53e2` and picks pose `53f4` from `DS:0c7d[dir]`;
  the CPU goalie is used when `53f6` == 4.

Keyboard in the frame loop (`528e`, `getkey`):
- F1: toggle scroll mode `0910`.
- F2 (live play): toggle `53f8` 0/5 (full-screen rink).
- Ctrl+P: "Game is paused".
- Ctrl+Q: "Do you really want to abort this game? (Y/N)".
- Space in phases 1–2: coach menu `0dfe:17d2` ("Play Hockey / Start Next Period / Return to Game /
  Game Options / Coach <team>"). Coach `56a0(team)` offers Modify Lines / Playbook / Call a Time-Out.
- Per side, by layout `DS:5914[side]`:
  - layout 0: Tab = line change, 1–4 = call play (`7632`, "Play: %s"), 5 = `598c`.
  - layout 1: Backspace = line, 8/9/0/− = plays, = = `598c`.
  - `598c` toggles `591e[team]` and shows "Pulling Goalie" / "Goalie".
- Demo: any key or button ends the demo (state 3).

## 5. Subsystems

Size = instructions in the extended index, summed over the address range.

| Subsystem | Entry / range | Reads / writes | Size | Port |
|---|---|---|---|---|
| sim tick + phase machine | `02e6`, `0418` (jump table `0000:0660`) | `565c`, timers `595d/595e/5926/598e`, `594c` (delay-of-game count: puck held in own zone > 180 ticks → msg 0x12) | ~270 | easy |
| clock / period / game end | `0abe`, `0a5c`, `8916`, phase 5 at `04c2` | `8fb6`, `bab4`, `9355`, `9a78`, `9354` | ~200 | easy |
| player update + actions | `98e4` (13 players), handlers `DS:262e`, `9c89` turn, `9d9f` move, `a3e7` boards | player records | ~1700 (`980e`–`a6c2`) | medium |
| human control | `a6c2`/`a6d9`, `0dfe:b0d2`, `afce` | controllers, player `+18/+19/+15` | ~240 + 150 | easy |
| team AI | `25da(team)` → `2ecc`/`2fc6` (setup), `2bbc`/`27c0` (attack/defend), `44d6` plays (jump tables `457c`, `4c60`, `4fdc`, 10 plays), `3364` per-player orders (12) | `bd44`, `9382`, `9428`, `8fc0` (puck x mirrored per team), `9a61` zone | ~3600 + 430 | hard |
| referee | `899c` (cases by phase at `8b96`), sprites rfr/rfd/rtr | player 12 | ~170 | easy–medium |
| faceoff | `7276` setup, `68e6`/`6a2a` positions (spots `DS:04da..050a`), `937c`, `93be`, `95bb` | `53c4..53d4` | ~600 | medium |
| puck physics | `b112`: carried = copy carrier; pass homing; friction `DS:0abe`=0xf8/256; gravity `592a`; goal/net tests | `53d6..53e1` | ~1700 (`b112`–`c45e`) | medium |
| shots / passes | `b61a` launch, `bb00` slap, `bc8f` (sets shot cam), `9bf3`/`9c35` | `5991/5992`, `58f0` | in the above | medium |
| checking / penalties | `9aa4`/`9a9c` checks, `9ed2`/`9f00` hit tests, `b8e3(code)` penalty (minor/major times `DS:0ac0/0ac6` scaled by period length), `8500` box, `8438` "Penalty Over" | `592c` | ~1100 (`8172`–`8f60`) | medium |
| goal | `b985(team)`: power-play release, `5912`++, scorer/assist text (`82fa`, `87f2`), faceoff to the loser `5996` | | ~100 | easy |
| messages | `b97a`/`b962(n)` whistle + text `DS:04b0[n]` (0 GOAL … 0x0d END OF PERIOD, 0x0e END OF GAME, 0x12 Delay of Game …), `80fc` stop play (guess) | `0e2e` list | ~200 | easy |
| fight | `8bae` start, `a968` (phase 7), `627c fight_intro` (FIGHT pic/bank, "%s\nvs.\n%s", taunts at `DS:33ea`, FIGHT/FGT_WIN/FGT_LOST.MUS), sim `a9e5`→`abbd`, draw `afce` | `5a34..5a5c`, `ad10` | ~1300 | medium, self-contained |
| shot cam | trigger `bc8f`, puck `be85`/`c2f5`, goalie `c0de`, draw `4ffa`–`522c` | `53e2..53f6` | ~600 | medium |
| camera | `0ece` (sim), `1a58` (render) | `939c`, `9a6e`, `9a8e`, `a62c`, `943c` | ~600 | easy |
| render | `06c2`, `20a2`, `244a`, `8f60`, `2512`, `1fa2`, `0e2e` | snapshot | ~1300 | medium (`8f60` tables) |
| HUD / scoreboard | `0678`, `0b5e`, `1066`…`198a` | | ~1000 | easy |
| pause / lines / playbook / time-out | `528e`, `5530`/`5576`, `598c`, `7632`, `56a0`, `0dfe:17d2` | | ~900 | easy |
| sound/music cues | `cc22(music, loop)` (as in state_match), `66ae` load, `67c0`/`6680`/`676c` stop (guess) | | small | easy |

## 6. Suggested porting order

1. **Rink + camera skeleton.** Load MAINRINK/PLAYERS (`src/assets.c` exists). Implement `09d2`/`0a22`,
   the snapshot model and the 368-px back buffer with `9a8e`/`a62c` scrolling, and draw 13 static
   players + the puck sorted by sy. This replaces `src/rinktest.c`.
2. **Sim clock.** A fixed-step sim at 6/9/12 Hz (`DS:0e00`), the phase variable, the period clock
   `0abe` and the scoreboard `0b5e` (sbrd/prd/dig).
3. **Skating.** `98e4` turn/move (`9c89`, `9d9f`, `afa9`), boards `a3e7`, `8f60` frame selection,
   and human control `a6d9` with the keyboard table. This is the first playable step: skate one player.
4. **Puck.** `b112` carried/loose/friction, `b61a`/`bb00` shooting, the goal test and `b985` scoring.
   Now you can score on an empty net.
5. **Faceoff + referee** (`7276`, `68e6`, `93be`, `899c`) and phase transitions 1→2→3→4→5.
6. **Team AI** (`25da`, `3364`, plays). This is the big one; start with order 0/1 (chase the
   puck/return to position) and stub the playbook.
7. Checking, penalties, messages, HUD panels, line changes, pause/coach menus.
8. Shot cam, then fights (both self-contained screens), then the demo-mode wiring.

## Open questions

- `0dfe:c617` mirroring for west-facing frames: is it a flag in the frame table or in the sprite flags?
- Exact action names 1/2/4/9/10/13–16, and the meaning of flags `+15` 2/0x40/0x80 and `+27`.
- `0900/0904/0a0c`: how a side's human player pointer is chosen and switched (`a920`, `19e6`).
- `0e00` table entries 3–5; `0dfe:bb49`; `0dfe:c1ae`/`ce6b`/`c243` argument meanings.
