# Custom Leagues prototype

The Windows editor creates a league with a transparent 256 × 256 crest and
one or more clubs. Each club has a distinct package ID, a three-letter code,
a crest, eighteen player profiles, and three kits. Windows project files
keep the source images and can be reopened. Export writes one
`CustomLeagues.fnx` with a format version, bounded records and payload digest.
The installation folder is `switch/pes21_nx`. Restart the game after replacing
the pack.

## Editor language

Select **Bahasa Indonesia** or **English** at the top right. The editor
starts in Indonesian and remembers the choice in
`%APPDATA%\FootballNX\creator-language.txt` when the profile is writable.
The switch updates labels, validation messages and the next PNG guide
without changing the current selection or pending edits. Use **Apply player
changes** to commit a player edit before saving. The language preference
stays outside the project and the Switch pack. Windows controls the native
file dialog buttons.

## Kits and avatars

The prototype accepts four leagues and twelve clubs. The editor provides
neutral templates at 2048 × 2048 and 256 × 384 based on the FL27 atlas
layout. The separate guide identifies the front, back, sleeves, shorts and
socks. The packer accepts Mobile PNGs and FL27 atlas PNGs at 1024 × 1024 or
2048 × 2048, then converts the latter to the Switch's 256 × 384 Uniform16
layout. Home and away kits can be selected in Kits. The goalkeeper uses its
dedicated design.

The Squad tab accepts an optional PNG, JPG or WebP avatar per player. The
editor crops the photo to a square and packages it at 64 × 64 for Game Plan
and the match HUD. Removing the photo restores the silhouette. Projects
from the original editor still open, and packs without avatars remain in
the original format. A pack with avatars requires a v176 NRO or later.

## Native match scope

Ordinary Exhibition and local 2 Player expose the custom categories after
the built-in groups. The persisted league, team and player records are
independent of transfer data. At match time each custom side receives a
different native carrier and eighteen valid player slots. Player fields are
applied to Match and SquadEdit copies. The native carrier's ordinary roster
is reinstalled when it is selected as a regular club. The prototype does
not allocate new Player.bin entries and the stable package IDs are not the
IDs of the transient native slots.

The roster starts in a 4-3-3 layout. The role and position set on each
starter are published through the native formation, and editable Game Plan
copies retain their order at kickoff. Target OVR supplies the displayed
rating and the initial shared attributes. Other abilities still derive from
the chosen native slots. Hair and face choices use the catalog already read
by Story. The hub chooses an outfield starter per side and renders their
selected kit, face and hair with the native idle poses. Portraits use the
uploaded avatar where present and the neutral silhouette otherwise.

The match-local team copy publishes the custom full name and name code.
The kickoff banner uses the custom crest. Named player and team cues on a
custom side use the native missing label path, which preserves generic
commentary. The player compositor uses the selected 256 × 384 cloth data
for the two outfield and two goalkeeper slots before drawing shirt numbers.
The scene journal records package admission and custom cloth composition.

## Test sample

Choose Nusantara League and select Garuda Jakarta versus Samudra Surabaya.
In Exhibition use one controller, then repeat the same fixture through
2 Player with both controllers assigned. Verify the crests, 11 starters and
7 reserves per side, a bench change, distinct kit selection, kickoff and
rematch. The first suggested kit check uses blue Garuda and teal Samudra.

The Windows bundle can produce the same sample in either editor or command
line mode. Source entry points are `tools/cyol_editor.py` and `tools/cyol_pack.py`.
