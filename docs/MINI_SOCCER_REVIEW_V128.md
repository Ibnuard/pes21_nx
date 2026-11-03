# Mini Soccer v128 review

The v127 Switch review confirmed playable six-a-side matches. This iteration
keeps that admission model and addresses the stock intro, shorter pitch,
crowded corners and empty space outside the reduced field.

- Shared dimensions are now 55.7483 × 48.1681 m. Only length is reduced by
  another 25%; goal opening and height retain their v127 values. FieldInfo,
  native boundaries, collision, goal nets, cameras and scene actors agree.
- The project-authored open arena follows the same geometry header. It has
  continuous ground, a compact apron, perimeter fencing, lights and benches.
  It replaces the stadium shell and hides its native crowd in Mini Soccer.
  An ordinary match restores the selected full-size stadium through the same
  native component lifecycle, including removal of stale instance LOD data.
- Corner setup and pre-kick AI destinations share a six-a-side layout with
  up to two receivers, support and cover. Keeper/taker targets remain native.
  This first iteration has one fixed runner layout across corner strategies.
- Ordinary modes keep their existing intro. Mini Soccer selects the stock
  Mobile entrance, preserving the native Start/End, FPS and Skip lifecycle.

## Stock intro sidecar

`tools/build_mini_soccer_intro.py` reads the stock entrance directly inside the
owned OBB and the current entrance table inside the installed dt220. It appends
the stock cut/scene as `0x10002` and keeps the existing `0x10001` descriptors
unchanged. It checks that the stock FDC dependencies remain in the current CPK.
It writes a small private `MiniSoccer/entrance.bin`; no CPK, OBB, trophy config
or baseline manifest needs replacement. Public generated header content is
limited to lengths and identity checks, never proprietary payload bytes.

`mini_soccer_intro.inc` intercepts the entrance bank's native table setup.
The compatible original table must match before a native-allocated buffer is
supplied to the original parser. That parser owns and releases the buffer and
its original file, and builds both scene entries using its existing lifecycle.
Other banks pass through. The Mini selector calls original setup and changes
only the scene ID. Missing, corrupt or incompatible data disables admission
or stops Mini kickoff with a diagnostic instead of guessing native offsets.

## Build and package

Build only with `build-wsl.ps1 -MiniSoccerExperiment` and the existing v126
paired runtime inputs. The regular build defaults to experiment OFF. Mini
requires player, geometry, arena, intro and corner capabilities together.

The update consists of the NRO, `MiniSoccer/entrance.bin`, `MiniSoccer/arena.bin`
and `PesMobile-MiniSoccer-Android_ETC1_P.pak`. The arena metadata binds the actual
PAK digest and dimensions to the NRO; changing dimensions requires regenerating
and cooking the arena. No backend, database, save or user playlist migration
is needed. The application/NACP/Credits version remains 2.1.0.

## Verification boundaries

The integrated run passed **65 Mini Soccer tests** and **58 regression tests**
for ordinary stadium loading, pre-match lifecycle, entrance tables, package
scope and roof policy. The cooked arena has 2,886 triangles and eight materials;
all per-material vertex sets match the generated source within 1 mm. Its
206,863-byte PAK includes ES2 and ES3.1 material maps and passed byte-identical
unpacking. These checks do not substitute for a device match.

Focused tests exercise admission, default-off builds, menu dispatch, native
pitch and goal routines, both corner directions, intro memory ownership,
original-scene preservation, arena replacement/restoration and parametric mesh
clearance. Independent packed-mesh inspection checks the geometry actually
inside the cooked PAK rather than only its source dimensions.

Switch acceptance remains necessary for intro playback/Skip, corner movement,
both goals, halftime, rematch, ordinary Exhibition after leaving Mini Soccer,
and the arena's final lighting/camera performance. Native pitch paint follows
the length-only transform, so its centre circle is visually elliptical; the
single native gameplay clearance radius retains the v127 value. The fence is
scenery: native touchlines, restarts and offside rules remain in use.

See [arena generation](MINI_SOCCER_ARENA_V128.md) and
[native corner evidence](MINI_SOCCER_SETPIECES_V128.md).
