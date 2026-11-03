# Mini Soccer corner formation v128

The v127 Switch review confirmed six players per side, but corner formations
crowded the goal area. The native corner policy was still sized for eleven
players. This adapter changes only the experimental mode's corner destinations.

## Evidence

The compatible local runtime is `dist/pes21_nx/libUE4.so`, SHA-256
`a27939569d6013502873076b517e8bc0d9f63cabacd17d944d88a8b1dcc8d187`.
REA's Ghidra/IDA provider was unavailable in this workspace. Bounded local
ELF/Capstone inspection and actual ARM64 Unicorn execution were used instead.
Raw native material remains in ignored `local-debug/mini-soccer-v128/setpieces`.

- `Team::SetOffencePlayerNumCornerKick` selects **4, 5 or 6 receivers** from
  the attack-level setting, without counting admitted outfield players. With
  six actors including a keeper and a taker, four receivers use everyone left.
- The native corner Line branch puts four receivers at the same longitudinal
  penalty-spot coordinate. Its native field dimensions are already scaled;
  this is not an unscaled 105 m pitch coordinate. The ARM64 test reproduces
  the identical X values for the four available attackers on the compact field.
- `UpdateBasePosition` produces the initial destination array through
  `AdjustSetPlayPosition`. `AdjustSetplay` calls `AdjustCornerkick` while the
  match is out of play or preparing the restart. These paths operate on
  formation destinations, not rendered models or physical player transforms.
- The nearby eleven-player X clamp in `AdjustSetplay` belongs to another
  restart branch. It is not the corner correction point.

These observations establish a concrete eleven-player policy mismatch. They
do not reconstruct every frame of the user's hardware report.

## Adaptation

`source/mini_soccer_setpieces.inc` provides
`mini_soccer_setpieces_install(so_module *)`. Install it only in the existing
experimental build, after the player and pitch adapters. It contributes
`MINI_SOCCER_CAP_SETPIECES`; all native guards must pass before the capability
is enabled. Unknown ABI layouts keep the new prototype unavailable.

The adapter reserves a corner taker and at least one covering player, and caps
box receivers at two. It counts actual admissions and reduces the number after
send-offs. If the native team update precedes taker selection, it reserves an
outfield slot for that taker rather than counting every remaining player.

The native initial-placement and pre-kick adjustment bodies still run. Their
corner destination outputs then receive the same compact arrangement:

- Attack: staggered near/far receivers, an edge option, and cover near halfway.
- Defence: two box defenders, cutback cover, edge cover, and a counter outlet.
- After dismissals, essential jobs take priority and excluded actors stay out.

The native receiver selection is preferred when its orders are admitted and
valid; otherwise actual outfield roles provide a deterministic fallback.
Keeper identity comes from the native role, never a fixed actor number. The
keeper and active taker retain their native destinations. The full eleven-slot
native stride remains intact for both teams.

Coordinates use the current pitch extents and attack direction, including the
new shared **55.7483 x 48.1681 m** geometry. No pointers or assignments are
cached across calls, restarts, halftime or fixtures. Only `CORNER` in native
`OUT_OF_PLAY`/`SET_PLAY` status is adapted. The in-play transition immediately
returns complete control to the ordinary AI policy. Free kicks, penalties,
goal kicks, throw-ins and all normal eleven-player matches retain native paths.

This first six-a-side correction uses one compact receiver arrangement across
the native runner strategy choices. It does not implement separate six-a-side
Train/Crowd GK variants. The UI should describe the experimental fixed corner
arrangement if those runner strategy labels would otherwise be offered.

## Native boundaries

| Boundary | Purpose |
| --- | --- |
| `Team::SetOffencePlayerNumCornerKick` | Bounded equivalent of the native count rule; ordinary 4/5/6 behavior preserved |
| `TeamFormation::AdjustCornerkick` PLT | Calls untouched native body, then adjusts pre-kick formation destinations |
| `TeamFormation::AdjustSetPlayPosition` PLT | Calls untouched native body, then applies matching initial destinations |
| Global registry and TeamAI getters | Borrow the current match, field, admission and role data without retaining pointers |

Complete native function fingerprints, both PLT fingerprints and the enclosing
formation routines are checked before the first mutation. PLT interception
leaves the original complex bodies callable and avoids recursive wrappers.

## Verification and hardware limit

`python -m pytest tests/test_mini_soccer_setpieces.py -q`: **18 passed**.

The focused checks cover actual ARM64 ordinary count equivalence, the native
four-player Line reproduction, shared initial/running destination output,
keeper/taker preservation, excluded/sent-off actors, both corners and halves,
invalid state rejection, and unchanged ordinary/in-play/non-corner behavior.
Native checks report an unavailable local fixture when the supplied library or
Unicorn is missing; proprietary data is never restored into the public tree.

These are bounded routine and policy tests, not a complete Switch match.
Hardware acceptance remains: corners at both ends, left/right takers, COM and
player corners, the kick-to-in-play transition, halftime, a dismissal, rematch,
and normal Exhibition after leaving Mini Soccer. Movement and marking may
still need gameplay tuning. The adapter never repeatedly teleports actors.
