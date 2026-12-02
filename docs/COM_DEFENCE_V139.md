# All-position pressure nomination, v139

V139 follows a hardware report that Legend COM still watched nearby carriers,
often with its indicator farther away. The user also clarified that forwards
and midfielders must press when the user's defenders have possession.

## Evidence and the v138 gap

The supplied v138 journal identifies the delivered ELF build, successful COM
hook installation, configured level 6 and effective native level 600. It also
contains two admitted primary selections and the cover/Delay adaptations.
This rules out an entirely inactive installer or a level-zero cost penalty in
that session. Its first-two-selection limit cannot describe every later frame.

The complete native `TeamDefence::UpdateMatchUpPlayer` has an ordinary branch
which selects the first active marker of the current carrier. With a valid
opposing carrier, open play, no protected animation and no marker assignment,
it reaches that branch but leaves primary `255`. V138 interpreted the absence
of a new primary/action 58 as an animation/program exclusion, so it could not
nominate a nearby forward or midfielder in this otherwise eligible case.
The existing candidate whitelist itself did not restrict selection to backs.

## Change

Before the original selector, choose the closest eligible active outfield COM
actor using the existing distance and small tie margin. This covers forward,
wing, midfield and defensive roles, in either pitch direction.

On the currently locked native write payload, save all eleven marking targets
at `TeamAIInfo + 0x558`, temporarily nominate the chosen actor as the carrier's
marker, and clear competing nominations for that carrier. Call the original
selector exactly once, then restore all eleven original assignments. Its
native animation, possession, keeper-distance, transition and program gates
still run. Adopt the pressure selection only when native selected the nominated
identity and assigned Matchup 58. A refusal or a different scripted selection
is preserved. Native clear/set methods reconcile stale Matchup action records.

Native protection exits can leave the previous primary/action unchanged. A
private `UINT32_MAX` sentinel in the locked write primary field distinguishes
a fresh selection from that retained state. The pinned selector only reads
this field after its own initialization in the scripted branch. Restore the
previous identity when untouched; preserve an explicitly written invalid 255
or different scripted identity. Never admit pressing just because the prior
frame selected the same player.

The selector only reads this marking array. It has no commit/unlock call and
does not publish the temporary targets. Later marking, cover and supporting
pressure passes receive the original assignments. The published read payload
is never changed by nomination.

The selected actor retains the existing native Matchup-to-Press command path,
scoped Press-to-Delay policy and difficulty radius (3m to 14m). Other players
retain the native cover, marking and supporting-pressure behavior. V139 does
not send every player toward the ball or modify player attributes.

## Movement and FL26 comparison

Actual Mobile `ActionPress::Exec` refreshes its target from the current valid
carrier on each execution before forwarding to `ActionMove`. The equivalent
FL26 PC routine does the same. This path does not consume the temporary or
previous marking target. Ordinary native command admission also immediately
allows an update when desired Matchup 58 differs from current Delay 51.

The inspected PC and Mobile close-range Press speed thresholds agree. No new
distance or speed constant was justified by that comparison. This revision
repairs nomination in the shared local one-player pipeline; it is not a full
port of FL26's AI or evidence of identical complete-match behavior.

## Verification and journal

- Production C regressions exercise unmarked carriers, all twelve nonzero
  role values, forward-to-midfielder handoff, both pitch directions, marking
  restoration, refused/scripted selection, stale roles, no-CursorData CPU,
  publication, rematch, keeper/protected actions and P2 exclusion.
- `test_com_selection_v139.py` executes the complete pinned native selector,
  native world accessors and actual dribble/trap/kick classification bodies.
  It covers no-marker and distant-marker nomination, native protection and
  release gates, and a distinct unchanged published read snapshot.
  Protection cases run with both an empty primary and a retained Matchup from
  the previous frame; a fresh same-player selection is checked separately.
- `test_com_press_v139.py` executes actual Mobile and PC target/Press routines
  for all 22 carrier IDs and the ordinary Mobile command-transition window.
  Owner observations and downstream movement are environment stubs; no full
  match physics is simulated.
- Existing copy, installer, ownership and cover tests remain applicable.

The installer still validates all 33 native bodies and 12 PLT entries before
changing any hook. Tests read optional owned inputs at runtime; no game bytes
or raw decompiler output are embedded in the public tree.

CPU indicators need not have a `CursorData` record. V138's admission logger
silently omitted that case. The updated logger includes the selected CPU with
`cursor=0`. Bounded `COM pressure chain` snapshots report nomination, unmarked,
native selection and command counts every 300 nominations, at most twelve per
fixture and within the existing session journal limit. `commands` counts only
calls admitted by `should_press`; `press` counts those returning action 52. These are
decision counters, not a claim that final movement or collision occurred.

Hardware acceptance remains necessary: test a stationary and moving HOME back
near an opposing forward, pass across the back line, advance through midfield,
change possession, and repeat after halftime/rematch. Also check native tackles,
keepers, restarts and P2. App version remains 2.1.0; scene revision is v139.

Local release verification passed: 84 focused tests and 126 tests in the
related regression run, with no skips; public-tree audit checked 1,745 files.
The normal paired WSL build produced ELF build ID
`420e7e578b0c57ddced2fd0aa654392d471167c8`. All three NRO load segments match
the ELF; embedded version/icon, staged source hashes and ZIP members were
verified. Only the NRO differs from the v138 delivery's runtime files.
