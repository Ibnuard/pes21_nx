# Native controller skills — v130

The classic controller scheduler omitted `match::pad::ThinkUnitFeint` even
though both stick axes already reached each local player's native input history.
v130 admits that existing unit immediately before native Dribble. It does not
generate an animation, insert a synthetic button sequence, or change a player's
skills or native assist setting.

## Controller behavior

Directions below are relative to the player's facing direction. RS means right
stick, LS means left stick, and R3/L3 mean clicking those sticks. These require
a controller with both sticks; a single sideways Joy-Con cannot supply this
full input vocabulary.

| Input | Native request and conditions |
| --- | --- |
| Flick RS, then flick LS toward the exit direction | Directional native skill. The default native Auto Special Techniques setting chooses an eligible variation. Forward, side, and backward RS gestures have distinct native entries. |
| Double-click R3, with ZR released | Heel-lift request. The second press is the recognition edge; the native interval is 0.4 seconds. Native gameplay still decides whether the player can execute it. |
| Hold ZR while charging Y | Existing controlled/finesse shot option; no new remapping. |
| Hold L while charging Y | Existing chip/lob shot option; no new remapping. |
| Start Y, then B before kicking | Existing shot feint. Ordinary B remains short pass. |
| Start A, then B before kicking | Existing lofted-kick feint. |
| R + ZR | Existing super-cancel priority remains ahead of directional skills. |

The compatible native command table also contains manual requests for L3 body
feint, RS side then LS double touch, RS back then LS draw/open-close, opposing
diagonals for in/out, and ZR plus an RS rotation for roulette. These are **not
unconditional default controls**: native Auto Special Techniques filters some
manual kinds. The wrapper currently has no exposed Auto Special Techniques
toggle. The native support constructor sets it to ON; this change preserves
the actual loaded preference. Player ability, ball state, facing, timing, and
animation eligibility can select a variation or prevent execution.

## Integration and preservation

`source/native_skill_controls.inc` exposes:

- `native_skill_controls_install(so_module *)`: validate native bodies and bind
  the optional Feint vtable; return zero and leave the old route on mismatch.
- `native_skill_controls_candidate(list, input, previous, cobra_buttons,
  live_attack, live_defence, live_play)`: return native kind 25 or zero.

The existing scheduler owns local-pad and CPU admission. The candidate is added
only on the live attacking route, directly before the Dribble conversion. It
rejects held face buttons, preceding short/loft/through/shot units, defensive
contexts, and nonplay contexts. Existing shot/pass power, kick feints, super
cancel, set pieces, UI, and penalty routing retain their earlier priority.
Admission reads the current list's own object and the current input's actual
command vector. It stores no per-match history or borrowed P1/P2 object.

## Native evidence

Target: locally supplied `dist/pes21_nx/libUE4.so`, SHA-256
`a27939569d6013502873076b517e8bc0d9f63cabacd17d944d88a8b1dcc8d187`.
Ghidra/IDA were unavailable. Evidence below comes from bounded ELF relocation
reads, Capstone, and ARM64 Unicorn execution; no decompiler output is committed.

| Native contract | Evidence |
| --- | --- |
| Feint unit kind 25, object at list + `0x770` | `ThinkUnitList` constructor `0x6691964` writes pointer slot `0x3cc0`, equal to table `0x3bf8 + 25*8`. The actual constructor is executed in the test. |
| Native no-PadId sentinel 36 | Work constructor `0x6691da0` writes 36 at object +8. Feint is recognized by command histories, not one assigned button. |
| Exact Feint vtable | GOT `0x95aea90` resolves `_ZTVN5match3pad14ThinkUnitFeintE` at `0x93a7940`; work construction writes its address +16 at object +0. |
| Input structure | `ThinkUnitInputData` constructor `0x66902fc` places PadAccessor at +8, command vector at +`0x10`, and CursorData at +`0x18`. The scheduler must use these native fields, not reversed fixture fields. |
| Command selection | `ThinkUnitFeint::Main` `0x66aa938`, 1364 bytes, FNV-1a `11c401c5`; successful native requests return `0x5c`. |
| Native recognition | `PadAccessor::IsCommandEntered` `0x6813ca0`, 3752 bytes, FNV `110ce3ba`; reads native 100-sample ring through `PadInputUnit::Get` at `0x6818fa0`. |
| Default assist | `SupportSetting` constructor `0x6826a10` and getter `0x6826e78` yield ON; Main filters manual kinds while retaining semi-auto and heel-lift requests. |
| Physical mapping | Actual wrapper `native_lab_map_hid_buttons` plus native KeyConfig Init `0x68065d0`, default assignment `0x6806c48`, and Type1 `0x6806e9c`. Native L1/R1/L2/R2 map to Switch L/R/ZL/ZR; native L3/R3 map to stick clicks. |
| Existing shot modifiers | `ThinkUnitShoot::UpdateOptionMain` `0x669bcb0` uses native L to add chip flag `0x10` and native ZR to add controlled-shot flag `0x08` while shot is held. |

The original local `common/match/constant/constant_match.bin` inside the current
patch OBB's `dt270_mobile_all.cpk` contains the 35-entry `feintCommand.o` table.
Its command names, gesture ordering and timing were checked against the native
builder `Command::InitAfterReload` at `0x6689f98`. Extracted payloads and raw
diagnostics remain ignored under `local-debug/native-skills-v130`.

The installer also guards the complete List and Work constructor bodies:
1084 bytes / FNV `1fa002cb`, and 6840 bytes / FNV `a57f8bea`. It performs no code
patching itself. Missing symbols, truncated ranges, wrong bytes, missing command
tables, wrong vtables, or another list's object leave the existing route intact.

## Verification and limits

`python -m pytest tests/test_native_skill_controls_v130.py -q`: **32 passed**.

The bounded oracle maps under 1 MiB. With the actual native default assist,
actual native registry getters, PadAccessor, command recognition, and Feint
Main, double R3 returns `0x5c` / kind26 and RS→LS returns `0x5c` / kind2.
Neutral input returns no action. Manual double touch is rejected with assist
ON and accepted with assist OFF. Holding L preserves its existing action.
Only the external constant-data lookup is mocked in the Main fixture; command
recognition and assist filtering execute original instructions. Separate tests
cover missing second clicks, wrong directions, blocked modifiers, P1/P2 object
ownership, rematch reuse, no memory mutation, installer guards, and physical
button mapping. Root scheduler tests cover admission order and CPU/setplay
exclusion around this adapter.

These tests prove command recognition and dispatch, not rendered animation or
every player-specific eligibility case. Switch acceptance must exercise both
players, ordinary match/rematch, Mini Soccer, defense, set pieces, and held shot
power. Optional native tests clearly skip when the compatible local runtime or
Unicorn is unavailable.
