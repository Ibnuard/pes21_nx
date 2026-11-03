# Local FL26 gameplay comparison for v130

The user's installed FL26 gameplay data was compared with the exact Mobile
parameter archive paired with this wrapper. Some tables have the same layout
and contents, but neither that similarity nor the shared PES lineage establishes
that the complete PC difficulty implementation can run on Mobile. V130 does not
replace the gameplay archive or transplant PC executable code.

## Evidence and provenance

This is a read-only comparison of locally supplied files. The supported Mobile
library SHA-256 is
`a27939569d6013502873076b517e8bc0d9f63cabacd17d944d88a8b1dcc8d187`.
REA had no configured Ghidra/IDA native provider during this investigation;
native code observations in the companion reports use bounded ELF/Capstone and
Unicorn analysis, not REA decompilation or a Switch capture.

The PC input is `Data/dt18_all.cpk` from the local FL26 installation:

- Size: 188,672 bytes.
- SHA-256: `18d1afe13b0bfe36183e8b37706ca9586c070bbff03d0692690c9193deb22a65`.

The Mobile input is the nested `Expansion/dt270_mobile_all.cpk` member of the
canonical local patch OBB:

- Size: 42,060,848 bytes.
- SHA-256: `336a98cd46b50f32b1ad3f4b22392f0cd86b4563848e5d58e678bcd28a11a5ee`.
- This digest matches the prepared runtime manifest, pair `e861c583ec78e9ae`.

The OBB was read through bounded member views; no OBB or CPK was copied into
an experiment directory. Only the relevant compressed parameter members were
decoded in memory, with declared-size and stream-completion checks. Tables
were compared by their named records, avoiding differences in padding.
Private scratch reports remain ignored; no game payload is shipped here.

The inspected Sider configuration enables only `livecpk/root`, which contains
no matching gameplay-constant overrides. Its enabled `matchset.lua` leaves
`m.difficulty = nil`. That rules out an override in those inspected files;
it does not prove that every component of the PC executable is unmodified.

## Named-record results

| Parameter table | Mobile records | PC records | Different records |
| --- | ---: | ---: | ---: |
| Match | 27 | 27 | 17 |
| Player | 36 | 36 | 18 |
| Team | 16 | 16 | 9 |
| Corner positioning | 10 | 10 | 0 |
| Penalty positioning | 5 | 5 | 0 |
| Shot ageing | 21 | 21 | 0 |
| Tutorial | 2 | 2 | 0 |
| Stadium | 83 | 84 | 1 added PC demo-area record |

The differences include difficulty curves, matchup, defence and cover records.
They do not establish which parameters cause the reported passive defender.
In particular, the differing first word of `press.o` is decoded by Mobile as
`highBallPressSpeedAdjust`; it is not a global switch enabling COM pressure.
Changing it on that assumption would be unsupported.

## V130 decision

The confirmed wrapper defect is handled at the native ownership boundary:
an AWAY cursor can have the CPU flag while retaining a valid personal input
identity. The native command-player dispatcher still accepts that stale
identity as a human control route. The COM correction uses the native CPU
transition instead of increasing player attributes or replacing parameter
tables; see [the COM report](COM_DEFENCE_V130.md) for the completed oracle and
scope guards.

Any later FL26 tuning port needs decoded field semantics, compatible units and
native consumers, plus controlled match comparisons. Copying an entire table
because its byte count matches is insufficient. V130 retains the existing
seven difficulty settings and the original gameplay parameter archive.
