# Mini Soccer arena v128

The Mini Soccer arena is project-authored procedural geometry. It does not
contain converted game geometry, spectators or a seating bowl. The native
playable pitch and goals stay separate so native paint, weather and goal
behaviour continue to work.

`tools/build_mini_soccer_arena.py` reads the pitch length, width and goal size
from `source/mini_soccer_geometry.h`. Its defaults therefore follow the same
dimensions as gameplay: approximately **55.75 × 48.17 metres** in v128.
Length is 25% shorter than the v127 prototype; width is unchanged.

## Model and coordinates

The source uses metres, X along the field, Y across it and Z up. The existing
Blender/FBX stadium convention exports Unreal centimetres, with the Y axis
inverted. The runtime shell must have identity location, rotation and scale;
the model already contains the final dimensions. Do not apply the native
pitch reduction a second time to this shell.

- A continuous opaque backing sits 8 cm below the pitch, covering the old
  stadium footprint. This backing is only two triangles.
- Soft runoff starts 20 cm outside each touchline, followed by a compact
  paved apron. Its surfaces sit at 1.8 and 2.2 cm above the native floor, which
  avoids coplanar flicker while leaving the complete playable rectangle clear.
- An exterior ground ring covers old apron material beyond the court. The
  broad ground is a few flat triangles, rather than an empty stadium bowl.
- A 3.2 m perimeter wire fence has a near-side access gap. Four decorative
  floodlights, four benches and a small equipment shelter complete the court.
- The geometry has no physics collision. Native match boundaries and ball
  rules remain responsible for play; the fence is visual scenery.

The locally inspected native `st029_pitch_2` mesh is effectively at Z=0
(within 0.003 mm). Changing the native field elevation would require updating
these clearances as well as the shell placement.

## Regeneration

Generate editable source OBJ/MTL, deterministic authored PNG materials and a
geometry manifest with standard Python:

```powershell
python tools/build_mini_soccer_arena.py --output local-debug/mini-soccer-v128/arena/prepared/MiniSoccer
```

Add `--blender <blender.exe>` to export FBX, GLB and a Blender scene. Add
`--preview` for an offline composition render. Preview-only reference grass,
white lines and goal frames are never exported into the arena asset.

`--length`, `--width`, `--apron` and `--fence-height` support geometry
experiments. A playable release must update the native geometry header and
regenerate the asset together; a differently sized model alone cannot resize
gameplay. No source scene needs manual stretching or an external texture.

Use the existing local UE4.22 stadium import/cook pipeline:

```powershell
python tools/cook_stadium_batch.py --config <local-cook-config.json> --work local-debug/mini-soccer-v128/arena --keys MiniSoccer
```

The config identifies the local UE editor, an isolated `PesMobile.uproject`,
and `repak`. Enable ES2 and ES3.1, disable shared material shader code, and use
the existing serial texture cook. No game content is needed in this editor
project. `stadium_import_bounds.py` admits the compact court profile while
retaining the original size checks for ordinary stadium imports. Both routes
still verify the actual FBX-to-UE scale and coordinate conversion.

## Runtime package contract

- Mesh: `/Game/FootballNX/Stadiums/MiniSoccer/MiniSoccerShell.MiniSoccerShell`
- Package: `PesMobile-MiniSoccer-Android_ETC1_P.pak`
- Mount namespace: `PesMobile/Content/FootballNX/Stadiums/MiniSoccer/`
- The package contains the authored shell, eight materials and eight textures.
- The native stadium shell, crowd and pitch-side people/props must be hidden
  only during Mini Soccer. Keep native pitch, goal, ball, player and referee
  objects. Restore ordinary-mode scene visibility when Mini Soccer ends.

The packer verifies namespace membership, inline ES2/ES3.1 material maps and
byte-identical unpacking. Before sealing the runtime metadata, independently
export the mesh from the actual PAK and compare every material's complete
vertex-position set and triangle count with the authored source:

```powershell
python tools/audit_mini_soccer_arena.py --source <prepared>/arena.source.json --package <MiniSoccer.pak> --repak <repak.exe> --umodel <umodel.exe> --work <fresh-audit-directory> --output <prepared>/cooked-audit.json
python tools/build_mini_soccer_arena.py --output <prepared> --seal-package <MiniSoccer.pak> --runtime-metadata <runtime>/MiniSoccer/arena.bin
```

`MiniSoccer/arena.bin` is exactly 56 bytes: ASCII `NXMINI01`, four little-endian
float32 values (pitch half-length, half-width, goal half-width, goal height),
and the PAK's raw SHA-256 digest. The sealer requires the actual packed mesh
audit, current native dimensions and packer's byte-verified report to agree.
The runtime must reject a mismatched pair instead of loading a differently
sized arena after an NRO-only update.

Host geometry tests cover multiple dimensions,
floor continuity, nonzero faces, play-area clearance, deterministic assets and
rejection of malformed dimension expressions. A preview and a successful cook
do not establish the final Switch camera, lighting or match performance.
