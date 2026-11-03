# Shared Game Plan review v124 / application 2.1.0

The user reported that reserves could no longer be moved in Exhibition, both
before kickoff and through Pause, then clarified that the reserve list would
not scroll. The report also included unreadable presets and set-piece duties
that did not match their Game Plan labels.

## Bench navigation and drag

The renderer already selects a seven-row window around bench focus. Its input
path, however, only sent an initial directional press; holding the analog stick
or D-pad did not advance the list. Bench navigation now repeats after a bounded
initial delay, stops at the ends during a hold, and retains the selected starter.
The existing per-player row window follows focus and a rail shows its position.

A held bench player can traverse the existing player cursor and be dropped onto
a starter. A short tap retains the ordinary selection flow. Confirming a bench
selection on the pitch no longer enters coordinate dragging and clears that
selection. B/disconnect cancel a carry without issuing a replacement. Native
live reservation rules, eligibility and substitution limits still apply.

## Preset load boundary

Manual swaps already rebuilt the selected native Match after late Training
data-sync writes. Preset loading bypassed that boundary and could reject its
first lineup change against unrelated raw Match records. The shared restore
now repairs/rebinds the Match before replacing players, without reloading or
resetting either edited SquadData. Career and Manager office editors retain
their separate persistence routes; live Pause cannot load a pre-match preset.

A native deep copy now encloses the complete preset restore. Failure during
any later replacement, settings remap or final publication restores the prior
squad, formation, tactics and duties instead of leaving a half-loaded lineup.
The identity checks continue to reject unrelated roster versions or players.

MemberId can change when a previously unregistered reserve enters the eighteen.
Saved order maps and duties must be rebound by player identity rather than
written back with obsolete member numbers. New snapshots record that mapping;
compatible older snapshots derive it from their native saved settings map.
See [the native role audit](GAMEPLAN_ROLE_BINDING_V124.md) for all six taker
fields, including the hidden second free-kick taker and penalty field.

## Scope and evidence

Exhibition, Cup, League, Master League matches and office plans use the shared
native editor and restore path. Online Manager plans also use the corrected
role mapping in the native bridge; their server draft rendering stays separate.
No backend or player-database update is required.

Host regressions exercise the actual raw-packet input handler, replacement,
Match publication, preset identity remap and rollback functions. Additional
tests execute selected functions from the locally supplied ARM64 library with
synthetic data under Unicorn. These are bounded native-function probes, not
execution of a complete match on a Switch. The REA session reported its Ghidra
provider unavailable; the native evidence uses local ELF/Capstone/Unicorn tools.
No proprietary instruction dumps are committed.

Before delivery, build with the same paired inputs as v123, verify NRO/ELF,
application version 2.1.0, source pins and archive read-back. Test the complete
device flow: scroll beyond the seventh bench row, carry a reserve to a starter,
save/load a preset after restarting, and compare assigned takers at each set
piece. Full hardware acceptance remains pending.
