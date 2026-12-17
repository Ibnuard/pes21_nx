# FL27 RealFace refresh and runtime v178

## Runtime

The five input queues for confirm, two-player team selector start and close,
uniform close and pause now read the flag before exchanging it. A producer
that publishes after an empty read leaves a pending request for the next tick.
Active requests still use the atomic exchange. The periodic COM pressure
summary skips duplicate counts. Successful player previews no longer write
a log line per model. Error diagnostics remain available.

The Exhibition worker caches two decoded body palettes per session, at most
256 KiB combined. Only validated skin keys with the exact byte count enter
the cache. Each model gets a private copy. An allocation failure falls back
to reading the asset again. Hub exit and context changes retire the cache.
The host exercised two open and close cycles with 318 heads and 1,227 kit
and palette entries. Cache hits skipped both the range read and inflation.
No rendering options, resolution, shaders or existing mesh limits changed.
Compare frame pacing on the same Switch and fixture as described in
[the v177 notes](PERFORMANCE_AND_SKIN_V177.md).

## Local migration

The baseline is the FL27 27.1.0 transfer and formation snapshot with the v177
appearance and Exhibition updates. The previous face PAK remains the baseline
for members outside this batch. The PAK keeps its historical v55 filename so
an overlay installation replaces the old file.

* The offline scan covered 8,126 roster entries. 3,137 had no source, eight
  had partial sources and 4,981 had the minimum files in canonical paths.
  Active Sider files override individual CPK members in root order.
* The identity gate confirmed 4,142 entries using the transfer mapping,
  active registry, eFootball card fingerprint and independent FL27 player
  data. 839 remain unconfirmed. A reused native slot alone is insufficient.
* Compare the FPK and the three tracked diffuse textures for face, hair and
  sclera where present. Matching hashes describe source components. They do
  not prove installation. The pack had 1,380 matches, 50 changes and 25
  eligible owners with no usable legacy receipt. Three changed slots have
  ambiguous native appearance keys. All 72 other eligible pack slots went
  through conversion. Expansion was limited to 16 uncovered players rated
  83 or higher with unambiguous keys. Built-in native faces were preserved.
* 80 heads passed geometry and cooking. Eight were held for unsupported
  materials, hair shape or source geometry. Nine more had inconsistent
  neck measurements, and one lost hair coverage at distance. No held player
  received a new face, palette or successful migration receipt.
* The candidate replaces 59 pack entries and adds 11. 36 replacements had
  changed tracked inputs and 23 had missing history. 31 accepted players use
  Sider components. The final PAK contains 1,649 heads. UnrealPak tested
  all 19,793 members. The 817 new or changed members all belong to these 70
  identities. Shared materials are unchanged.
* The mobile limit remains 5,000 triangles per head. The common neutral
  eye template remains shared. The neck gate compares the pre-cook atlas
  and two cooked levels at two bands on the actual mesh. The skin selector
  changes visibly for 15 players. Four other raw values become their
  already effective palette. The only modified CPK member is PlayerAppearance.
  The Exhibition archive refreshes 38 heads and adds 32, with matching body
  selectors for all 70. The trophy manifest pin is refreshed with the CPK.

## Repeating the offline pass

Run from the repository root with private files outside the public tree.
Set the variables to local inputs. The transfer directory contains
`players.csv` and `identity-map.json`. The card snapshot must be the one
bound to the active registry. The previous JSON is keyed by BaseId. Use
`receipt_index` on explicitly reviewed legacy cache roots only when bootstrapping.
For later updates use the receipt set from the installed release.

```powershell
python tools/realface_fl27_inventory.py $fl27 "$transfer/players.csv" $index
python tools/realface_fl27_plan.py $index $transfer "$fl27/download/data_s2627.cpk" data/pes21_player_registry.json $cards $previous $queue
python tools/realface_fl27_convert.py $convert $queue $work --refresh $baseline --stock $stock --min-ovr 83
python tools/realface_fl27_release.py $release $newOutput
```

Omit both expansion options to refresh only current pack slots. For an explicit
selection, supply BaseIds after the work directory in place of the refresh
options. The converter writes the batch directory on its last line. Use its
`cache` directory and put its `verify-report.json` in the release config's
`verified` array. Use the current queue as `plan`. A new output directory is
required. The release config also pins the NRO, PAK, CPK, build and source
asset archive. Verify these against the actual installation before changing
the baseline. A verified pack advances receipts only for accepted identities.

Local v178 configuration, receipts and file hashes are stored under
`local-inputs/realface-cache-v1/releases/v178`. The conversion config uses
local Blender, meshoptimizer, parsers, skeleton references, a UE4.22 project
and the existing offline cook tools. The baseline points to the candidate
installation. Adjust those paths if moving it. The staged update is under
`paired/update`. Use the final `verified.json` for package hashes. The
intermediate `paired/verification.json` describes the appearance-only step.

The host verified the paired banks and repeat conversion of one FL27 player.
Device checks remain necessary for shading, seam visibility, hair at distance,
input responsiveness and actual frame pacing.
