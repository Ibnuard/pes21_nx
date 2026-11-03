# Mini Soccer native player adapter

The experimental adapter in `source/mini_soccer_players.inc` reduces native
match admission to six actors per team. It retains the engine's original
22-actor allocation, eleven-slot team stride, and complete squad records.
It does not simulate six-a-side by hiding models or falsifying player counts.

## Identity and formation

Squad formation slots and live actor order are different domains. Native
plan import resolves each formation slot through its member identity and
then through `OrderInfo::GetOrderNoFromMemberId`. The adapter captures this
permutation in `SetMatchPlanToTeamParameterPre` and retains formation slots
0, 2, 4, 6, 8, and 10. Formation slot zero remains the club's actual keeper,
even when that player has an odd live actor order.

Both teams receive a fixed 2-2-1 shape through the bounded temporary role and
position setters. Native `ReflectTmpToOrdinaryData` copies these values into
ordinary formation data during initial setup and later plan refreshes.
Coordinates use native X for attack direction, Y for height, and Z for width.

| Formation slot | Role | Native position |
| --- | --- | --- |
| 0 | Goalkeeper | (-31, 0, 0) |
| 2, 4 | Centre-back | (-17, 0, -10), (-17, 0, 10) |
| 6, 8 | Central midfielder | (-2, 0, -10), (-2, 0, 10) |
| 10 | Forward | (16, 0, 0) |

## Admission and lifecycle

`MatchInfo::SetEntry` and `FlowOutput::SetEntry` preserve native exclusions
and apply the mapped mask. This covers ordinary entry updates and pause or
rejoin restoration. Initial match setup populates MatchInfo before importing
the plan, so Pre also filters the already-populated current side immediately.

Call `mini_soccer_players_prepare_match()` before every native match bootstrap,
including rematches. It retires both maps, captured incoming flags, and native
pointers without dereferencing objects from the previous fixture. An invalid
or incomplete identity permutation withholds that entire side and sets
`mini_soccer_players_setup_failed()`. It cannot silently admit eleven players
on a compact pitch.

Native `GetEntryNum` remains unchanged and counts six real admission flags.
The experimental minimum is four players. Its normal seven-player default
and the forfeit comparisons remain native. The adapter restores a minimum
it changed if the same MatchEnv object is subsequently reused outside Mini
Soccer; it does not overwrite unrelated normal-mode limits.

Restart takers and captains retain their assigned member when admitted.
Otherwise they fall back to an admitted outfield member, preferring the
forward, with the keeper as the last resort. Excluded defensive overlap
targets are cleared. Both user-coach and COM automatic substitution modes
are disabled for the fixed-squad prototype.

## Installation and verification

Installation checks 22 exact function fingerprints before installing any of
the eleven leaf or bounded-helper replacements. Helper calls use their native
executable addresses; fingerprints are read from the writable module backing
before finalization. An unsupported runtime leaves the player capability
unavailable. Ordinary release builds do not install these hooks.

`tests/test_mini_soccer_players.py` has 13 focused checks. With the compatible,
legally supplied ignored runtime, Unicorn executes the original ARM64 entry
setters, count and forfeit comparisons, plan-to-actor bridge, temporary
formation reflection, restart setters, and COM/user-coach mode dispatch.
The checks cover inactive-mode equivalence, a permuted keeper, six actual
entries, rematch reset, native exclusions, invalid maps, malformed indices,
and guarded ABI fingerprints. Missing native fixtures are reported as skips.

These probes do not execute a complete Switch match. Visual actor removal,
AI movement with reduced teams, kickoff and half-time placement, restart
execution, and geometry integration still require hardware playtesting.
