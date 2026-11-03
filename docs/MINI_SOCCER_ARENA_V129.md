# Mini Soccer community sports park v129

This revision replaces the v128 arena's flat outer ground with an authored
community sports park. The pitch remains **55.7483 × 48.1681 metres**. The
native playing surface, goals, weather, lines and match rules remain separate.

The scenery now includes groups of trees and shrubs on every side, low grass
banks, planted court corners, a walking loop, a front entrance plaza, path
lights, benches, bins and three small sports facilities with verandas. Trees
use closed, smooth-shaded mesh volumes, so they remain visible from low corner
and goal cameras without billboard orientation or foliage transparency issues.
There are no spectators, crowd animations, dynamic lights or external assets.

The default shell has **20,468 triangles and 16 material sections**. All
textures are deterministic, project-authored 64 × 64 images. The perimeter
wire remains the only alpha-tested material; the landscape is opaque.
The source uses one static mesh and introduces no per-tree actors or ticks.
These budgets are structural checks, not a claim of measured Switch FPS.

## Geometry and fence contract

`tools/build_mini_soccer_arena.py` reads dimensions from
`source/mini_soccer_geometry.h`. Source coordinates are metres, X length,
Y width, Z up; FBX imports into UE centimetres with Y inverted. Apply an
identity transform to the shell. Never apply the native pitch scale again.

- `MINI_SOCCER_FENCE_APRON_M`: 4.5 m outside each native touchline.
- `MINI_SOCCER_FENCE_HEIGHT_M`: 3.2 m.
- `MINI_SOCCER_FENCE_GATE_HALF_WIDTH_M`: 2.0 m.
- The gate is exactly centred at source X −2 to +2 m on source Y negative,
  therefore UE Y positive. Posts sit at both ends. The v128 panel-count-based
  opening was unintentionally asymmetric; v129 builds two explicit spans.

The authored mesh itself has no UE physics collision. The runtime's fence
response uses this same dimension contract, while native out/corner decisions
remain responsible for football rules. Surroundings do not enter the playable
rectangle or alter the fence placement. Landscape and facilities are positioned
relative to the fence, so a future field resize regenerates the complete park.

A continuous backing at Z −8 cm covers the entire old 200 × 170 m footprint;
the visible exterior ground is at +2.8 cm. Below-ground parts of closed grass
banks extend to approximately −2.71 m, and the tallest tree reaches 8.94 m.
Those model bounds do not mean the playable surface moved. The background
canopy and facilities give low cameras a useful horizon within the backing.

## Rebuild and verification

Use the same local UE4.22 pipeline documented in
[the v128 arena guide](MINI_SOCCER_ARENA_V128.md), with a separate staging root:

```powershell
python tools/build_mini_soccer_arena.py --output local-debug/mini-soccer-v129/arena/prepared/MiniSoccer --blender <blender.exe> --preview
python tools/cook_stadium_batch.py --config <local-cook-config.json> --work local-debug/mini-soccer-v129/arena --keys MiniSoccer
python tools/audit_mini_soccer_arena.py --source <prepared>/arena.source.json --package <MiniSoccer.pak> --repak <repak.exe> --umodel <umodel.exe> --work <fresh-audit-directory> --output <prepared>/cooked-audit.json
python tools/build_mini_soccer_arena.py --output <prepared> --seal-package <MiniSoccer.pak> --runtime-metadata <runtime>/MiniSoccer/arena.bin
```

On a memory-constrained host run Blender and UE sequentially. The Workbench
preview exports four views: overview, corner, goal and entrance. Its native
reference turf/goals and coarse wire grid are preview-only; the actual cooked
shell retains the alpha-tested fence and leaves pitch rendering to the game.

The output object and package names are unchanged:

- `/Game/FootballNX/Stadiums/MiniSoccer/MiniSoccerShell.MiniSoccerShell`
- `PesMobile-MiniSoccer-Android_ETC1_P.pak`
- `MiniSoccer/arena.bin`

The metadata contract is now **NXMINI02, exactly 68 bytes**: magic (8 bytes),
seven little-endian float32 values (pitch half-length, half-width, goal
half-width, goal height, fence apron, fence height, gate half-width), and the
PAK's raw SHA-256 digest (32 bytes). Ship the new NRO, PAK and metadata together.
Sealing requires the current geometry header, actual PAK hash, packer's verified
roundtrip and independently exported packed mesh audit to agree.

Tests cover repeatable generation, multiple field sizes, all landscape geometry
remaining on the backing, clear play space, scenery in all four quadrants,
outward roof faces, centred gate spans, source/packed mesh correspondence and
dimension/hash binding. Final lighting, camera framing, native prop removal,
ball rebound and frame pacing still require hardware verification.
