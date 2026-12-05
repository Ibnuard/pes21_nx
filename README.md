# PES 2021 NX

PES 2021 NX is an experimental Android arm64 compatibility wrapper for
Nintendo Switch homebrew. It runs the original game libraries through native
libnx-backed Android, Bionic, JNI, audio, input, filesystem, and graphics
compatibility shims; it is not an Android emulator.

This repository contains wrapper source code, project-authored preparation
tools, and compatibility screenshots only. It does **not** contain an APK,
OBB, native game libraries, extracted runtime assets, saved data, or private
keys. Supply a legally obtained compatible copy of the game. Do not request
copyrighted files, download links, private keys, or piracy support.

This independent project is not affiliated with, authorized, sponsored, or
endorsed by Konami. All product names, trademarks, and copyrighted game
content belong to their respective owners.

## Compatibility target

The supported target is **PES 2021 Mobile v5.3.0**
(`versionCode 305030001`, package `jp.nyan2021.pesam`), specifically the
**Nyan Mod Offline** edition. Other revisions and packages are not expected to
work without source changes.

The Nyan Mod files are not included, maintained, or distributed here. Credit
goes to **Nyan Mod** for the offline modification used during development.

## Current build: FootballNX 27 v2.1.0

Version 2.1.0 includes the Manager League client and user-supplied menu MP3
playlists, including continuous playback through team/hub and match loading.
The NRO metadata and in-game Credits use the same version.

For user-supplied menu music, the [Windows Playlist Converter](docs/PLAYLIST_CONVERTER.md)
converts supported audio/video files into validated MP3 without changing the
original files. Copy its outputs into `switch/pes21_nx/playlist/`.
The [browser converter](tools/playlist-web/README.md) offers the same MP3
profile with local processing and ZIP downloads, without an upload backend.

This build expands the port from a small Exhibition proof of concept into a
more complete offline match flow:

- 443 selectable teams across 33 categories, with validated squads and shirt
  numbers from the supported master data and migration inputs;
- ten additional club membership mappings migrated from the audited legacy
  eFootball10 PESDB: Manchester B, Everton B, Tottenham WB, Brighton WB,
  Benfica, Porto, Sporting CP, Atalanta, Napoli, and Torino;
- a compact four-tile menu for Exhibition, Credits, Training, and Version
  Info, reached directly from the title screen;
- independent HOME and COM selection, COM level, General Match Settings, and
  a clear `Proceed > Game Plan > Play` route into a local match;
- differentiated player ratings instead of the former uniform overall value;
- menu and match audio through libnx AudioOut, including English commentary
  when the compatible commentary data is present;
- full Switch controller coverage through the tested Classic mobile-control
  layout, including gameplay, set pieces, replays, penalties, Pause, Game
  Plan, and match-result navigation;
- controller-first custom overlays for video settings, credits, and set-piece
  taker selection, plus a stable seven-level COM difficulty route.

The eFootball10 migration is intentionally compatibility-only: the newer
Player.bin schema is not copied into the runtime, and player attributes still
come from the PES21 master records. Exact eFootball10 ratings require a
separate field-by-field converter.

The current Exhibition flow is:

```text
Title Screen > Main Menu > Exhibition > Matchmaking
             > Settings (optional) > Proceed > Game Plan > Play > Match
```

## Screenshots

<p align="center">
  <img src="public/0.JPG" alt="PES 2021 title screen running in Ryujinx" width="49%">
  <img src="public/1.JPG" alt="PES 2021 NX main menu with the Exhibition tile" width="49%">
  <img src="public/2.JPG" alt="Exhibition HOME and COM matchmaking screen" width="49%">
  <img src="public/3.JPG" alt="Exhibition Game Plan screen with a valid Barcelona squad" width="49%">
  <img src="public/4.JPG" alt="Barcelona versus Madrid Exhibition kickoff" width="99%">
</p>

## Controls

- Left analog: player movement
- B: short pass / Press
- X: through pass
- Y: shoot or contextual clear
- A: cross / Tackle
- R1: Dash
- L1: switch player while defending
- Plus: Pause

The v131 review supports held LS plus a fresh RS flick for native directional
skills, alongside the original RS-to-LS gesture and double-R3 heel-lift
requests. See the
[skill controls and native eligibility guide](docs/NATIVE_SKILL_CONTROLS_V131.md).
These controls share the native offline match route across modes.

