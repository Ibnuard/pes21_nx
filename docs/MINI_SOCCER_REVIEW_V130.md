# Mini Soccer city scenery and shared native controls — v130

This revision replaces the obstructing near-field houses and trees with an
open athletics venue and a detailed distant city panorama. It also enables
the existing native directional-skill unit on the shared local controller
path and repairs the verified input/COM ownership boundaries.

## Arena

The court retains the v129 dimensions and physical fence. Four running lanes
surround the court. Continuous opaque ground covers 600 by 600 metres, and
outside-fence scenery within 150 metres stays below 10 centimetres. A curved
urban panorama sits 190 metres from the centre, using the original generated
2172 by 724 RGBA artwork. Alternate panels mirror the same texture to join
matching edge pixels. Its transparent sky uses a masked material; there are
no near-field buildings, trees or light masts to intersect gameplay cameras.

The authored model contains 7,194 triangles and 13 materials. Independent
inspection of the cooked PAK verifies all material position sets within one
millimetre of source geometry, the city texture's exact decoded RGBA pixels,
and the masked material's 0.4 alpha threshold. Seven textured Cycles previews
cover overview, entrance, corner, goal kicks and replay from both ends. They
are composition checks, not screenshots of Switch lighting or gameplay.

The image was created using built-in imagegen. The unchanged source is
`art/mini_soccer/urban_panorama_v130.png`; its final prompt and generation
provenance are saved alongside it in `urban_panorama_v130.json`.

See [arena geometry and packed verification](MINI_SOCCER_ARENA_V130.md).

## Shared native controls and COM

The existing Feint unit now runs before continuous dribble, after higher
priority kicks, feints and super cancel. Flick RS then LS for the native
directional skill request, or double-click R3 with ZR released for heel lift.
Native assist, player skills and animation eligibility still decide the
result. Finesse/chip shots and shot/pass feints keep their existing controls.
The shared path applies to native local Exhibition, Cup, League, Master
League and Mini Soccer, including P1/P2 where supported. It does not affect
the server-generated Manager League simulation.

The input adapter's reversed PadAccessor/CursorData fields are corrected,
including the penalty fallback. Native constructor and dispatcher execution
establish the ABI independently of the wrapper's fixtures. One-player COM
ownership now uses the complete native transition, which also retires a
stale human personal-input ID. Local matches retain the selected difficulty
without an unrelated MyClub budget penalty; ambiguous or human AI objects,
inactive modes and two-player sessions retain native behavior.

The audit establishes specific routing defects. It does not establish that
every passive defender in the hardware report had stale input ownership or
a budget penalty. No FL26 parameter archive or complete AI implementation
has been transplanted. Measured defensive aggression still needs a controlled
Switch comparison, together with the new configured/stored/effective log.

See [controls and native recognition](NATIVE_SKILL_CONTROLS_V130.md),
[COM evidence and limitations](COM_DEFENCE_V130.md), and
[local FL26 parameter comparison](FL26_GAMEPLAY_COMPARISON_V130.md).

## Delivery and validation

Application/NACP/Credits version stays **2.1.0**. The isolated experimental
update contains four runtime files, which must be installed together over a
complete FNX27 runtime:

1. `switch/pes21_nx/pes21_nx.nro`
2. `switch/pes21_nx/MiniSoccer/entrance.bin`
3. `switch/pes21_nx/MiniSoccer/arena.bin`
4. `switch/pes21_nx/PesMobile/Content/Paks/PesMobile-MiniSoccer-Android_ETC1_P.pak`

The NXMINI02 metadata identifies the exact cooked package. Backend, player
database, CPK and OBB inputs do not change. The editable-model archive is a
separate PC delivery and includes the original artwork and final prompt.

Hardware acceptance must check skyline alpha/lighting and camera clearance
through intro, corners, both goal kicks and replay; skills and shot power for
both controllers; COM possession changes at each selected difficulty; rematch
and return to ordinary Exhibition. This revision is not device-tested yet.

An exploratory legacy UI suite has 12 failing source-string assertions out
of 63 tests. The same failures remain with this turn's v130 hook additions
removed in memory and the other consulted UI sources verified against v129.
These failures are recorded separately; focused checks do not imply that
the entire historical repository test suite is green.

Final focused runs passed **141 Mini Soccer tests**, **48 native-control and
COM tests**, and **32 selected ordinary-mode regression tests** (44 subtests
in that regression run). The selection covers ordinary stadium pass-through,
package scope, camera choice/conversion, referee visibility, prematch lifecycle
and settings exit. Native evidence uses the compatible local runtime and
bounded execution; these optional inputs were available for this run.

The isolated NRO build succeeded with one compile/link worker. Its three
load segments match the ELF, its icon matches the project source, and NACP
reports 2.1.0. Packaging verified 312 source pins, the unchanged nine paired
runtime inputs, the arena audit, all runtime hashes and every ZIP member.
The public-tree audit passed for 1,663 files, and `git diff --check` passed.

Deliveries:

- `FootballNX27-v2.1.0-MiniSoccer-EXPERIMENTAL-v130.zip`: 49,225,304 bytes,
  SHA-256 `7bf796e6a5df42038ab359ec61b4ae21cecc56f670337aa46f1c603c197fc96a`.
- `FootballNX27-MiniArena-v130-Editable.zip`: 15,828,807 bytes,
  SHA-256 `bac4782871ed5f418bdc5476fb99923d8207a187b0a8636ee7054c388c1690fa`.

The update includes `BACA-DULU.txt` with controls and installation steps and
`VERIFICATION.json` with test summaries, the legacy assertion baseline, city
pixel/material evidence and individual file hashes. It has not been installed
onto the user's device automatically.
