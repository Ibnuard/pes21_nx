# COM defensive admission and FL26 distance experiment, v131

The review of v130 on hardware still reported a passive selected COM defender,
including on Legend, after the v130 ownership fix. V131 adds a guard before
native player input is constructed, records the selected defender's actual
input/action route, and trials a smaller native defensive stand-off distance
derived from the user's FL26 data. It does not replace the gameplay archive,
copy PC executable code, raise player attributes, or claim that Switch play
testing has established a cure.

## Native evidence

The compatible Mobile library is SHA-256
`a27939569d6013502873076b517e8bc0d9f63cabacd17d944d88a8b1dcc8d187`.
REA's native Ghidra/IDA providers remained unavailable. This audit used bounded
ELF reads, Capstone inspection and small Unicorn executions. No raw disassembly
or proprietary payload is part of the public change.

`Player::Main` constructs `InputAIData` at player object `+0xab68`. During
ordinary in-play movement, the selected cursor's CPU flag controls whether
input `+0x28` receives a manual `PadCommand*` or remains null for an outfield
COM player. This happens before the later player action dispatcher. Native
`ChangeCpu(true)` must therefore be applied before this construction when a
local opponent cursor has reverted to manual ownership. Repairing only inside
`CommandPlayer::SetCursorPlayer` does not cover a player whose command-player
callback was never scheduled.

`Player::UpdatePlayerActionKind` treats a non-null pad command as a manual
action route, even when the selected cursor already has its CPU flag. That
route calls `PlayerAI::Clear`; the normal null-pad route calls
`PlayerAI::Update`. The native oracle executes both functions and confirms:

- A selected manual cursor produces a non-null input command.
- The full native CPU transition preserves the selected player number and
  causes the next `Player::Main` invocation to produce a null command.
- CPU flag 0 or 1 with a non-null command reaches `PlayerAI::Clear` in the
  tested ordinary action fixture; a null command reaches the AI update.

This is a proven routing hazard, not proof that a late cursor transition is
the remaining hardware symptom. The new diagnostics distinguish that hazard
from a correctly admitted COM that chooses a conservative native action.

`PlayerAI::Update` still dispatches offence or defence using TeamAIInfo byte
`+0x255`. That byte is an offence-state flag, not CPU ownership. The player
object's `+0xc5ee` flag gates initialized AI execution; this audit did not find
evidence that forcibly changing it is appropriate. Both remain untouched.

## Why this is a distance adaptation, not a raw difficulty-table port

The FL26 input and Mobile archive provenance are recorded in
[the v130 data comparison](FL26_GAMEPLAY_COMPARISON_V130.md). The inspected
PC `matchup.o` record sets both `pressDist` and `pressContinueDist` to half
their Mobile values: `1 -> 0.5` and `3.5 -> 1.75` respectively.

Blindly copying those records would not establish the intended effect.
The inspected `GetMatchupAction` implementation uses compiled decision values
rather than its constant argument. Native `ComLevel::GetDataValue` and
`GetDataBool` similarly use a compiled 34-row table. The supplied archive's
`cpuLevel.o` is not an interchangeable pointer to that compiled table.

Moreover, relevant PC difficulty rows are not uniformly more aggressive.
At Legend, the inspected PC marking-reaction row adds five frames where the
compiled Mobile value is zero; its marking and stand-off offsets are also
slightly positive where Mobile's are zero. Copying them cannot honestly be
described as removing defensive delay. No CPU rows, offence values, player
attributes, press decision switches or archive files are replaced.

The trial instead multiplies the already calculated native delay distance by
`0.5`, only when `GetDelayPoint` was called from either of the two verified
calls inside `ActionDelay::UpdateMovePoint`. It preserves native difficulty
interpolation and the preceding tactical calculation, the selected target,
direction and final geometry. This is a project-authored adaptation of the
verified PC distance ratio, not execution of the PC algorithm.

Native cut kinds 0 and 1 replace the supplied distance with a fixed distance;
the trial leaves those paths alone. Only kinds 2 and 3 are eligible. Positive
finite inputs from 0.5 through 32 metres are scaled; invalid, tiny or extreme
inputs pass through. The native function can still apply its own surrounding
player override and final interception constraints. It remains responsible
for calculating the result; there is no direct actor movement or teleport.

