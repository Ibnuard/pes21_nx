# Scoped FL27 RealFace update v179

This data update keeps [the v178 runtime](REALFACE_FL27_V178.md) and the FL27
27.1.0 transfer and formation snapshot. It narrows new conversions and keeps
existing faces outside the selected squads. The worldwide job was stopped.

## Selecting players

Run the scope step on the complete local plan before converting players.

```powershell
python tools/realface_fl27_scope.py $plan $selector $baseline $newDirectory --star-ovr 83
```

The selector contains the team catalog and the generated roster include.
The baseline pins the build ID. The output contains a scoped plan and an
explicit list of eligible BaseIds in `ids.json`. Feed these IDs to the
converter. Retain the identity, fingerprint, slot ownership and asset checks.
Use `--repair-source` only for reviewed retries. It records a separate batch.

All positions and ratings count within the four top division categories
and the three verified clubs in mixed categories. This selector has 19
English, 20 Spanish, 19 Italian and 18 French clubs. The Saudi clubs are
Al Hilal and Al Nassr. Inter Miami represents MLS. Review the mixed
categories when the selector changes. Only players outside these squads
use the star threshold.

## Local results

The audit covers 2,439 unique squad members and 33 additional stars.

| Status | Players |
| --- | ---: |
| Already matched the tracked source | 1,441 |
| Included in this update | 101 |
| Held during conversion or validation | 22 |
| No matching source assets | 685 |
| Identity needs review | 204 |
| Native slot needs review | 11 |
| No matching transfer record | 8 |

The release includes 82 squad members and 19 outside stars. It adds 90
faces to the overlay and replaces 11. Sixteen of the previous 18 holds
passed. The other two retain their old appearance because simplification
changed the hair silhouette. The effective body palette changed for 61
players. The hub and match palettes agree for all 101 updates.

UnrealPak tested 20,873 members. The hash comparison found changes only
in the 1,212 expected files. The hub passed two host load cycles with
403 heads, 1,227 kit and palette entries and a 77,273,424 byte model bank
under the unchanged 96 MiB limit. The match head budget remains 5,000
triangles and two sections. Hardware appearance and timing are untested.

Install the v55 face overlay under its existing name together with the
paired asset archive, dt200 and loose manifest. The included NRO is
identical to v178. Keep the previous files together for rollback.
