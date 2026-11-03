# Master League Game Plan reopen review v126

The office editor could work once and fail on the next entry because the second
entry restores the career's saved current plan. The first entry has no current
plan to restore. This is distinct from a focus or modal state left open after
Save & Back.

## Reproduced restore failure

The native Master League roster importer fills the full appointment order with
roster indices, including reserves beyond the eighteen registered players.
The shared preset rekey validator incorrectly treated all forty appointment
bytes as registered MemberIds and rejected reserve values of eighteen or more.
The automatic current-plan restore therefore rejected a valid saved squad on
reopening. The same validation affected manual preset loads.

The shared v126 preset correction remaps the registered eighteen and player
duties by canonical identity, then retains the current native reserve tail.
It does not reuse reserve indices from an earlier native container. The native
settings return buffer is also corrected to its actual 56-byte ABI while the
serialized payload stays 52 bytes. The buffer defect is independently verified;
it is not needed to explain the reproduced reserve-tail rejection.

## Native admission and reopening

The office's automatic opening previously called the editor from Pad::Update
before SearchWindow had confirmed the newly loaded native squads. It now waits
for the same completed-record admission used by the pre-match hub, opens an
admitted squad once, and returns to the owning office after a rejected admission.
It does not prepare a second native squad while the first admission is pending.
The gate applies to the Master League and Manager office routes.

The existing begin/reset lifecycle clears input edges, pending actions, drag
state, picker state and live ownership. The repeated-entry regression exercises
those resets with deliberately stale state; no separate reset defect was found.

## Verification and limits

`test_master_gameplan_reopen_v126.py` runs the production career frontend, save
format, canonical preset bridge, restore transaction, admission and root-menu
handlers with modeled native scene containers. It performs three complete
office entries, including Save & Back, a reserve-to-bench change, starter order,
formation, tactic and captain restoration after native MemberIds change. All
four root actions remain accessible on each entry. Additional cases exercise a
failed save without losing the editor and a rejected native load followed by a
successful retry without damaging the stored current plan.

Using a realistic reserve tail instead of the old all-0xff fixture made all
three lifecycle cases fail on second opening before the shared preset fix.
They pass after the fix. `test_office_gameplan_admission_v126.py` separately
failed when Pad updated before native admission and passes with the new gate.
The four expanded tests pass together. The existing career frontend and native
adapter tests also pass (six related cases in the preceding focused run).

These are host lifecycle regressions with native container/load operations
modeled; they are not a recorded Switch session. Device acceptance should open
the same career's office Game Plan three times, edit each submenu, save, and
verify the formation, substitutes and takers on the next opening. No backend,
player database or career-save migration is required.
