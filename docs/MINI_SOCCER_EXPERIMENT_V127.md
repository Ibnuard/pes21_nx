# Mini Soccer 6v6 — experimental native prototype

This opt-in prototype implements the Mini Soccer concept in
[MINI-GAME.md](MINI-GAME.md). It uses the existing offline Exhibition
selection and match flow. It does not require a backend or database change.

## Scope

- Match menu: **Mini Soccer 6v6**, offline P1 vs COM.
- Six admitted native actors per side: the club's actual goalkeeper and five
  outfield players in a fixed 2–2–1 shape. The engine retains its normal actor
  allocation and member identity tables.
- A centered pitch with half the original area. Both horizontal axes scale by
  `sqrt(0.5)`: approximately **74.33 × 48.17 m** from 105.12 × 68.12 m.
  This first experiment preserves the original orientation, rather than
  rotating play onto one physical half of the stadium.
- Goal width and horizontal geometry scale with the pitch; vertical
  measurements remain native. FieldInfo, physical goal matrices, visual
  pitch/goals, net contacts/vertices and camera pitch queries are adapted
  together.
- Fixed lineup in this first slice. Game Plan actions in the hub, Pause and
  interval menus open **6V6 Rules** instead of the eleven-player editor.
  Automatic substitutions are disabled for both user-coach and COM teams.
  Native match laws and the existing match-settings menu otherwise remain.
- Minimum four admitted players per side, replacing the native seven-player
  threshold only for this experiment.

## Isolation and failure handling

`PES_MINI_SOCCER_EXPERIMENT` defaults to `0`. The normal build does not offer
the mode or install its native hooks. The PowerShell build switch is
`-MiniSoccerExperiment` and contributes to the build identity.

Both player and pitch ABI checks must pass before selection can start the
mode. The adapters check exact supported function/PLT fingerprints before
patching. Unknown runtime versions leave the mode unavailable.

Mode selection, cancellation, ordinary Exhibition/2 Player, competition
fixtures and return to the main menu own the mode lifetime. Rematch retains
the selected mode, while a new native bootstrap retires the previous player
map and geometry readiness. Existing weak actor references keep transforms
idempotent and allow restoration on an ordinary match.

Geometry readiness may still be pending before Kick Off because native setup
continues during loading. Pending is not treated as failure. A confirmed
missing/unsupported actor, field or goal setup stops the experimental run
with an explicit error and **A to exit**. Safe mid-load native cancellation
has not been established, so this case does not attempt an improvised jump
back to the hub. Details go to `scene-runtime.log`.

## Native evidence and validation boundary

The local legally supplied runtime used for ABI checks has SHA-256
`a27939569d6013502873076b517e8bc0d9f63cabacd17d944d88a8b1dcc8d187`.
Raw native evidence remains in ignored local diagnostic storage; the public
files contain only project-authored adapters, symbol names, fingerprints and
tests.

The player adapter maps formation slots through member identity before
applying admission, rather than assuming the goalkeeper occupies a fixed
actor number. Native plan import can permute those numbers. The full native
eleven-slot stride is retained, including for away-team lookup.
Details and the bounded native probes are in
[MINI-SOCCER-NATIVE-PLAYERS.md](MINI-SOCCER-NATIVE-PLAYERS.md).

Tests execute bounded original ARM64 routines where local fixtures are
available, compare ordinary-mode behavior, exercise admission and goalkeeper
mapping, and check geometry transforms and scene restoration. Frontend tests
cover mode dispatch, capability failure, modal input ownership, and rendering
the additional menu row within the existing buffers. They do not run an
entire Switch match.

Switch acceptance is still required for a complete match: twelve visible
players, kickoff, goals at both ends, posts/nets, corners, throw-ins, fouls,
keeper positioning, Pause, halftime, rematch and an ordinary 11v11 match
after leaving the experiment. AI balance and camera comfort are experimental.

## Prepared Switch build

- Application and Credits version: **2.1.0**; online protocol remains
  `fnx-online-v126` because this experiment is offline.
- Build ID: `6621fff4c643663d9b4cb6db8d1784e38640220d`.
- NRO SHA-256:
  `a46565a4d799666c863dcecf9443544db2c60bff0bf442cc347517ff8b67f90d`.
- 63 focused tests passed across admission, geometry, frontend, rendering,
  result/exit flow, rematch, prematch controls and stadium integration.
- The experimental NRO's load segments match its ELF, the embedded icon and
  version were verified, and the ZIP was checked against the source NRO.
- Public-tree audit passed for 1,625 files. Native fixtures and build outputs
  remain outside the public tree.

The local experimental delivery replaces only `switch/pes21_nx/pes21_nx.nro`
on the complete v125/v126 runtime pair `e861c583ec78e9ae`. It includes the
existing v126 fixes. Keep the ordinary v126 NRO for returning to the main
build. No OBB, CPK, PAK, player database, save or backend migration is needed.
