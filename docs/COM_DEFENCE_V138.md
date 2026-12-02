# COM copied-team admission and primary pressure, v138

Superseded by [v139 pressure nomination](COM_DEFENCE_V139.md). Hardware review
confirmed this build was installed at effective Legend 600 but still showed
passive COM. Its requirement for a pre-existing native primary also excluded
ordinary carriers without a marker assignment; v139 corrects that dependency.

V138 addresses the hardware report that v137 still defended passively and left
the COM indicator on a distant player. It corrects a native registry contract
missed by the previous host fixture, then coordinates the primary matchup and
pressing decision. It applies to the shared local one-player route used by
Exhibition, Cup, League, Master League and Mini Soccer.

## Why the previous policy was bypassed

`TeamAIInfo` is `common::Registry::Copy`, registered with type 1 and object
size `0xc144`. `SetComLevel` receives the mutable WriteLock payload.
`GlobalRegistry::GetTeamAIInfo` exposes the distinct ReadLock payload.
Commit copies the write payload into the read payload; it does not make their
addresses equal. V137 required that equality, so an ordinary copied team
failed the policy's admission guard. Its synthetic host fixture used the
same address for both roles and could not reveal this failure.

The current GlobalRegistry reference contains the owner block at
`0x2a70 + side*0x50` and caches its read payload at `0x2a80 + side*0x50`.
The owner block contains its kind at `+0`, read payload at `+8`, write payload
at `+0x18`, and copy callback at `+0x38`.

The new resolver checks both current owner blocks, type 1, nonnull distinct
payloads, the native getter's agreement with the read payload, and the
observed setter's agreement with the write payload. It rejects cross-team
aliases and retired bindings without dereferencing a saved retired address.
Player/role consumers inspect read data. Team updates and action changes use
the admitted write object passed by the engine. Bootstrap/rematch still
retires both observations. No read payload is edited to manufacture equality.

## Primary selection and movement

The native ordinary matchup selector scans marking assignments and chooses
the first active marker of the ball carrier. It does not compare positions
in that branch. The native COM indicator falls back to the first team action
58 (Matchup). V137 separately promoted another player to action 52 (Press),
leaving the native matchup and indicator on the original marker.

V138 hooks the native matchup selector after its original call. The sole
normal caller clears the previous primary before that call; a newly valid
primary/action 58 therefore establishes that native contact, kick and program
admission succeeded. Early exits are preserved.

Within admitted ground possession, the adapter selects the nearest eligible
active outfield defender to the carrier. Ordinary unassigned/base/cover/
delay/press/mark roles may take over. Sliding, tackle, Sand, offside trap,
goal cover, pass interception and other special assignments are excluded.
A small squared-distance tie margin retains a nearly equal previous choice;
a clearly closer teammate takes over immediately, in either pitch direction.

The full native clear/set methods reconcile stale Matchup roles and both
dependent action records. The adapter updates the native primary bookkeeping
at `+0x7c` and retains action 58 for the chosen actor. `+0x78` is loose-ball
Follow selection and remains untouched. Selection occurs before native Sand,
other-pressure, Surround and final marking passes. A final ordinary 51/52
normalization can be restored to 58 before commit; a special role takes priority.
Cover runs earlier and observes the coherent selection on its next cycle.

At the native player-command boundary, only the selected primary's ordinary
Delay 51 result can become Press 52. Its native Press-to-Delay conversion is
suppressed only after rechecking the published read selection, carrier,
ownership, active entry, ball proximity/height and difficulty range. Other
native results remain unchanged. A stationary carrier is eligible; no pad
input, velocity, position, player ability or animation is manufactured.

The pressure radius is project tuning: 3m at level 0 through 14m at Legend 600.
It is not claimed to be a PC constant. Outside it, the closest matchup can
still own the indicator while native movement/action choice remains in charge.
Loose/aerial balls, restarts, keepers, invalid fixture state, genuine P2 and
unarmed/online native routes do not admit this adaptation. The verified FL26
cover minimum 2m and existing scoped Delay-distance adaptation are retained.

## Actual FL26 executable comparison

The owned PC executable is SHA-256
`7c27ecb303b71331e36f9ccd8ac879f0f0d8c56c754bd4d0d2e9c8353464f847`.
The supported Mobile ELF remains
`a27939569d6013502873076b517e8bc0d9f63cabacd17d944d88a8b1dcc8d187`.
REA identified the Mobile artifact; its deep native provider was unavailable.
Further observations use local PE/ELF parsing, Capstone and bounded Unicorn
execution. Raw listings and extracted game records remain ignored.

The actual PC counterparts were mapped through call graphs and matching
object semantics, beyond the archive-only comparison in v130:

| Routine | PC RVA | Mobile address |
| --- | --- | --- |
| TeamDefence update | `0x535c60` | `0x6372690` |
| Primary matchup selector | `0x536210` | `0x63705c4` |
| GetMatchupAction | `0x6295a0` | `0x641a61c` |
| Press-to-Delay decision | `0x62af10` | `0x641c1fc` |
| Player command builder | `0x92a340` | `0x66bee44` |

PC uses the same first-marker ordinary selector and Matchup 58-to-Press 52
pipeline. Its actual compiled difficulty getter at `0xa603c0` reads a
34-row table at `0x2645a40`, separate from the previously inspected dt18 rows.
Executing the real PC and Mobile getters for all 238 row/public-level pairs
found 12 value differences at lower levels. All34 Legend values and row
headers agree. Importing that difficulty table alone would therefore make
no change to Legend's returned parameters.

These findings justify fixing the wrapper admission and coherent native
pressure pipeline. The closest-defender policy is a project adaptation,
not a claim to have transplanted the entire PC AI. Analyze's upstream marker
generation, all PC action/physics behavior and complete match equivalence
remain outside this bounded comparison.

## Installation and verification

Installation fingerprints 33 complete native bodies and 12 PLT entries before
writing any hook. New boundaries include the Copy registration/read/write/
commit/assignment routines, GlobalRegistry OpenRead, primary selector,
ClearPlayerActionInfo and GetMatchupAction. A mismatch installs no COM hooks.

The updated production C fixture uses separate read/write payloads and
mechanical publication. It checks no read mutation, selected-player handoff,
indicator roles, stale-role cleanup, stationary pressure, native early exits,
post-selection special actions, changing carrier, all seven difficulties,
both pitch directions, candidate/ownership guards and rematch/P2 retirement.

`test_com_copy_v138.py` executes complete pinned native Copy/assignment
routines and bounded OpenRead windows, plus the actual Mobile selector and
indicator. `test_fl26_defence_v138.py` executes the real PC/Mobile difficulty
getters for 238 pairs and four PC selector cases. Owned fixtures are optional
and clearly reported when absent; no proprietary instructions/data are stored
in these tests. Existing v130/v131/v137 native and cover regressions remain.

Host checks establish these contracts, not hardware acceptance or a complete
played match. Device acceptance must compare moving/stationary carriers,
closer-defender handoffs, both halves, possession changes, tackles, keeper and
set-piece situations, substitutions, rematch, and P2 followed by VS COM.
The bounded `COM defence` journal identifies the v138 installer and first
selected native/closest primary identities. App version remains 2.1.0; arena,
audio and paired proprietary runtime inputs are unchanged.
