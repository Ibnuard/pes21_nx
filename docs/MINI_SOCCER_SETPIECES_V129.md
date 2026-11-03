# Mini Soccer goal-kick preparation (v129)

The v128 corner shape remains unchanged. This revision addresses a
goalkeeper preparing a goal kick inside or behind the net, and the excessively
deep defending block visible during goal-kick preparation. It applies only to
the experimental 6v6 mode with the validated 55.7483 × 48.1681 m field.
It also corrects the shared initial corner/goal-kick boundary's orientation
when a team attacks in the negative world direction.

## Native evidence and scope

The compatible library is the same legally supplied local runtime identified
in `MINI_SOCCER_SETPIECES_V128.md`. All raw evidence stays under ignored
`local-debug/mini-soccer-v129/setpieces/`.

`GoalKickStandby::GetStartTrans` obtains the long goal-kick animation's contact
displacement, mirrors it for the preferred foot, negates its horizontal
components, and passes that displacement to `Restart::CalcStartTrans`. The
latter rotates it by the restart direction and adds the ball position. It has
no field-size or goal-line constraint. Meanwhile the compact goal-area depth
is about 2.917 m, rather than the original 5.5 m. A full-size motion displacement
can therefore put the preparation anchor behind the compact goal line.

The actual contact correction is a separate native contract.
`GoalKick::Main` obtains `GetHitFrameRootPos` from the ball position, then passes
that root target, the player's current position, remaining frames and native
movement vectors to `AdjustTransXZ::SetSmoothSpeed`. It does not assume that
the preparation anchor remains at the original full-length run-up distance.
The wrapper retains these functions and their animation/contact scheduling.

`TeamFormation::AdjustGoalkick` blends outfield X destinations toward an
absolute value from `constant::BasePosition + 0x1c4`; that X term is independent
of field length. Its Z term uses the field width. The short-goal-kick branch
also includes fixed metre offsets. Consequently scaling the central field
does not, by itself, scale the entire restart formation.

There are two different coordinate boundaries. Running `AdjustGoalkick` and
`AdjustCornerkick` operate on attack-local destinations. The enclosing
`AdjustBasePositionInplay` then loads the signed attack direction at
`TeamAIInfo + 0x254`, multiplies the computed destinations, and stores the
result in `FormationInfo + 0x3ba4 + kind * 0x84`. The later
`AdjustSetPlayPosition` callback therefore sees **world** destinations. The
v128 initial override treated both callbacks alike; this revision explicitly
converts only its changed outfield targets at the later boundary. Keeper,
taker and excluded slots retain their original world coordinates.

The open-play defence chain was inspected separately. It includes adaptive
zone management, opponent tracking, player positions and marking adjustments.
No isolated, proven size-contract error was established there. This change
does **not** replace or constrain open-play defensive decisions. The supplied
screenshots establish the restart symptom; continued deep defending after a
restart needs a separate runtime observation.

## Changes

- Replace the bounded 156-byte standby transformation with its equivalent
  calls to the three untouched native helpers. Ordinary modes retain the
  native calculation and return value.
- For an admitted, real goalkeeper on the restart-owning side, during a goal
  kick only, shorten a run-up that would cross the own goal line. The new
  anchor is 0.85 m inside the line. Shortening follows the existing horizontal
  approach ray; it preserves the ball, height and facing angle. Already-safe
  run-ups are unchanged. Current attack direction handles both ends and halves.
- Do not require a cached taker assignment at this early transformation:
  native preparation can ask for the keeper anchor before final assignment.
  Player identity, goalkeeper role, admission, owner, restart, phase and field
  dimensions are all independently checked.
- Supply compact goal-kick destinations at the initial destination boundary
  and the native long/short AI-adjustment boundary. The attacking side has
  two short outlets, two midfield supports and a forward outlet. The defending
  side has its back pair around midfield with a staggered pressing block.
- Preserve the actual goalkeeper, taker and excluded/dismissed slots. Keep
  native 11-slot arrays and role ordering; never assume slot zero is the keeper.
- Keep the corner shape, other restarts, ball placement, rules and ordinary
  modes unchanged. Correct the initial corner orientation together with the
  new goal-kick orientation. There is no per-frame actor-position write or
  ball teleport.

