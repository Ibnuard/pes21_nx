# Mini Soccer goal-kick placement — v131

Device feedback identified the shortened goalkeeper approach introduced in
v129 as visibly unnatural. The v131 change removes that standby hook and
moves the authoritative goal-kick ball destination forwards instead. The
original native standby, animation timing, hit displacement, foot selection
and contact interpolation all remain intact.

The destination is 7.25 metres inside the goal line on the existing compact
pitch. This is inside its 8.75-metre-deep penalty area. A synthetic six-metre
native approach therefore starts about 1.25 metres in front of the goal,
without shortening the motion. This intentional Mini-only placement is
outside the small painted goal area; ordinary 11v11 placement is unchanged.

## Boundary and scope

Both native `ai::GetRestartPos` overloads are wrapped at their guarded PLT
entries. Each wrapper calls its untouched native body first, then changes
only the returned X coordinate for goal kick (restart kind 3). Native goal
sign, half/side selection, lateral position and height are retained. Exact
compact field dimensions, sensible penalty/goal-area depths and finite
native destinations are required. Repeated application is idempotent.

`Judge::SetOutOfPlayTrans` consumes this returned vector and publishes it
through `JudgeOutOfPlay::SetRestartPoint`, which updates both the current
and original restart points. The normal engine flow then positions the
ball and goalkeeper together. The adapter does not modify shared field
dimensions or move a live actor or ball each frame.

The original goal-kick formation spacing and corner policy remain. Other
restart kinds and ordinary modes return the native destination unchanged.
Every patched entry and the publishing consumer/writer have exact native
fingerprint guards; a mismatch disables the experimental restart capability.

## Verification and limits

Host tests execute the actual C policy and wrappers. Optional bounded ARM64
tests use the compatible local library and synthetic state to execute:

- Native destination production, the actual judge publishing branch and
  both restart-record writes, with active and ordinary-mode controls.
- The phase/side overload across both sides and six phase values.
- Unmodified standby at both goals, both foot selections and angled
  approaches, proving equal approach displacement after translation.
- Native contact interpolation and the goal-kick Main contact block,
  proving the full approach still targets the advanced ball.
- Existing initial/running formation conversion, keeper preservation,
  admitted players and halftime direction handling.

These checks establish destination, ABI and contact contracts. They do not
replace Switch validation of every animation, camera and long/short kick.
No animation payloads or native disassembly are included in the repository.
