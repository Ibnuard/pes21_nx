# Mini Soccer outer-ground textures v131

The v130 Switch review confirmed safe camera/replay clearance but showed a
broad, nearly flat-colour outer floor during the intro. Its small texture
repeated every metre, so distance filtering reduced the grass detail to its
average colour. V131 changes the ground texture scale and content across the
entire existing 600 × 600 m backing and all visible outer-ground surfaces.

## Texture coverage

The floor, exterior rings, lawn edges and distant terrain use one continuous
world-space UV phase, with a **48 m** texture repeat. This avoids resetting
the pattern at the large rectangular floor seams. The main grass texture is
**1024 × 1024**; lawn and both terrain textures are **512 × 512**. They contain
original deterministic, periodic noise at several scales: broad green/dry
patches that survive intro filtering, smaller grass clumps, exposed-soil
flecks and fine blade/grit detail. Opposite image edges match exactly.

Paving uses **512 × 512** block/grout detail at a **4 m** world repeat, with
subtle per-block colour variation. Track paint and rubber are unchanged.
All new ground images are power-of-two and use the normal UE mip chain and
opaque ETC1 compression. Each surface still samples one colour texture;
there is no extra draw call, shader layer or runtime texture generation.

The original urban panorama remains byte-identical at **2172 × 724 RGBA**.
Its 190 m radius, alpha mask and mirrored joins are unchanged. No new nearby
object can obstruct the accepted camera/replay paths.

## Geometry and runtime contract

Every source vertex, face and material assignment is identical to v130.
The accepted default geometry fingerprint is:

```text
116d6fa77bdec7ba2a2bad0c913a11044f5627350fd1e70c68dfe10d7baa69e0
```

The shell remains **7,194 triangles, 13 material sections**, with the same
150 m camera-clear envelope. Native pitch, goals, fence rebound dimensions,
centred access gate, lighting and gameplay hooks are unchanged. The app
version remains **2.1.0**.

The generator reads `source/mini_soccer_geometry.h`. Object path and the
68-byte NXMINI02 dimension/hash format remain:

```text
/Game/FootballNX/Stadiums/MiniSoccer/MiniSoccerShell.MiniSoccerShell
PesMobile-MiniSoccer-Android_ETC1_P.pak
MiniSoccer/arena.bin
```

The new PAK must ship with its newly sealed metadata. Reusing the old
`arena.bin` would correctly reject the changed package hash.

## Verification and reproduction

The seven Cycles previews use the same overview, corner, goal, entrance,
reverse-goal and two replay cameras as v130, evaluating real textures/alpha.
Native turf/goals in those images are preview references only.

The independent audit unpacks the actual PAK and exports it with UModel. In
addition to every material's geometry and city pixel/alpha checks, it now
checks every ground vertex's UV against the declared world-space scale.
This rejects a stale v130 UV layout even if its geometry is identical.
The UV tolerance follows one binary16 quantization step per coordinate,
including the texture V flip. UE4.22's exported paving UV near 19 repeats
has a 0.015625 step, so a fixed 0.01 tolerance would reject valid cooking.
Decoded ground images must retain the correct dimensions, low mean ETC1
compression error and visible contrast after minification to 32 × 32. The
sealer requires both the ground UV and ground texture audit results.
It also binds each current ground PNG's hash to the audit, so changing a
palette after cooking cannot silently seal an older package.

Run heavy stages serially, using an isolated UE4.22 project and the existing
local tools described in [v130](MINI_SOCCER_ARENA_V130.md):

```powershell
python tools/build_mini_soccer_arena.py --output local-debug/mini-soccer-v131/arena/prepared/MiniSoccer --blender <blender.exe> --preview
python tools/cook_stadium_batch.py --config <local-cook-config.json> --work local-debug/mini-soccer-v131/arena --keys MiniSoccer
python tools/audit_mini_soccer_arena.py --source <prepared>/arena.source.json --package <MiniSoccer.pak> --repak <repak.exe> --umodel <umodel.exe> --work <fresh-audit-directory> --output <prepared>/cooked-audit.json
python tools/build_mini_soccer_arena.py --output <prepared> --seal-package <MiniSoccer.pak> --runtime-metadata <runtime>/MiniSoccer/arena.bin
python -m pytest tests/test_mini_soccer_arena.py tests/test_stadium_shell_package.py -q
```

Editable OBJ/MTL, FBX, GLB and Blender models accompany the previews. Hardware
still needs to confirm the new distant-ground appearance, texture filtering
and frame pacing in the native intro and moving cameras.

### Final local validation

- Focused generator, UV/pixel audit, sealer and packaging suite: **27 passed**.
- UE import: 0 errors, one existing FBX smoothing-group warning. Cook:
  **0 errors, 0 warnings**.
- Actual PAK: **65 members, 3,804,549 bytes**; 750,134 bytes larger than v130.
- Actual exported geometry: **7,194 triangles, 13 material sections**;
  every material's positions match authored source within 1 mm.
- All five ground material UV layouts match their declared scale. Cooked
  image mean channel error is 1.79–2.54/255; coarse 32 × 32 contrast remains
  5.60–12.77/255, including the formerly flat outer ground.
- The city source and cooked RGBA pixels remain identical; its material is
  masked with clip threshold 0.4.
- All seven textured previews completed. No hardware v131 result is claimed.

The local release manifest is
`local-debug/mini-soccer-v131/arena/arena-release.local.json`. It records the
editable model, all textures/previews, packing report, independent audit and
the source geometry preservation proof.

```text
PAK SHA256
12c1c10de88f45d298f7338905244d3b6fa25ba4e80dae65ea61039e4a3922c2

MiniSoccer/arena.bin SHA256 (68 bytes)
89e2e8fce78650417eb46fd1610b076e2cce7b644af9d00ec3ed8c6447c8f8bd
```
