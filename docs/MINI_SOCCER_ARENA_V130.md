# Mini Soccer urban athletics venue v130

The v129 houses and tree meshes could stand between the native replay camera
and the players. V130 replaces that scenery with a four-lane running track,
flat lawns, a perimeter walking strip and a detailed, distant urban panorama. It also
removes the nearby shelter, benches and light masts. The physical court fence
is retained. Native pitch dimensions and the NXMINI02 fence contract do not
change.

## Venue layout

The track is an oval with straight sides and semicircular ends, outside the
complete rectangular fence. Each of its four lanes is 1.22 m wide. Alternating
terracotta tones, white lane boundaries, lane numbers, a finish line and
counterclockwise direction arrows distinguish the athletics surface. The gate
approach stops at the infield edge; a second path resumes beyond the outer
walking strip, leaving all four lanes continuous across the pedestrian access.

An opaque **600 × 600 m** backing covers the scene. Repeating authored grass,
rubber and paving textures provide close detail. A joined terrain annulus
starts **170 m** from the centre. An original generated city panorama surrounds
it at **190 m**, with detailed apartments, glass offices and foliage at their
bases. No nearby house, tree mesh or spectator is included.

The default shell is **7,194 triangles with 13 material sections**, down from
20,468 triangles and 16 sections in v129. Most deterministic authored textures
are 256 × 256; the existing alpha-tested fence wire stays 64 × 64. The city
source is **2172 × 724 RGBA**, retained byte-for-byte from the generated artwork
in `art/mini_soccer/urban_panorama_v130.png`; its adjacent JSON records provenance.
It is not a 4K image. All other surfaces are opaque. The scenery remains one static mesh, with no per-frame camera
logic, animated vegetation or dynamic lighting.

The 3:1 panorama repeats eight times around a cylindrical ring, with each
repeat covering 45 degrees and a 49.74 m tall image plane. Its upper sky is
transparent, so the visible buildings are roughly 30 m tall. Alternating
mirrored repeats join at identical source edge texels; no source repaint,
stretch or external upscale is involved. The 0.4 opacity threshold matches
the existing native import material policy and avoids a rectangular sky card.
The original non-power-of-two image follows UE4.22's normal `NoMipmaps` /
`NeverStream` handling. Its alpha-preserving BGRA8 base needs about 6 MB;
this deliberately avoids padding it to a much larger power-of-two allocation.

## Camera-clear design and its limits

Outside the required fence, all authored geometry within **150 m of the
centre is at most 10 cm above ground**. Tests verify that condition and that
the distant terrain starts beyond it. This removes solid near-camera scenery
in every direction rather than hiding a particular tree from one screenshot.
It is a geometric design envelope, not a reverse-engineered guarantee about
all native camera paths. No ordinary camera or helper behavior is changed.

The Blender previews inspect the overview, corner, low goal-kick view,
entrance, reverse goal view and two elevated replay directions. Native turf
and goals are represented only as preview references; the final game continues
to render its own pitch, weather, lines and goals. The rendered previews evaluate
the real RGBA city image and the alpha-tested fence texture.

Final native camera positions, weather lighting, fence alpha, frame pacing and
native prop cleanup still require Switch verification. The bounded preview
views establish visibility of the authored scene, not those runtime results.

## Coordinates and package contract

The generator reads the unchanged field and fence dimensions from
`source/mini_soccer_geometry.h`:

- Pitch: approximately 55.7483 × 48.1681 m.
- Fence apron: 4.5 m; height: 3.2 m.
- Gate: centred at source X ±2 m, on source Y negative / UE Y positive.

Use the shell's identity transform. Source metres map to Unreal centimetres,
with Y inverted by the established FBX convention. Ground remains below or
outside the native playable rectangle. The authored shell has no UE physics
collision; the runtime owns fence rebound and native football rules.

`stadium_import_bounds.py` admits the larger ground only for the explicit v130
authored Mini Soccer environment profile. It still checks imported bounds
against source extents/origin, field dimensions and the camera-clear/horizon
contract. Ordinary stadium bounds remain unchanged.

Object path, package name and **68-byte NXMINI02** metadata remain:

```text
/Game/FootballNX/Stadiums/MiniSoccer/MiniSoccerShell.MiniSoccerShell
PesMobile-MiniSoccer-Android_ETC1_P.pak
MiniSoccer/arena.bin
```

Metadata contains seven little-endian float32 dimensions and the actual PAK
SHA-256 digest. Ship the matched PAK/metadata with the corresponding NRO.
The sealer rejects disagreement between current native dimensions, source,
the packer's byte-verified report and the independently exported packed mesh.
For the urban source, it also requires an independent pixel audit of the
actual PAK's decoded panorama: source dimensions and every RGBA channel must
survive cooking, including transparent sky. This local audit uses Pillow.

## Rebuild and audit

Use an isolated local UE4.22 project as in
[the v129 pipeline notes](MINI_SOCCER_ARENA_V129.md). Run heavy stages serially:

```powershell
python tools/build_mini_soccer_arena.py --output local-debug/mini-soccer-v130/arena/prepared/MiniSoccer --blender <blender.exe> --preview
python tools/cook_stadium_batch.py --config <local-cook-config.json> --work local-debug/mini-soccer-v130/arena --keys MiniSoccer
python tools/audit_mini_soccer_arena.py --source <prepared>/arena.source.json --package <MiniSoccer.pak> --repak <repak.exe> --umodel <umodel.exe> --work <fresh-audit-directory> --output <prepared>/cooked-audit.json
python tools/build_mini_soccer_arena.py --output <prepared> --seal-package <MiniSoccer.pak> --runtime-metadata <runtime>/MiniSoccer/arena.bin
python -m pytest tests/test_mini_soccer_arena.py tests/test_stadium_shell_package.py -q
```

Editable OBJ/MTL, FBX, GLB and Blender source files are generated alongside the
previews. Preview rendering uses Cycles to evaluate the actual city and fence
alpha; Workbench's flat material colours are insufficient and are rejected.
The generator remains parameter-driven for future pitch changes;
resize the shared native geometry and regenerate the paired model together.

## Validated local city candidate

The staged candidate is under `local-debug/mini-soccer-v130/arena/`.
`arena-release.local.json` records the editable model, source and artifact
hashes, all seven preview paths, the exact geometry contract and audit results.

- Focused arena/package suite: **22 passed**; final sealer/pixel audit cases:
  **2 passed** after tightening the masked-material requirement.
- UE import matched the source axes and bounds. The existing FBX smoothing
  group warning remains; imported vertex normals are retained.
- Android ETC1 cook: **0 errors, 0 warnings**.
- PAK: **65 members, 3,054,415 bytes**, independently unpacked and byte-verified.
- Packed mesh: **7,194 triangles, 13 materials**; every material's vertex
  positions match the authored source within 1 mm.
- Packed city texture: **2172 × 724 RGBA**, all decoded pixels identical to
  the source. The packed material has `BLEND_Masked` and opacity clip **0.4**.
- The matching **68-byte NXMINI02** file has been sealed successfully.

PAK SHA-256:
`aae4ed474ee65d6f32e93a3aa1e1f2bb649515ffdf20ea5f564d3200880cf370`.
The candidate has not been run on Switch. Hardware still needs checks for
native camera travel, temporal texture aliasing, lighting and frame pacing.
