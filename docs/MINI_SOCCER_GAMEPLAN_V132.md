# Mini Soccer Game Plan v132

Application version remains **2.1.0**. This revision implements the approved
paired Game Plan design using the existing renderer, fonts, portraits, bench
rows, controller helpers and panel dimensions. Mini Soccer is still gated by
`PES_MINI_SOCCER_EXPERIMENT` and the existing native/package capabilities.

## Interaction

- Each side has **one goalkeeper and six outfield players**, initially 2-3-1.
  Formation offers 2-3-1, 3-2-1, 2-2-2 and Reset Default.
- The four root actions are Substitute, Formation, **Tactic**, Positions.
  Tactic exposes the existing Attacking/Defensive plans. Mini Soccer has no
  offside rule or Offside Trap option.
  Other modes retain their Preset action, including the live-match lock.
- Root directions stay on the four action buttons until A enters a menu.
  The existing lower-right pointer and selection corners are rendered only
  in **Substitute**, on an actual field player or visible bench row. No
  pointer is rendered on the root buttons or editor option panels.
- Tap selection, hold-A drag, zone roles, scrolling and controller-profile
  mappings reuse the shared editor. P1/P2 state remains independent. B uses
  the existing Hub/Ready/Pause flow and publishes the native match plan.
- Mini Soccer has both VS COM and local 2 Player entries. The latter uses
  the existing controller applet and paired team selector. Cancelling that
  applet keeps the Mini Soccer 2 Player row focused.

## Native data contract

`mini_soccer_gameplan.h` defines seven logical formation positions. Native
formation slots **0, 2, 4, 6, 7, 8, 10** are admitted through the existing
member-to-actor permutation; actor stride remains eleven and allocation
remains twenty-two. Hidden actors do not receive entry flags. Native red-card
and injury exclusions still win; the four-player minimum is unchanged.

The first fixture load seeds both native attacking/defensive formations.
Subsequent editor opens retain the owning SquadData. The compact-pitch
handoff captures both edited formations per side and maps their depth/width
to the existing pitch, so native reflection no longer restores a fixed 2-2-1
shape over the user's edits. Pause/rematch admission resets retain this
handoff; a new Mini Soccer selection clears it. The existing full-roster
rematch snapshot retains native slot/member bindings.

Registered native substitutes (orders 11–17) are listed first. The four
inactive native starters follow as pre-match reserves, then unregistered
reserves. Before kickoff these can be reordered into the match bench or
swapped onto the field. During a match the native reservation API remains
authoritative: inactive native starters and unregistered reserves are locked.
This revision does not invent extra live substitutions or enable native
automatic substitutions, which remain disabled in Mini Soccer.

Before kickoff, captain/taker duties assigned to an inactive member fall
back to an admitted member; inactive overlap assignments are cleared. Valid
assignments are retained; automatic Offside Trap is cleared. Corner and goal-kick placement
buffers now accommodate six outfield players while preserving the existing
restart, fence and out/corner rules.

## No offside in Mini Soccer

The guarded PLT wrapper for `SetTmpdbMatchToRegistryMatchEnv` runs the original
fixture initializer, then clears **MatchEnv +0x6e/+0x6f** only while Mini Soccer
is active. These are the native offside enable flags for home and away, read
before candidate checks in `Judge::GetOffsidePlayerNo`. Ordinary matches run
the original initializer unchanged, restoring both flags. Fouls, cards, goals,
throw-ins and corners retain their native rules. There is no per-frame patch
or suppression of only the visual offside notice.

The initializer, candidate selector and judge are fingerprinted before any
admission hook is installed; its PLT slot is checked separately. An unknown
binary disables the experimental capability. Local Capstone inspection of
the compatible library established the writer, both reader gates, and the
fixture call through this PLT slot. REA's native providers were unavailable;
these are local static observations, not REA evidence or a played match.
The optional ARM64 tests execute the original initializer and complete judge
with explicit boundary stubs for unrelated settings and candidate physics.
They verify an otherwise eligible home/away player triggers a native award
outside Mini, and neither candidate checks nor awards occur inside Mini,
including a return to ordinary rules. Temporary raw analysis is removed once
the checks pass; only the concise findings above are retained publicly.

## Verification and delivery

Focused checks cover real production editor input with native container
stubs, P1/P2 isolation, drag direction, formation selection/reset, Tactic,
reopening, bench scrolling and duty identities. Optional bounded ARM64 probes
exercise seven-player admission, member permutations and native reflection
of edited home/away attacking/defensive plans, including pause/rematch resets.
These checks do not execute an entire Switch match.

The isolated build uses the same nine pinned runtime inputs as v131, pair
`e861c583ec78e9ae`. No database, OBB, CPK, arena geometry or texture changes
are required. The delivery bundles the rebuilt NRO with the unchanged v131
MiniSoccer entrance metadata, arena metadata and arena PAK for a consistent
installation over a complete FNX27 runtime.

Switch acceptance must still cover entering both Mini modes; seven players
on each side at kickoff; cursor visibility; field/bench substitutions and
bench reordering before kickoff; native substitutions, drag and Tactic in
Pause; set-piece takers; no offside on either side; rematch; and return to
ordinary Exhibition with offside restored. Build
and test receipts accompany the local delivery. No automatic Switch install
or hardware acceptance is claimed.

Local verification: **173 Mini Soccer tests passed**, plus **74 shared
regression tests and 11 subtests passed**. One hardware-log identity test was
skipped because its local Switch log is unavailable. The rendered two-panel
preview was inspected with one Playing Style row and no Offside Trap row.
