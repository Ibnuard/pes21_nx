# Game Plan assignment identity and native taker mapping — v124

The custom Positions page previously treated its five taker rows as native
enum values 0–4. The supported PES21 runtime has six taker slots, including
the second free-kick taker. Consequently the editor could display one player
under a label while assigning that player to a different event in the match.

The shared mapping now uses the native menu's actual enum lookup:

| Editor label | Native taker enum | MatchPlanSettings byte |
| --- | ---: | ---: |
| Captain | — | 49 |
| Right corner kick | 4 | 44 |
| Left corner kick | 3 | 43 |
| Long free kick | 0 | 40 |
| Short free kick | 1 | 41 |
| Penalty kick | 5 | 45 |
| Attacking defender 1–3 | — | 46–48 |

Byte 42 is the native second free-kick assignment. It remains native-owned
and is preserved when editing these rows. Reads, initial picker focus and
confirmation writes share the same mapping in every mode and both sides.

Presets also need to preserve player identity across roster bootstraps.
Native MemberIds are storage slots. All Game Plan snapshots now bind them to
the saved player's identity, using the existing three-byte marker already
used by Manager League plans. Restore remaps the complete order-to-member
table (bytes 0–39), all six takers (40–45), attacking defenders (46–48), and
captain (49). Strategy flags at bytes 50–51 are unchanged.

Older ordinary presets without markers can recover their original MemberIds
from the native order-to-member table stored in that same preset. Incomplete
or contradictory metadata is rejected before any settings bytes are changed.
The caller's shared native squad transaction handles rollback after failure.

## Evidence and verification

The owned native library used for this audit has SHA-256
`a27939569d6013502873076b517e8bc0d9f63cabacd17d944d88a8b1dcc8d187`.
Local ELF/Capstone inspection and bounded Unicorn execution established:

- `menu::GetSetPieceTaker(ListElementKind)` at `0x0698c0f0` reads the native
  table at `0x081e007c`; its five menu rows map to 4, 3, 0, 1, 5.
- `SquadData::SetSetPieceTaker` at `0x06d34fbc` and its member getter at
  `0x06d34e68` use all six consecutive settings slots. The test executes both
  methods for every enum and verifies the written/read MemberId.
- `DecideKicker` at `0x06d7ca14` handles enum 2 separately as the second taker.

This is local shell evidence from the supported ELF, not a retained REA
Evidence record. The configured Ghidra provider was unavailable; no engine
installation or target-library modification was needed.

`tests/test_gameplan_roles_v124.py` executes the production C functions for
both sides, marked and legacy presets, changed MemberId layouts, penalty and
second-taker preservation, and rejection without partial writes. All five host
cases fail against the pre-fix production functions and pass after the fix.
Two optional native-fixture cases cover eleven native enum subcases. The
Manager League bridge fixture now models all six taker slots and the complete
native order-to-member map rather than treating byte 45 as unused.

These checks verify native leaf semantics and host integration. Final
in-game event selection and full match lifecycle still require Switch testing.