The installer remains `mini_soccer_setpieces_install`. No new root integration
API or persistent per-fixture state is required. Its existing capability bit
stays unavailable until **all** old and new fingerprints pass, before any
hook is installed.

## Pinned native boundaries

These addresses are for the supported local library, not general offsets for
other game versions. The source checks full function hashes before use.

| Boundary | Address | Size | FNV-1a |
| --- | --- | ---: | --- |
| `AdjustGoalkick` | `0x63e7440` | 732 | `fcf662f5` |
| Goal-kick PLT | `0x388f650` | 16 | `d550ca74` |
| `GoalKickStandby::GetStartTrans` | `0x657bb1c` | 156 | `e2258e38` |
| `AnimePlayer::GetAbility` | `0x645dda8` | 72 | `8eb315ac` |
| `AnimePlayer::GetHitTransWorld` | `0x645eff0` | 144 | `8a61b99d` |
| `Restart::CalcStartTrans` | `0x65cdad0` | 256 | `c0fa5344` |
| `AnimePlayer::GetPlayerNo` | `0x646cbd4` | 12 | `0a71cbb5` |
| `GoalKick::Main` | `0x657c048` | 2904 | `46168074` |
| `AnimePlayer::GetHitFrameRootPos` | `0x645ee2c` | 272 | `388ba741` |
| `AdjustTransXZ::SetSmoothSpeed` | `0x7b186fc` | 588 | `0516f691` |
| `AdjustTransXZ::DerivedUpdate` | `0x7b1903c` | 1772 | `2dd8ea02` |
| `TeamFormation::AdjustBasePositionInplay` | `0x63ef058` | 16120 | `8e8d7093` |

`GetPlayerNo` proves the identity byte at `AnimePlayer + 0x22f0` used by the
guard. The inherited v128 fingerprints also pin formation, registry, phase,
restart, admission and coordinate-system assumptions.

## Verification and limits

Focused tests are in `tests/test_mini_soccer_goalkicks.py`, together with the
corner cases in `tests/test_mini_soccer_setpieces.py`. Host cases cover
both ends/halves, current role identity, stale taker assignment, red cards,
invalid input, safe run-ups, ordinary modes, and identical initial/running
destinations.

Optional probes execute bounded actual ARM64 standby, transformation,
goal-kick contact calculation, interpolation and formation code from the
user-supplied library. The motion samples and tactic constants are synthetic
inputs, not extracted animation assets. The probes establish the calculation
and contact-adjustment contract, not the visual continuity of every motion.

Hardware verification must still check long and short goal kicks, both teams,
both halves, player-to-ball contact and the following open-play transition.
In particular, the native late contact correction is retained; frame-by-frame
visual smoothness before that correction cannot be established by the bounded
host probes. No claim is made that general open-play defensive depth has been
changed or fully resolved.

Verified locally:

```powershell
python -m pytest tests/test_mini_soccer_setpieces.py tests/test_mini_soccer_goalkicks.py -q -p no:faulthandler
```

**52 passed**, including actual native standby, contact, formation and the
final direction/store-loop probes for both sides and both halves. The optional
native tests require the supported local library and Unicorn; ordinary host
tests do not redistribute either game code or motion data.

The contact probe also documents an existing native interpolation residual.
`SetSmoothSpeed` uses `(N - 1) / 2` for the triangular velocity-blend sum.
`DerivedUpdate` samples that blend at `k / (N - 1)`. For even `N`, the midpoint
falls between samples, giving an endpoint residual in each horizontal axis of
`-(first_velocity - last_velocity) * (alpha - 0.5) / (2 * (N - 1))`;
for odd `N` the residual is zero, apart from float rounding. Both original
long-run-up controls and shortened anchors match this formula. The synthetic
8-frame probe has a maximum existing residual of about 1.965 mm; the 30-frame
probe is below 0.475 mm. Assertions retain a 0.02 mm float allowance around the
calculated result rather than hiding the difference with a larger arbitrary
tolerance. The actual native Main contact block and its 15-frame interpolation
reach the same ball-contact root from the shortened start.
