# Performance and body palettes in v177

This candidate targets the FL27 27.1.0 formation snapshot used with v176, the
existing Balanced RealFace package and the consolidated v173 asset bank. Keep
the patched appearance CPK, its manifest, the asset archive and the NRO together.
The graphics configuration, shader policy, motion clips, textures and mesh
budgets are unchanged.

## Runtime

The native owner publishes a portrait pointer before setting its ready bit.
The renderer claims bits before taking pointers. A concurrent replacement can
leave one empty notification. The exchange still gives exclusive ownership to
one consumer. The 40 slots per side cover player, editor and scorer requests.
The reverse channel checks one kind mask before polling any of the 25 ID slots.
Empty HUD ticks no longer exchange pointers across all 80 slots. UI commands
are cleared on allocation by `ml_ui_draw`.

The Exhibition worker owns separate file cursors for models and kits. Its kit
directory is checked once per hub session. It caches the validated body bytes
up to 512 KiB and gives each model its own copy. The renderer can retire either
side independently. Hub exit or context epoch change releases both handles and
the cache. Two local open and close cycles exercised all 286 faces and 1,227
kit and skin records per cycle. A fresh pair required two bank opens, down from
six. These counts refer to worker operations, not physical SD reads.

The stadium loader reuses the classification of actors in its original snapshot.
The carrier is excluded from the visibility pass. Resource release, render
synchronization and LOD teardown retain their original order. Log fields
`detach`, `swap`, `drain` and `attach` are milliseconds within `apply`.
The Manager mixer receives a final inactive frame on exit. Playlist and Mini
Soccer ticks continue independently. Verbose COM events require `PERF_TRACE`.
Production reports aggregate counters at a break.

## Reviewed corrections

The previous round protected 907 older faces. Rechecking that group produced
188 strong and 315 ambiguous texture candidates. For each candidate the
review used the released mesh and texture bytes matched to package member
hashes. Original pre-cook PNGs were unavailable for some legacy profiles.
This is a cooked-asset comparison and still requires evaluation on hardware.

`tools/realface_neck_review.py` takes the verified mobile mesh, triangle count,
decoded texture, six body samples and previous texture candidate. It samples
three positions across each of two neck bands on two mip levels. All four
groups must select the same candidate, with at least nine of twelve swatches
in agreement. Each group must improve mean CIE76 distance by at least 3 and
end within 22. The initial texture pass required a gain of 4. Keep geometry
measurements separate from identity approval.

The local review checked BaseId, active owner, native ID, fingerprint,
biography, FL27 assignment, unmasked lookup key and the original appearance
row against its source card. Of 503 candidates, 158 strong and 185 ambiguous
cases passed. Hold the other 160 and the 83 additional players lacking a
native row. Existing protected rows and the 436 earlier corrections remain
unchanged. The median distance across the 1,372 accepted measurement groups
fell from 29.92 to 8.20. This metric describes texture samples before lighting.

To stage another reviewed candidate, supply a version 1 player policy with the
audited source and result row hashes and `source_assets_sha256` pinned to the
reviewed archive. Keep the policy and all payloads outside version control.

```powershell
python tools/stage_skin_profile_update.py --source $roster --output $newDirectory --registry data/pes21_player_registry.json --policy $reviewedPolicy --assets $sourceBank
```

The paired stage validates identity, idempotence and CPK members, rewrites
only matching hub palette words and refreshes the trophy manifest pin.
The local rebuild changed 343 selector bytes in one of 2,846 CPK members.
Of 1,846 archive members, only the model bank and trophy config changed.
The 76 updated face records retained every decompressed byte after the
palette. Story reads the 252 extra face tints at catalog startup and matches
the editor body color to the six native palettes. The original four presets
and explicit custom team choices keep priority.

## Device comparison

Use identical teams, settings, power state, weather and camera for cold launch
and rematch. Compare the same sequences including close views and celebrations.
Use `tools/analyze_match_pacing.py` on saved session logs. The reported
quantiles bound presentation intervals within each window. The GL viewport
and output size are distinct observations. Neither gives isolated GPU time.
No device frame-rate improvement is claimed from the host tests.
