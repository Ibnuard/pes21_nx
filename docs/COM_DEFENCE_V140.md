# Secondary marking with native MARK_HARD, v140

The user accepted v139's pressing on Switch, but reported that Legend still
left forwards loosely guarded and allowed easy carries from midfield. V140
retains the v139 presser selection and adds bounded off-ball marking through
the native tactical instruction used by both Mobile and FL26 PC.

## Native evidence

Instruction 14 is named `MARK_HARD` by the native instruction label getter.
`DefenceMark::GetMarkPosSingle` queries it twice, `CalcApproachRate` queries it
when calculating approach, and `GetMarkPosition` queries it when combining
marking and cover destinations. These four calls pass the opponent target ID,
not the marker ID. They are the only callers eligible for this adaptation.

The actual Mobile and PC marking consumers agree in bounded execution:
MARK_HARD suppresses the initial blend away from the marking destination,
while native longitudinal recovery progressively restores cover over the
6–15 metre separation interval. Native approach logic raises an intermediate
rate to at least 100; later situation logic and difficulty caps still run.
These observations support using the native tactic. They do not establish
full PC equivalence or identify a faulty native constant.

Native Mark54 follows a cached destination. Changing only its target after
the final team update leaves the old destination in place. Nomination instead
runs immediately before the final `DefenceMark::UpdateMarkPos`; the original
routine then computes its own geometry, memory and ability-based cadence.
Both the mark cache and action destination reach the player through native
Registry::Copy publication. No coordinates, speed, attributes or native
marking-memory records are overwritten by this adaptation.

## Policy and scope

This is project-authored nomination using native tactics, not a full AI port.
The shared local one-player route is eligible; human sides and P2 are excluded.
The v139 native selector must have admitted the current carrier's presser.
Exact open play, copied-team ownership and a low ball close to its owner are
required. Possession changes, restarts and protected native selection states
disable the added instruction.

- Below native level 400, secondary marking is unchanged. Levels 400, 500, 600
  nominate at most one, two, three distinct dangerous off-ball opponents.
- Candidates are active outfield opponents ahead of/near the ball in the
  defending half and within passing distance. Threat ordering favours those
  nearer the goal. Distances scale with the native pitch half-length, including
  Mini Soccer; own-goal direction is obtained through the native goal helper.
- A goal-side eligible teammate remains in the native cover/shape pipeline.
  With no such reserve, nomination is skipped.
- Only ordinary unassigned/base/cover/mark/delay-mark duties can be nominated.
  Primary pressure, Follow, supporting Press/Delay, Sand, tackles, interceptions,
  goalkeeper/wall duties and unknown special programs 36/43 are preserved in
  both read and write snapshots.
- Existing unique eligible marking pairs are retained. Duplicated targets and
  targets owned by a primary, reserved or protected actor are excluded before
  any changes. New pairs use nearby eligible actors, with a small preference
  for the previous pair to reduce switching.

Geometry queries use a stack-scoped target-to-actor map on the locked write
payload. Player queries use the latest map only when the published read
payload contains that exact unique pair with Mark54. Actor/target active
state, CPU ownership, outfield roles, special programs, primary/Follow and
current carrier are checked again. This prevents a newly computed mask from
tightening a different actor in an older published snapshot. A true native
instruction result is always retained, including outside the four callers.

The installer validates 41 complete native function bodies and 14 PLT entries
before any detour. HFA goal return and unchanged scheduling arguments are
covered by owned-input tests. No proprietary bytes or raw disassembly are
stored in the public tree.

## Verification and remaining acceptance

`test_com_shape_v140` executes the production policy across difficulty levels,
mirrored directions and pitch sizes; it covers exclusion gates, unique pairs,
unpublished writes, changed ownership, reserve preservation and rematch reset.
`test_com_mark_v140` executes actual setters, final marking update, copy
publication and ActionMark consumption using a controlled geometry boundary.
`test_com_mark_hard_v140` executes actual PC/Mobile marking consumers and the
bounded native approach branch with real difficulty caps. World observations
and peripheral rate producers are explicit test doubles, not match physics.
V139 pressure, ownership, native selector, installer and related mode
regressions remain applicable.

Final local verification passed 262 focused tests and 304 tests in the related
regression run (which includes those 262), with no skips. These runs use the
owned Mobile/PC inputs and exercise the production policy and guarded native
paths; they do not substitute for a full match on Switch.

The experimental Switch build completed with application version 2.1.0 and
build ID `9f9d20931e84f6ef0c3a0771a38072562ab87d88`. NRO SHA-256:
`7bbc53801021d0e9e95e9826b824bb6fac7f8d9ebfacb4b8d73a85036e7bd22a`.
All three ELF load segments, embedded icon/version, 272 source pins and nine
paired inputs were verified. Only the NRO changes from the v139 delivery;
the arena, intro and court audio are identical. The seven-member update ZIP
passed decompression and per-file hash checks. Public-tree audit passed for
1,750 files; the release receipt remains in ignored local build output.

Hardware playtesting is still required for balance: carry from midfield,
attempt passes to forwards and runs between defenders, switch possession,
repeat after halftime/rematch, and check Mini Soccer and local P2. The bounded
`COM marking: v140` journal reports level, carrier and nominated target bits;
it establishes a decision, not successful physical movement or interception.
Application version remains 2.1.0; scene revision is v140.

## v145 defensive response

The native team update can convert Press to Delay before it publishes the
decision. The v141 handoff only restored the primary Matchup. V145 lets the
primary start closing earlier above level 400. At 500 and 600, a nearby
outfield teammate can use the native Press action after the team update.
The support radius scales with pitch size. Support comes from the goal side
or flank and requires a separate goal-side player to keep their shape or
marking duty.

The supporting press requires an open-play CPU outfield actor with the
expected action in the published team snapshot and the same current carrier.
The bounded `COM support press` journal records the primary, support and
carrier IDs. Hardware playtesting is needed to assess the changed pressure
and defensive balance.
