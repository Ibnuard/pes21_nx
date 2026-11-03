# Mini Soccer ground, goal kicks and defensive controls — v131

This revision follows the v130 Switch review: intro scenery still appeared
flat, the shortened goalkeeper approach looked unnatural, Legend defenders
could remain passive, and directional skills felt less usable than R3.

## Mini Soccer scenery and goal kicks

The existing 600 by 600 metre outer ground now uses continuous world-space
grass/soil texture, with broad variations that survive distance filtering.
Paving has its own visible block detail. The accepted court, track, fence,
city panorama and camera-clear geometry remain identical to v130. Seven
previews cover intro, corners, both goal ends and replay. The cooked-package
audit additionally checks ground UVs and decoded texture quality so a stale
mesh or flat texture cannot pass only because its positions still match.

Goal-kick ball placement moves to 7.25 metres inside the goal line, allowing
the original native goalkeeper approach to remain intact. The v129 standby
shortening is removed. Both native restart helpers preserve native side,
phase, lateral placement and height; the judge publishes the new destination
through its original record writer. This is Mini-only and lies inside its
penalty area, beyond the small painted goal area. Ordinary match placement
and all other restarts remain native.

See [ground and packed audit](MINI_SOCCER_ARENA_V131.md) and
[goal-kick boundary and native probes](MINI_SOCCER_SETPIECES_V131.md).

## Shared skills and COM defence

Players can keep steering with LS and flick RS with ZR released. The earlier
native gesture required a new LS transition after RS, which continuous
dribbling did not provide. A per-call command copy relaxes only that LS
predicate after a genuine fresh RS flick. Native history, gesture angles,
assist, player skill eligibility and animation selection remain intact.
Holding RS does not repeatedly trigger the adaptation; P1/P2 state is separate.
The original gesture, double R3, shot feints, controlled shots, chips and
super cancel keep their existing controls and priority.

COM defence has two scoped changes. The selected CPU cursor is repaired
before native `Player::Main` creates its manual-input pointer, preventing a
late stale ownership snapshot from bypassing PlayerAI. An experimental FL26
distance adaptation halves the already-computed defensive cushion at two
verified native ActionDelay callsites. It applies only to local one-player
COM outfield defence in exact open play. Offensive play, humans, two-player
matches, keepers, restarts and other callers keep their original behavior.

This is an adapted defensive-distance policy, not the PC AI implementation.
The FL26 CPU reaction rows were not copied: the verified Legend values would
add delay rather than address this complaint. Native difficulty curves and
player attributes are retained. Bounded logs expose selected COM admission,
action, effective difficulty and the distance trial for device comparison.

These shared native routes apply to Exhibition, Cup, League, Master League
and Mini Soccer. The server-generated Manager League simulation is separate.
See [skill controls and evidence](NATIVE_SKILL_CONTROLS_V131.md) and
[COM scope and native evidence](COM_DEFENCE_V131.md).

## Delivery and acceptance

Application/NRO/Credits remain **2.1.0**. Install the four matched runtime
files together over a complete FNX27 runtime: NRO, `MiniSoccer/entrance.bin`,
`MiniSoccer/arena.bin`, and the MiniSoccer PAK. There are no backend, database,
OBB or CPK changes. The separate editable model archive is for PC use.

The device review should compare intro ground detail, long/short goal kicks
at both ends, held-LS skills with skilled/ordinary players, and Legend when
the user stands still with the ball near the selected defender. Then check
possession changes, rematch and ordinary Exhibition. Host/native probes
establish the changed contracts; final animation, filtering and match-wide
aggressiveness still require Switch acceptance.

The prior v130 baseline records 12 failing legacy UI source assertions. It
is retained as historical evidence and is not counted as a fresh v131 run
or a green full-suite claim.

Future Mini Soccer ideas discussed, but not implemented in this revision:
quick Press/Balanced/Counter tactics, a short-match or first-to-five option,
and concise goal highlights. These should follow stable core play and input.

## Final build and package verification

The final runs passed 166 Mini Soccer tests, 75 skill/input tests, 27 COM
tests and 26 selected ordinary-mode regression tests. These are per-run
counts; the pad-routing regression also appears in the skill run. Optional
native and donor fixtures were available. Ground tests were repeated after
the packed-UV checker was corrected for native half-float quantization.

The isolated build succeeded with one compile/link worker. Its three ELF
load segments match the NRO byte-for-byte, the embedded icon matches the
project artwork, and NACP reports 2.1.0. Packaging verified 338 source/test/art
pins, the unchanged nine paired runtime inputs, every runtime hash and every
ZIP member. The arena retains 7,194 triangles and 13 materials; its PAK has
65 members and grows by 750,134 bytes relative to v130.

Deliveries under `D:/PESNX-Cache/Deliveries`:

- `FootballNX27-v2.1.0-MiniSoccer-EXPERIMENTAL-v131.zip`: 49,976,067 bytes;
  SHA-256 `01888a3600a80dd421c99f19add0d791f4ce0a34f4be6a0798f36beba181fa89`.
- `FootballNX27-MiniArena-v131-Editable.zip`: 20,911,872 bytes;
  SHA-256 `6c8e76379655f3bfa2bcbc923bd0e2f5af86dd759b504586e2c784c151671e0f`.
- `FootballNX27-MiniArena-v131-Preview.png`: the entrance composition preview,
  not a Switch screenshot.

NRO build ID: `b4f65a63c1e32e115f6764747265dda51879f5be`.
NRO SHA-256: `d50e6f7df11e4278516de843bb711e86c259bc2a0aceeff3a658b5293e9369f2`.
The runtime ZIP contains `BACA-DULU.txt` and `VERIFICATION.json`. The update
has not been installed on the user's Switch automatically.
