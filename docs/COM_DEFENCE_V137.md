# COM defensive pressure and FL26 cover, v137

Superseded by [v138](COM_DEFENCE_V138.md). Hardware review exposed unchanged
defending. V138 establishes that native TeamAI has separate Copy read/write
payloads: v137 incorrectly required their addresses to match. The original host
fixture used one payload and missed this defect. Its action52 post-pass also
failed to synchronize the native Matchup58 indicator. The following describes
the historical v137 implementation, not hardware acceptance.

V137 adds active pressure selection after the native team defence update and
ports the verified FL26 minimum cover distance. It applies to the shared local
one-player match route, including ordinary Exhibition, Cup, League, Master
League and Mini Soccer. It does not replace the PC executable's whole AI.

## Verified FL26 field

The owned PC `defenceCover.o` record has `minCoverDist = 2m`; the paired Mobile
record has `5m`. Both native text loaders bind this name to object offset
`0x88`. Mobile `DefenceCover::Create` allocates `0x90` bytes, and its binary
loader imports this exact field. The real `DefenceCover::Update` fetches
constant kind 186 at `0x6376f54` and uses this field in a geometric minimum
clamp at `0x6377204`. This establishes semantics and a live consumer, beyond
equal record sizes or suggestive names.

The adapter scopes `DefenceCover::Update` to the live, distinct AWAY CPU team
in ordinary open play. Its constant getter detour admits only kind 186 at
return address `0x6376f58`. It copies the complete object into the caller's
stack frame and replaces only the exact original 5m value with 2m. The
original object remains immutable. Thread-local scope is restored across
nested calls, including an ineligible human-team call. Native target geometry
and the remaining cover parameters remain responsible for the result.

`Constant::GetData` uses a global manager rather than its `this` argument;
copying the incoming Constant container would therefore have no effect.
Neither prediction-frame values nor the entire PC difficulty table are copied.
Their archive differences do not prove improved pressing. In particular, the
inspected PC Legend marking-reaction row adds five frames where Mobile's
compiled value is zero. See [the earlier comparison](FL26_GAMEPLAY_COMPARISON_V130.md).

## Pressure selection

The earlier v131 distance change moves a Delay target closer, but does not
require the native action selector to choose Press. V137 runs after
`TeamDefence::Update` and promotes one eligible, nearby defender to native
Press (52). It uses the native `TeamAIInfo::SetPlayerAction`, which updates
the team action and its dependent records; it never writes player movement,
teleports actors, generates human-pad input or raises attributes.

Eligible actions are Delay (51), Press (52) and Matchup (58). Marking,
interception, contact/tackle, fall and other special actions are retained.
The active MatchInfo entry flags exclude unused Mini actors and removed
players; the native role and cursor guards exclude keepers and human owners.
Ball ownership must identify a HOME player with the ball within three metres
and below 1.8m. Loose, aerial, invalid and restart observations do not admit
the policy.

The nearest eligible defender enters within a difficulty-dependent radius:
2.5m at level 0, interpolated to 8m at Legend (600). These radii are **project
tuning**, not claimed FL26 executable constants. An existing presser has a
two-metre release margin and a small distance tie allowance, limiting cursor
churn without preventing a clearly closer teammate from taking over.

The native player command builder can convert Press back to Delay. The
adapter retains Press only for this currently selected presser, after
rechecking team identity, ownership, carrier, open play, ball proximity and
range. Other defenders and all unadmitted calls receive the original result.
PlayerDefence, native animation selection, collision and tackling still run.
The small report counter records the first two new presser identities per
fixture. Bootstrap/rematch reset retires selection and both AI-object bindings.

## Native evidence and installation

The supported owned Mobile ELF is SHA-256
`a27939569d6013502873076b517e8bc0d9f63cabacd17d944d88a8b1dcc8d187`.
The owned FL26 dt18 digest remains
`18d1afe13b0bfe36183e8b37706ca9586c070bbff03d0692690c9193deb22a65`.
Its AMD64 executable is not an interchangeable ARM64 module. REA identified
the exact Mobile ELF but reported its deep native analysis provider missing;
the findings use local ELF/PE parsing, Capstone and bounded Unicorn execution.
Raw output and game records remain ignored under `local-debug/`.

The installer fingerprints 23 complete native bodies and ten PLT entries
before writing any hook. New native boundaries include:

| Routine | Body | Bytes | PLT |
| --- | --- | ---: | --- |
| TeamDefence::Update | `0x6372690` | 2240 | `0x381db70` |
| DefenceCover::Update | `0x6375634` | 11324 | `0x38c3790` |
| Constant::GetData | `0x7aedb2c` | 24 | `0x38d2880` |
| IsPressConvertToDelay | `0x641c1fc` | 2120 | `0x38089a0` |
| TeamAIInfo::SetPlayerAction | `0x6829224` | 84 | original body |

No retired pointer is dereferenced, no shared gameplay archive is changed,
and no online/native unarmed or genuine two-player session is opted in.

## Verification and limits

`tests/test_com_defence_v137.py` compiles the production policy with real
fixture lifecycle tests, checks all installer function/PLT mutations, executes
the native action setter and PlayerDefence consumer, and executes the actual
cover clamp for five candidate distances. Existing v130/v131 ownership,
difficulty, native input and distance tests remain applicable.

Host tests establish those contracts, not a complete match or a measured
defensive improvement on Switch. Acceptance should compare stationary and
moving ball carriers on several difficulties, possession changes, both halves,
corners/goal kicks, keeper situations, substitutions, rematch and P2 followed
by one-player. Compare `COM defence` and `COM difficulty` entries in
`scene-runtime.log`. The FL26-style cover value is verified; full PC pressure
arbitration and identical PC match balance remain unestablished.