The optional [Mini Soccer experiment](docs/MINI_SOCCER_ARENA_V130.md) uses its
own arena package and matched metadata; it is separate from a standard runtime
installation. Its v130 scenery uses a running track and distant textured city
backdrop, keeping the area near the court clear for native cameras.
The [v132 Game Plan update](docs/MINI_SOCCER_GAMEPLAN_V132.md) uses seven
players per side, supports VS COM and local two-player setup, and disables
offside only in Mini Soccer. Its paired editor reuses the existing controls
and portraits, with Tactic replacing Preset.
The [v140 secondary marking update](docs/COM_DEFENCE_V140.md) uses native
MARK_HARD for bounded, unique forward-marking pairs at higher difficulty,
while retaining a goal-side cover player and native recovery geometry.
The retained [v139 COM pressure fix](docs/COM_DEFENCE_V139.md) nominates the closest
eligible outfield player, including forwards and midfielders, even when the
carrier has no existing marker. It retains native selection gates, the copied
AI data contract and the verified FL26 cover adaptation across local one-player
modes. Native movement, tackling and difficulty remain in the engine; this is
not a complete PC AI replacement.
The Mini Soccer tile opens three submodes: Exhibition, Competition and Become
Footballer. Exhibition offers the [Number of Player popup](docs/MINI_SOCCER_PLAYER_COUNT_V133.md)
for one or two local players. [Competition](docs/MINI_SOCCER_COMPETITION_V136.md)
draws nine different opponents for a ten-club table and autosaves the season.
[Become Footballer](docs/MINI_SOCCER_STORY_V142.md) offers New Game and
Continue with three career slots. With the local StoryPreview model installed,
the original PES player appears as soon as Create Player opens. It updates
as you change face, hair, height and weight. Play Match starts the scheduled
Mini Soccer fixture with fixed-player
controls and the native Player camera when the character is on the pitch.
On the Become Footballer tile, X opens the Story demo and Y opens the optional
native bench test.
The [v135 admission fix](docs/MINI_SOCCER_ADMISSION_V135.md) composes the shared
weather/fixture hook and opens native Change Grip/Order on each P2 entry.
The [v134 court audio](docs/MINI_SOCCER_COURT_AUDIO_V134.md) adds sparse generated
player calls over the existing ball SFX, with a single predecoded PCM voice,
pause/replay gating and the native field-volume preference.

## How to install

1. Download and extract the latest `PES21NX-Prepare-v*.zip` release into an
   empty folder.
2. Put these three legally obtained files in that same folder:
   - the compatible PES 2021 Mobile APK;
   - `main.305030001.jp.nyan2021.pesam.obb`;
   - `patch.305030001.jp.nyan2021.pesam.obb`.
3. Run `PES21NX-Prepare.exe` and select that folder. The release NRO is already
   included in the preparation bundle. The preparer preserves its FNX Ronaldo
   launcher icon. APK-icon personalization is available with `--apk-icon`.
4. Wait for the tool to create `switch/pes21_nx/`, then copy the generated
   `switch` folder to the root of the Nintendo Switch SD card and merge it with
   the existing folder.
5. Launch `pes21_nx.nro` through a full-memory title override. Do not launch it
   in Album applet mode.

The preparer validates all inputs and will not overwrite an existing generated
runtime or its `SaveData`. Back up or move an earlier `switch/pes21_nx/` output
before preparing a clean installation.

For release history and known limitations, see [CHANGELOG.md](CHANGELOG.md).
For source builds and porting details, see
[DEVELOPMENT.md](DEVELOPMENT.md) and [CONTRIBUTING.md](CONTRIBUTING.md).
Subsystem notes, migration reports, and historical audits are indexed in
[docs/README.md](docs/README.md).

## Known limitations

- Only the PES 2021 Mobile v5.3.0 Nyan Mod Offline target is supported.
- The synthetic controller mapping targets the Classic mobile-control layout;
  Advanced controls and custom button layouts are not supported.
- Native Switch performance still needs broader hardware validation. Ryujinx
  frame pacing and slow-motion are not representative of every Switch setup.
- The wrapper and preparation tools do not include proprietary game files.

## License

Wrapper code is distributed under the MIT license; see [LICENSE](LICENSE) and
[NOTICE.md](NOTICE.md). No license is granted for separately obtained game
content.

## Credits

Porting concepts and ideas that helped shape this project were inspired by
work shared by [NaGaa95](https://github.com/NaGaa95).

Credit also goes to **Nyan Mod** for the PES 2021 Mobile v5.3.0 offline
modification used as this project's compatibility target.
