# Mini Soccer v129 review

This revision follows the v128 Switch review. The 6v6 admission, 55.7483 ×
48.1681 m field and stock Mini entrance remain paired with the new arena.

- The arena has vegetation, paths, planters, low terrain and three community
  sports buildings around all four sides. Its single static mesh has 20,468
  triangles and 16 materials. Low corner, goal and entrance previews were
  inspected, and the cooked mesh matches every source material's position set
  within 1 mm. This is a simple outdoor venue without spectator stands.
- Mini hides the native `frame`, `light_ad` and `mobile_bill_myclub` meshes as
  well as the already-hidden stadium shell and crowd. The named native assets
  were inspected independently; `mobile_billbody_bsm` is a texture, not another
  actor. Ordinary stadium loading restores the decorative actors. Pitch,
  goals and flags remain available; material overrides on the carrier are
  emptied without assuming a fixed material count.
- Crowd is muted through `OptVol_Crowd` alone. Native option 3 also changes
  stadium music, stadium announcements and field effects, explaining why the
  old CHANT toggle silenced ball sounds. The ordinary CHANT control also gains
  this correction. Mini hides CHANT from General settings, keeps commentary
  independently selectable, and restores the ordinary crowd preference on exit.
- Referee visuals are hidden in Mini. Native decisions, stoppages and whistle
  commands are retained. The optional follower is inactive in this mode.
- The camera setting exposes only native Dynamic Wide. Mini cannot overwrite
  the player's saved ordinary camera preference.
- Goal-kick preparation shortens an overflowing goalkeeper run-up and gives
  both sides compact restart destinations. The actual native contact correction
  remains in charge. General adaptive open-play defence is unchanged: no
  separate size-contract defect was established in that decision chain.
- The ball rebounds off the physical perimeter while native out, throw-in,
  corner and goal-kick rules continue to use the pitch lines, as requested.

## Fence contract

The parametric fence is 4.5 m beyond each pitch edge and 3.2 m high. Its centred
4 m access opening is on source -Y, which becomes UE +Y / FOX +Z. The mesh
generator and the runtime share these dimensions. A sphere sweep prevents fast
shots tunnelling through the panels. Finite wall extents, the access opening,
both panel faces, simultaneous corner contacts and flight above the fence are
handled; a bounce loses energy rather than accelerating the ball.

The hook runs after native `Ball::ExecAfterCollision`, then uses native
`SetPosWithSpeed` only for a real fence contact. It retains spin and native
last-touch/rule data. That setter marks the ball's predictions dirty; the
existing `BallControl::UpdateBall` then recomputes future positions and publishes
its snapshot. The collision stops at first contact outside the pitch rather
than spending the rest of the frame moving back inside it. This preserves the
out crossing even when a fast shot crosses the line and fence in one frame.

Only the native simulation states 20–22 and an unattached ball are admitted.
Recorded playback, demos, held balls, incomplete field setup and ordinary modes
pass through. There is no per-match pointer cache, rule replacement or UE
collision dependency for the native PES ball.

All symbol and call-through fingerprints are checked before installation on
the compatible locally supplied Mobile 5.3.0 library. This is the same library
identified in the v128 native evidence. Relevant guarded boundaries include
`PreExec` (32 bytes), `ExecAfterCollision` (7,472 bytes), `SetPosWithSpeed`
(164 bytes), and the BallControl collision/Main/UpdateBall chain. The bounded
native test executes the real setter and proves its exact memory changes,
including prediction invalidation and the unchanged movement mode. Raw dumps
and extracted meshes remain in ignored local evidence: automatic execution
review blocked their cleanup. No proprietary payload is part of the public
source.

## Packaging and verification

Build with `-MiniSoccerExperiment`; ordinary builds keep this mode disabled.
Admission now requires all seven capabilities: players, pitch, arena, intro,
setpieces, presentation and fence. The new **NXMINI02** metadata is 68 bytes:
the field, goal, apron, fence-height and gate dimensions plus the cooked PAK
SHA-256. Old 56-byte metadata is deliberately rejected.

Install these four files together over a complete FNX27 runtime:

1. `pes21_nx.nro`
2. `MiniSoccer/entrance.bin` (unchanged stock entrance sidecar)
3. `MiniSoccer/arena.bin`
4. `PesMobile/Content/Paks/PesMobile-MiniSoccer-Android_ETC1_P.pak`

Application/NACP/Credits version stays **2.1.0**. Backend, database, saves,
playlists, CPKs and OBBs need no changes for this revision. The editable model
archive contains authored geometry and tools only; it is separate from the
Switch update.

Host and bounded native tests cover settings restoration, audio category
isolation, model visibility, restart destinations, ball contacts, capability
gates, metadata mismatches and ordinary-mode pass-through. These checks do not
replace Switch gameplay. Device acceptance should check long/short goal kicks
at both ends, ball contact and the following open-play transition; fence
rebounds with the correct out/corner decision; sound and camera across replay,
pause, rematch and return to ordinary Exhibition; and final scene lighting.

The final local Mini suite passed **137 tests**, including the available native
ARM64 probes. The selected ordinary stadium, settings, camera, referee and
prematch regression suite passed **59 tests and 2 subtests**. The public-tree
audit also passed. These are focused checks, not a claim that every optional
repository integration fixture or Switch gameplay has been tested.

The isolated experimental NRO built successfully. Its three load segments
match the ELF, the icon matches the project source, and NACP/Credits report
2.1.0. Packaging verified all 310 source pins, the unchanged paired runtime
inputs, all four runtime file hashes and every ZIP member. The update and
editable-model archives are separate deliveries; neither installs itself.

See [arena generation and packed-mesh audit](MINI_SOCCER_ARENA_V129.md),
[audio/referee contracts](MINI_SOCCER_AUDIO_REFEREE_V129.md), and
[goal-kick evidence and limits](MINI_SOCCER_SETPIECES_V129.md).
