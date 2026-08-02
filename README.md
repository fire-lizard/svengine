# ShogiVar XBoard/CECP engine

A standalone [Chess Engine Communication Protocol](https://www.gnu.org/software/xboard/engine-intf.html)
(CECP / "xboard protocol") engine that plays the shogi variants from **ShogiVar**.
It reuses ShogiVar's rules + AI (`backend.c`) unchanged and drives it headlessly
over stdin/stdout, with no GTK, dialogs, or drawing code.

## Files

| File | Purpose |
|------|---------|
| `svengine.c`  | CECP protocol loop, coordinate codec, move cache, variant table |
| `nullfront.c` | no-op implementation of `frontend.h` + the `FORM` function pointers |
| `config.h`    | minimal `config.h` (`DATADIR`) so `backend.c` builds without autotools |
| `build.bat` / `Makefile` | MSVC / gcc build |

The engine links against `backend.c` and `common.h`. The **only** change to the
shared backend is a behaviour-preserving split of `CompMain()` into `GenCompMoves()`
(generate the legal-move list) and `MakeBestMove()` (play `CompLegal[BestMove]` down the
identical apply path the computer player uses); `CompMain()` itself is unchanged, so the
GTK build is unaffected.

## Build

```
# Windows (MSVC) -- from a VS command prompt, or let build.bat find vcvars:
cd engine && build.bat

# Linux / macOS (gcc or clang):
cd engine && make
```

Do **not** define the `MSVC` macro: leave it undefined so `backend.c` takes the
`MoveObject()` free-function path that `nullfront.c` provides.

## Run

The engine needs ShogiVar's `Data/` directory. It defaults to `./Data` relative to the
current directory; override with `SHOGIVAR_DATA`:

```
SHOGIVAR_DATA=../Data ./svengine        # or run it from the repo root where ./Data exists
```

Under XBoard:

```
xboard -fcp ./svengine -fd /path/to/engine -variant shogi
```

Smoke test (deterministic):

```
$ printf 'xboard\nprotover 2\nnew\ngo\nquit\n' | SHOGIVAR_DATA=../Data ./svengine
feature myname="ShogiVar 1.55" variants="shogi,micro_shogi,5x5+5_shogi,6x6+6_shogi,whale_shogi,7x7+6_shogi,yarishogi,heian_shogi,sho,crazywa,heian_dai_shogi,chu,dai,tenjiku,daidai,maka,tai" usermove=1 ping=1 setboard=0 sigint=0 sigterm=0 colors=0 draw=0 analyze=0 san=0 debug=1 done=1
move c1c2
```

The engine also understands a non-protocol `moves` command that prints the legal-move list
for the side to move (handy for debugging; a real GUI never sends it). If the side to move
may pass, `moves` lists `@@@@` alongside the piece moves.

### The null move (`@@@@`) — passing

CECP encodes a pass as `@@@@`. In the six large variants (chu, dai, tenjiku, daidai, maka,
tai) a player may pass, but only via a **lion-powered piece** (Lion, Horned Falcon, Soaring
Eagle, Teaching King): historically the piece steps to an adjacent square and straight back
(*jitto*), leaving the position unchanged. ShogiVar already implements exactly this — its GUI
lets you pass by double-clicking such a piece — so the engine routes `@@@@` through the same
`LionIgui()` path. Consequences that follow from the rule, all covered by `test_nullmove.sh`:

- Passing is **rejected in the other 11 variants** (and whenever the side to move has no
  lion-powered piece left): `Illegal move (Black has no Lion-powered piece to pass with)`.
  The gate is the piece data, not a hardcoded variant list.
- You **cannot pass out of check** in chu/dai/daidai (`Illegal move (passing would leave
  your King in check)`); tenjiku/maka/tai permit it, matching ShogiVar's own king-capture
  rule for those three. A rejected pass leaves the position and side-to-move untouched.
- The engine will **emit `move @@@@`** when it has no ordinary move but can still pass.
- A pass does not promote the lion even if it sits in the promotion zone.

### Illegal-move diagnostics

A rejected move is reported in CECP's `Illegal move (reason): <move>` form, and the reason
names the piece, its colour, and the specific cause:

```
Illegal move (that piece is the White Pawn but it is Black to move): a7a6
Illegal move (the Black King cannot capture your own Gold): e1d1
Illegal move (the Black Silver does not move to that square its legal targets are g2 f2): g1g4
Illegal move (the Black Pawn cannot promote on this move so remove the +): e3e4+
Illegal move (the from square is off the 13x13 board): a13a14
Illegal move (Black has no Rook in hand to drop): R@e5
Illegal move (the drop square holds a Black Pawn): P@e3
Illegal move (the move cannot be parsed): hello
```

Causes distinguished: off-board square, empty from-square, wrong-colour piece, capturing
your own piece, a destination the piece cannot reach (with its actual legal targets listed),
promotion required / forbidden, and for drops: unknown piece letter, piece not in hand, or an
occupied target. Reason text is kept free of `(`, `)` and `:` so the line stays parseable.

### Game result

The engine emits a CECP result line (`1-0`/`0-1` with a `{reason}`) when the game ends,
whether its own move or the opponent's delivered the mate. This matters for the latter case:
when a user move checkmates the engine (or captures its King in Tenjiku/Maka/Tai), the backend
sets game-over and it becomes the engine's turn with no move to make; the engine announces the
loss rather than going silent and leaving the GUI waiting.

## Variant support

All 17 ShogiVar variants **load, generate legal moves, and the AI plays**, and all 17 are
advertised in the `feature variants=` line. Names are the caller's requested tokens:

| GUI name          | ShogiVar | Board | Notes |
|-------------------|----------|-------|-------|
| `shogi`           | Shogi    | 9×9   | |
| `micro_shogi`     | Micro    | 4×5   | |
| `5x5+5_shogi`     | Mini     | 5×5   | |
| `6x6+6_shogi`     | Judkin   | 6×6   | Judkins Shogi |
| `whale_shogi`     | Whale    | 6×6   | |
| `7x7+6_shogi`     | Tori     | 7×7   | |
| `yarishogi`       | Yari     | 7×9   | |
| `heian_shogi`     | HShogi   | 9×8   | Heian Shogi |
| `sho`             | Sho      | 9×9   | Sho Shogi |
| `crazywa`         | Wa       | 11×11 | Wa Shogi, with drops |
| `heian_dai_shogi` | Heian    | 13×13 | Heian Dai Shogi |
| `chu`             | Chu      | 12×12 | lion / igui |
| `dai`             | Dai      | 15×15 | lion / lion-dog |
| `tenjiku`         | Tenjiku  | 16×16 | fire-demon burn |
| `daidai`          | DaiDai   | 17×17 | |
| `maka`            | Maka     | 19×19 | Maka Dai Dai; emperor |
| `tai`             | Tai      | 25×25 | emperor teleport |

Move-encoding completeness (the `enc` field in the variant table):

- The 9 boards with ≤9 ranks and no special pieces (shogi, micro, mini, judkin, whale, tori,
  yari, heian_shogi, sho) encode losslessly as coordinate atoms: `e3e4`, `e3e4+` (promote),
  `P@e5` (drop). Drop labels are the GUI's own piece letters (see below).
- The exotic variants (chu, dai, tenjiku, daidai, maka, tai) have **lion two-leg moves and
  igui (capture-in-place)**, which ShogiVar records with the intermediate square in a separate
  array (`ExtraCapture[]`). These use HaChu's multi-leg CECP notation (see below).
- **Fire-demon burns and emperor teleports** are applied correctly on the board but are not
  separately spelled in the move string — like HaChu, the burn/teleport is a side effect of a
  move the GUI already knows how to resolve, so the wire move is the ordinary `from`→`to`.

### Multi-leg lion moves (HaChu-conformant)

A lion move that passes through an intermediate square is encoded exactly as H.G. Muller's
HaChu does (`move.c` / `ParseMove`):

- **Input** (`usermove`): a single line with the legs joined by commas, each leg a full
  `from``to` pair — `usermove f8f9,f9g10` (step to f9 capturing en route, then to g10). An
  igui returns to the start square: `usermove f8g8,g8f8`. This is the exact string XBoard's
  `SendMoveToProgram` puts on the wire.
- **Output** (engine's move): **one `move` line per leg**, each non-final leg ending in a
  comma (the continuation marker HaChu emits with `multiLine=1`):

  ```
  move f8f9,
  move f9g10
  ```

The intermediate is emitted for every lion move that has one, so two moves that share a
`from`/`to` but pass through different squares stay distinguishable (this replaced an earlier
`from,mid,to` three-square form that also aliased same-endpoint moves). No-capture straight
2-steps and knight-jumps are plain `from``to` moves, matching HaChu's `NewNonCapture` — only
en-route captures and igui carry a path.

Ranks are 1-based (bottom rank `1`), with ranks ≥10 written as two digits (e.g. `f9g10`, or
`c13c12` on the 13×13 board). This matches XBoard's rule exactly — `common.h` counts ranks
from 0 *only* on a board of exactly 10 ranks (`ONE = '1' - (BOARD_HEIGHT == 10)`), and no
ShogiVar variant has 10 ranks, so every board here is 1-based.

## How it works

`buildCache()` generates the legal moves once (`GenCompMoves`) and formats each
`CompLegal[k]` into a CECP string, caching string↔index. An incoming move is matched by
normalized string compare to recover `k`, then `applyIndex(k)` plays it. One formatter thus
serves output, input-matching, and legality. `emitMove()` renders the engine's own move from
that same cache string, splitting it on commas so a multi-leg lion move goes out one `move`
line per leg. Moves that differ in effect always format to different strings (a lion's path is
part of its string); the only strings that can repeat are behaviorally identical moves — the
same no-capture 2-step ShogiVar happens to generate more than once — so matching the first is
always correct.

### Drop labels

A drop is `<letter>@<square>`, and the letter has to be the one the **GUI** uses for that
piece — QBoard sends a Wa Shogi Sparrow Pawn as `P@h6`. ShogiVar's piece data has no such
letter, so labels come from `DROP_LABELS` (svengine.c), keyed by variant + `sname`, falling
back to the `sname`'s initial with collisions bumped to the next free letter.

The fallback alone is only right where those initials happen to *be* the GUI's letters —
true for shogi/mini/judkins/whale/tori/heian, false for Wa Shogi, whose snames (`SP`, `SW`,
`SO`, `SC`, `VW`, `VSt`, …) collide constantly: 11 of the 16 hand pieces came out wrong.
The Sparrow Pawn was labelled `J`, so `P@h6` was refused as an unknown piece — and worse,
`C`, `D`, `E`, `G`, `H`, `L`, `V` and `W` each named a *different* piece than the GUI means
by them, so those drops silently played the wrong piece. Yari Shogi's three `Y*` pieces
collided the same way. `test_drops.c` pins the letters for Wa, Yari, Judkins and shogi.

A label may list more than one letter (`{ "Yari", "YR", "RY" }`): the first is what the
engine emits, the rest are also accepted from the GUI. QBoard needs this because it is not
self-consistent in both directions — it writes a Judkins Knight as `Y` but parses only `N`,
and the reverse for the Yari Rook.

Integration invariants the engine maintains (each was found to silently corrupt results if
violated):

- `Computer = "None"` throughout, so ShogiVar never auto-replies for a side
  (`SetPieces`/`NextTurn2` both call `CompMain()` when `Computer == Turn`).
- `SeeMove = 1` during generation, or Lion moves are silently omitted.
- `LionVictim = ExtraCapture[k]` before applying, or a Lion's en-route capture is lost and
  igui degenerates into a pass.
- `NullFrontInit()` runs before `SetPieces()`, so the `Board.*` function pointers are
  non-NULL when `SetPieces`/`NextTurn2` dereference them.

## Notes / next steps

1. **Board rendering handshake**: the engine advertises variant names but does not yet emit
   `feature setup=` + FEN + `piece` (XBetza) definitions, so a GUI must already know each
   board (QBoard does). Adding a `setup`/FEN emitter per variant would make the engine fully
   self-describing; the *move encoding* is already in place.
2. **No time management**: strength is the AI's search width (`Grade`, default Weak =
   `Level 1`); `level`/`st`/`sd`/`time`/`otim` are accepted and ignored.