The native geometry oracle executes `GetDelayPoint`, its direction helper and
`Vector3::AddXZ`. With a carrier at longitudinal coordinate +10, a four-metre
cushion produces a target at +6 and a two-metre cushion produces +8. Reversing
the attack direction produces the corresponding -6/-8 targets. Both eligible
cut kinds pass. This proves that the adapted input can bring the native
defensive target closer; it does not prove a subsequent tackle or better match
balance on the Switch.

## Runtime boundaries

The v130 protections remain, including ambiguous HOME/AWAY pointer rejection
regardless of setter ordering. New work requires all of these observations:

- Local wrapper match settings are armed, native pad mode is active, and
  two-player mode is off.
- The player number is a native away player in `[11,21]`, its native role is
  not goalkeeper, and the away AI is defending.
- Both native `SetComLevel` observations exist, are distinct, and agree with
  the current global registry's HOME/AWAY objects.
- MatchInfo's situation is exactly ordinary open play (`1`). The broader
  `IsInplayMoveSituation` also accepts a restart sub-state and is deliberately
  not used to admit this adaptation.
- Any selected cursor belongs to the away side, refers to the same player,
  and is not a coach cursor.

The pre-main guard repairs ownership only within these limits. The distance
trial additionally requires a selected cursor to be CPU, a native stored
difficulty in `[0,600]`, no active budget penalty, and one of the exact two
caller return addresses. Non-selected away defenders are eligible when the
same current AI ownership and open-play conditions are established.

Human control, genuine P2, keepers, set pieces, offence, unarmed/online native
flows, other delay-point callers, and invalid or ambiguous observations retain
their original function calls and arguments. Rematch/bootstrap reset retires
both bound AI objects and diagnostic counters. There is no change to backend
match simulation.

## Installer and ABI

The existing `install_com_defence` entry point installs the adapter; no new
root integration API is required. New detours are PLT-only, leaving original
exported bodies callable. Installation requires all previous and new function
and PLT fingerprints to match before any new writes occur.

| Native function | Address | Bytes | FNV-1a |
| --- | ---: | ---: | ---: |
| GlobalRegistry::GetTeamAIInfo | `0x67e58a0` | 36 | `29ba246c` |
| CursorInfo::GetCursorNo(PlayerNo) | `0x62049bc` | 496 | `46f740d3` |
| Player::Main | `0x66ba034` | 4084 | `b74bf1d2` |
| Player::UpdatePlayerActionKind | `0x66bf954` | 2996 | `568f4a1c` |
| ai::GetDelayPoint | `0x6415cf0` | 1828 | `e20dec49` |
| ActionDelay::UpdateMovePoint | `0x6711448` | 4256 | `8d1d9614` |

The delay PLT is `0x386f5c0`; eligible native return addresses are
`0x6711c24` and `0x6711dd4`. The test decodes the actual preceding BLs and checks
that both target that PLT. The whole caller body is fingerprinted as well.

`GetDelayPoint` returns a 29-byte value rounded to 32 bytes with four-byte
alignment. The wrapper represents it as eight integer words, so AAPCS64 uses
the indirect result pointer in `x8`, never an HFA float return. A dedicated
test cross-compiles the actual C wrapper into a tiny AArch64 object and runs
it under Unicorn. It verifies that the original LR reaches the caller filter,
all four integer arguments survive, only the distance float changes, the
original `x8` result address is preserved, and all 32 result bytes return.

## Verification and hardware follow-up

Completed focused command:

```text
python -m pytest tests/test_com_defence_v130.py tests/test_com_defence_v131.py -q -p no:faulthandler
27 passed
```

The v131 file contains 13 checks, including the bounded native admission and
geometry oracles, actual compiled wrapper ABI, installer/callsite pins,
runtime exclusion guards, all native difficulty values from 0 through 600,
input distance boundaries, rematch state retirement and throttled logging.
Two optional local 48-byte named-record fixtures pin the inspected PC/Mobile
distance ratio; missing fixtures are reported as unavailable rather than
copied into the repository. No Switch build or commit was produced by this
subsystem task.

On hardware, the remaining acceptance check is a controlled 1P match on
Legend against a ball carrier who stops or moves slowly near the selected
defender, repeated after halftime/rematch and compared with lower settings.
The scene log emits at most 12 changing selected-defender observations per
fixture under `COM admission`, including CPU flag, pad presence, native action,
configured level and effective level. `pad=0 cpu=1` distinguishes valid AI
admission from stale manual input. Up to two `FL26 distance trial` messages
confirm that the eligible native path was exercised. The existing ownership
and difficulty logs retain their separate cap. Hardware outcomes must be
reported separately from these synthetic native checks.
