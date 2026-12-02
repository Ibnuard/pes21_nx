# Mini Soccer player-count popup — v133

Match now has three entries in an experimental build: Exhibition, 2 Player,
and Mini Soccer 7V7. A on Mini Soccer opens **Number of Player** before any
native match setup or team selector is started. The number means human
players/controllers; each squad still has one goalkeeper and six outfield
players as introduced in v132.

## Controls and routing

- Every new popup starts at 1 Player (P1 vs COM).
- D-pad or left analog changes the value, clamped to 1–2. Left/up selects 1;
  right/down selects 2. Holding a direction cannot wrap past either endpoint.
- A Continue starts the existing Mini vs COM or local two-player route. Two
  players still require the existing controller connection gate before both
  players can select their teams.
- B closes only the popup and restores focus to the Mini Soccer tile. B wins
  over simultaneous A; a directional change cannot also confirm in that tick.
- The opening A is consumed. No second handoff can be queued while the first
  is pending, including after the game-thread bridge takes the queued action.
- Cancelling the controller applet returns to the popup at 2 Players, with
  Mini runtime admission cleared. A can retry, or the user can choose 1.
- A missing/unsupported Mini package reports the existing error inside the
  popup, retaining the selected count. Successful entry clears the modal.

Standard builds continue to expose only Exhibition and 2 Player. Their
existing native routes are unchanged. This revision does not change seven
player admission, Game Plan, offside rules, arena assets, or save formats.

## Presentation and preview

The production `frontdoor_overlay.inc` renderer uses the existing Flat
Matchday white panel, navy header, blue/red strips, icon atlas, count arrows,
and Switch helper sprites. P1 vs COM/P2 previews the selected ownership.
There is exactly one A Continue button inside the popup; B and directional
helpers stay in the footer. Rendering reads a bounded state snapshot and
does not perform controller or match setup.

Generate the actual C renderer's host preview with:

```powershell
python tools/preview_frontdoor.py local-debug/mini-soccer-v133/preview
```

Frames `06b-mini-players-one` and `06c-mini-players-two` show both choices.
Additional frames exercise 1080p, package errors and a pending handoff.
The preview uses synthetic state, not a captured Switch session.

## Verification

`test_mini_soccer_frontend.py` drives the real frontend with D-pad/analog,
held/mixed buttons, both endpoints, cancel/retry, errors and ordinary modes.
Its bounded native bridge harness checks both experimental/standard builds,
single-player routing, the controller gate, cancellation cleanup and retry.
`test_frontdoor_visuals.py` checks all 70 preview frames for screen/VBO/draw
budgets, arrow states, a single A prompt and footer placement at 720p/1080p.

The isolated v133 build retains app version 2.1.0 and runtime pair
`e861c583ec78e9ae`. Only the NRO needs replacing over v132; the three Mini
arena files remain identical. Hardware acceptance still needs a Switch check
of 1 Player, 2 Players with the connection applet, applet cancellation, and
normal team selection/kickoff. Host rendering and stubs do not certify those
full native sessions.

Local verification passed **34 tests and 358 subtests** across frontend input,
controller handoff, production rendering and shared frontend/Game Plan checks.
Both player-count previews were rendered and visually inspected. Public-tree
and whitespace checks also passed.

Three missing local build inputs were recovered with their exact v132 SHA-256
pins: the badge atlas and project-authored commentary metadata from the prior
project ELF, and the matching full-loose manifest from a local delivery. They
now live under ignored `local-inputs/build-pair-e861c583ec78e9ae/`; the manifest
uses `LooseCpk/manifest.txt` so preflight does not confuse the canonical source
OBB with a prepared runtime's dummy OBB. No game libraries, audio or OBBs were
duplicated for this recovery.
