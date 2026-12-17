# FootballNX v182 commentary languages

## Installation

Keep the existing English installation, including the Download directory,
the loose manifest and FootballNX.assets. Merge the v182 overlay into
`switch/pes21_nx` on the FL27 roster build `5751fb78acb52b65`.
Upgrading from v180 or v181 requires replacing both the NRO and Arabic.cpk.
The overlay includes the existing ArabicControl.cpk for fresh installations.

- `pes21_nx.nro`
- `Commentary/Arabic.cpk`
- `Commentary/ArabicControl.cpk`

In Settings, select **Commentary Language**, choose **Arabic** with the
directional buttons and fully close and reopen FNX. English is the default.
The setting uses `commentary_language` in pes21_nx.cfg with 0 for English and
1 for Arabic. The choice does not change the menu language, graphics preset,
volume, save records or squad IDs. Both languages use the existing mobile
English sound namespace. Missing or incompatible pack metadata leaves the
English path active. The pause menu continues to control volume.

## Startup fix in v182

The v181 Switch log confirms both Arabic archives were bound. The team and
player banks mounted, then the primary dialogue bank returned -1. The two
remaining bank fingerprints had already changed. The v181 converter placed
the next child table only 16 bytes after the start of the blob pool. The
mobile dialogue reader expects 32 zero bytes there when opening an empty
synthesis table. The new converter preserves the mobile layout, aligns each
child and the outer bank to 32 bytes, and retains the spacing between the
stream work area and its index. The v182 metadata check rejects v180 voice
data before binding. The sound recordings and their cue assignments are
identical across the two packs.

## Switch routing and diagnosis

A v180 Switch log with commentary_language set to 1 showed two loads of
the five English ACBs. Their sizes were 4394368, 6262016, 207168, 97664
and 18752 bytes. The old log labelled each mount using the selected language.
It did not identify the loaded ACB. The log cannot distinguish which I/O
backend opened the English file.

On the supported mobile build both AttachSoundCpk paths call the same
criFsBinder_BindCpk entry. v181 selects the physical Arabic voice and control
files at that entry, before CRI chooses filesystem or Android asset I/O and
before the LooseCpk expansion mapping. Both use a null source binder while
keeping native destination, work area, bind ID and priority handling. English
and unrelated paths keep normal routing. The read-only Android asset fallback
also resolves the same pair. Only exact mobile English filenames qualify,
ignoring ASCII case and accepting both directory separators.

Check scene-runtime.log after a fresh launch and Kick Off.

1. The boot message confirms selection and package verification only.
2. Look for successful binds of Arabic.cpk and ArabicControl.cpk. A zero
   return means the bind request was accepted.
3. Each bank log compares the incoming ACB size and a 256-byte prefix
   fingerprint before the native mount. For example,
   `bank=Arabic 20_MAIN.awb acb=230208 mount=0` identifies the Arabic main bank.
   `bank=English` or `bank=unknown` warrants checking the preceding bind lines.
4. The first recognized Arabic HCA header accepted by the decoder is
   reported once on the game thread. This does not measure audible output.

An isolated local test of the mobile CRI header reader and binary search
found all 17 voice and 3 control entries at the expected offsets and sizes.
Switch playback remains a device test.

## Arabic conversion

The local FL27 dt41 Arabic archive contains 38,856 direct waveform cues in
three banks. Its dt43 control tree XML matches the mobile tree. The ordering
of all 259 named RC trees and their version 2021 node headers match the
mobile dt530 update. The older mobile dt510 archive contains a different
version of that graph. Both Arabic output archives therefore carry the same
adapted dt43 control data so load priority cannot select the old graph.

The converter changes the speaker prefixes in the last RC string pool in
place. Zero padding keeps every original byte offset valid. It rebuilds
five mobile ACBs with streaming AFS2 archives. A1, A1C and A1A1C dialogue
map to the A1, B1 and A1B1 banks respectively. The event and variant
suffixes stay intact. The mobile version record and corporate members
come from the local mobile installation.

| Bank | Recordings | Coverage |
| --- | ---: | --- |
| 00_TEAM | 495 | 132 teams |
| 10_PLAYER | 7,762 | 1,689 players |
| 20_MAIN | 3,852 | Primary voice |
| 30_MAIN | 2,132 | Secondary voice |
| 40_MAIN | 129 | Combined voice |

All 6,113 unique spoken labels referenced by dt43 resolve to main cues.
The pack omits other unused main recordings. Team names require an exact
roster match and a direct logical team ID. Player calls require a matching
BaseId, fingerprint, source identity evidence, active registry entry,
transfer assignment and unique full native ID within the proven 18-bit
range. The Arabic exclusion list is respected. Unverified calls and
context-specific league variants stay out. Custom sides, Story's temporary
player and high IDs that could alias an unrelated owner's cue take the
missing-name path. English commentary deltas remain disabled in Arabic.
The structural Match checks still run before Kick Off.

## Validation

The converter reads back both CPKs and compares every member against the
constructed buffers. The runtime checks the roster, native hooks, file
sizes, control archive, ACBs, index, config and directories once at startup.
It skips hashing the large streaming payload during boot. A sorted table
of 13,624 distinct plaintext HCA header hashes occupies the former dummy
entry. Only matching 96-byte headers use the local plaintext decoder policy.
No original game audio is linked into the executable.

Run the following from the repo with the local FL27 Data directory, current
offline migration folder and matching identity plan. Keep all proprietary
inputs and outputs outside the public tree. Changes to any pinned metadata
require a matching runtime review and rebuild.

```powershell
python tools/stage_arabic_commentary.py --data $fl27Data --mobile dist/pes21_nx/Download/dt510_mobile_eng_all.cpk --migration $migration --plan $identityPlan --output local-debug/arabic-v182/Commentary/Arabic.cpk
$env:PESNX_ARABIC_COMMENTARY = "local-debug/arabic-v182/Commentary"
python -m pytest tests/test_arabic_commentary.py -q
```

The local v180 checks resolved all 14,370 headers and all main dialogue
references. FFmpeg decoded three non-silent recordings per bank. The
isolated mobile HCA packet reader preserved 5,883 frames across those
15 samples. On Switch, check the `commentary` lines in scene-runtime.log,
listen through kickoff, goals, saves, half time and full time, start another
match, then switch back to English and restart. Device playback and event
timing still require confirmation.

## Local English comparison

The PC dt41 and Mobile dt510 archives both have five ACB and AWB pairs.
PC dt43 contains the control tree and RC configuration. The English tree
matches the Mobile tree byte for byte. The RC configurations differ.
All sampled team and player cue rows use reference type 1 on PC and type 3
on Mobile. See [the earlier player adapter](PLAYER_COMMENTARY_V53.md).

| Bank | PC cues | Mobile cues | Matching names |
| --- | ---: | ---: | ---: |
| 00_TEAM | 2,806 | 45,450 | 1,574 |
| 10_PLAYER | 44,854 | 64,000 | 24,249 |
| 20_MAIN | 6,329 | 4,953 | 3,260 |
| 30_MAIN | 3,557 | 2,176 | 1,564 |
| 40_MAIN | 227 | 329 | 50 |

Team and player comparisons use exact names. Main comparisons omit the first
language prefix (EN on PC, E on Mobile). These counts indicate potential
matches only. They establish neither equivalent events nor Arabic coverage.
