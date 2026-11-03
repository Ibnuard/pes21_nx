# COM defence and native input audit v130

This change repairs two native input boundaries and protects the configured
COM difficulty in local matches. It does not copy Football Life gameplay
payloads, raise player attributes, or force defenders to chase every frame.

The local evidence source is the compatible `dist/pes21_nx/libUE4.so`, SHA-256
`a27939569d6013502873076b517e8bc0d9f63cabacd17d944d88a8b1dcc8d187`.
REA had no configured Ghidra/IDA provider. Analysis used bounded ELF reads,
Capstone and small ARM64 Unicorn executions. Proprietary code and raw output
remain in ignored `local-debug/com-defence-v130`.

## Confirmed input layout defect

`native_pad_lab.inc` reversed two pointers in `ThinkUnitInputData`. The exact
native layout is:

| Structure | Offset | Meaning |
| --- | --- | --- |
| `CommandPlayerInputData` | `0x10` | `CursorData*` |
| `CommandPlayerInputData` | `0x18` | `PadAccessor*` |
| `ThinkUnitInputData` | `0x08` | `PadAccessor*` |
| `ThinkUnitInputData` | `0x10` | `FeintCommand` vector pointer |
| `ThinkUnitInputData` | `0x18` | `CursorData*` |
| `ThinkUnitInputData` | `0x20`, `0x24` | cursor number, player number |

The old binding treated the first eight bytes of the cursor record as a pad
accessor and wrote its input-unit pointer there during the native callback.
It also wrote a pad number sixteen bytes past the actual accessor address.
Restoring the first pointer after the callback did not make these temporary
native reads valid. Action observation and post-update routing used the same
wrong cursor offset. `friend_press.inc` already used the correct layout.

The correction changes those four pointer reads and gates installation on the
complete native conversion-constructor fingerprint. The P1/P2 binding policy
and scoped restoration remain unchanged. AWAY is still excluded from this
controller binder in one-player mode; this finding is not evidence that the
wrapper injected a human pad into COM.

The penalty-control fallback also reads the cursor at `+0x18` when the input
has no valid player number. Valid player numbers still determine the side
first. A host test executes the production callback with conflicting cursor
and accessor bytes, including null and invalid-player inputs.

An independent oracle executes the native command-input constructor, then
the real `ThinkUnitManager::Exec` and its conversion constructor up to the
actual `ThinkUnitList::Update` call. Both HOME/P1 and AWAY/P2 yield the layout
above. A native `PadAccessor::IsPress` then follows the real input-unit
pointer. This avoids validating a manually invented fixture against itself.

## Complete COM ownership transition

The v120 callback established CPU ownership for team predicates with pad `-1`
and CPU flag `1`. However, `CommandPlayer::SetCursorPlayer` has another gate:
a CPU cursor whose personal input ID is below 32 still enters cursor-command
generation. Native `CursorData::ChangeCpu(true)` retires that ID as well as
setting the CPU/pad fields and transition flags.

`source/com_defence.inc` now invokes the native transition on mixed-state
AWAY records after cursor loading and at the later command-dispatch boundary.
It leaves already valid CPU records alone. It preserves the selected player,
support settings, every HOME cursor, inactive modes, and two-player matches.
The original command dispatcher retains all coach, spectator, goalkeeper,
invalid-player and restart decisions.

An actual ARM64 oracle reproduces command dispatch with CPU `1`, pad `-1`,
personal ID `0`, and selected player `15`. After the native transition, the
same dispatcher returns before `ExecCursorPlayer`; player `15` remains
selected. This proves the mixed-state dispatch defect. It does not prove
that every reported passive defender had that ID on hardware, nor that every
command emitted by this branch would ultimately override the CPU actor.

Local Exhibition gives the human native HOME ownership. Cup and League swap
the sole human fixture participant to native HOME. Master League similarly
maps an away manager fixture into native HOME. The correction relies on these
existing local-mode mappings, not on a universal assumption that AWAY is CPU.

## Difficulty and budget guard

The selected levels are native `CpuLevel` 0 through 6. `ComLevel` stores these
in hundredths, so Legend is 600. `TeamAIInfo::GetComLevel` returns zero when
its `IsCostOver` bit is set, without changing the stored level. Actual ARM64
tests demonstrate this for all seven levels.

The wrapper's local modes borrow MyClub setup but have no squad-budget rule.
The adapter therefore suppresses a requested budget penalty only when all
of the following hold:

- The custom local native-pad route and match settings are armed.
- The session is one-player.
- Native `SetComLevel` has identified this exact object as AWAY in the current
  fixture, and it is not also the recorded HOME object.

Unknown objects, native/unarmed modes, human objects and two-player sessions
receive the original value. Raw difficulty is always passed through unchanged;
there is no global Legend override. Bindings are retired by
`com_defence_prepare_match()` at the shared native-pad reset boundary, including
bootstrap, Strategy Play, rematch and menu return. No retired pointer is
dereferenced. Pointer publication uses atomic loads/stores.

The runtime log records configured, stored and effective values, plus requested
and applied budget flags, with a small per-fixture limit. Example:
`configured=6 stored=600 effective=600 cost_requested=1 cost_applied=0`.
This is a preventative correction of a proven native penalty contract;
the user's hardware report has not yet shown that the penalty was active.

## Defensive AI and FL26 comparison

The native competitive `GetCheckLevel` routine returns 5. The inspected
`TeamDefence` and `PlayerDefence` paths therefore do not have a disabled
mobile check-level switch. They retain native marking, cover, press and action
selection. Their possession byte at `TeamAIInfo+0x255` is **offence state**,
not human ownership; the adjacent `+0x254` is attack direction.

The differing first byte of the PC/Mobile `press.o` constant block is named
`highBallPressSpeedAdjust` by the native text loader. It is not a general
"enable pressing" switch. Equal parameter-block sizes also do not establish
that all FL26 settings can safely be transplanted. See
`FL26_GAMEPLAY_COMPARISON_V130.md` for the separately scoped data comparison.
No such constants are changed by this adapter.

## Hook boundaries

| Routine | Native address | Size | FNV-1a |
| --- | --- | --- | --- |
| `CommandPlayerInputData` constructor | `0x668fd9c` | 64 | `8180b6c9` |
| `ThinkUnitInputData` conversion constructor | `0x66902fc` | 180 | `38af9897` |
| `ThinkUnitManager::Exec` | `0x6697750` | 636 | `c803d519` |
| `CursorData::ChangeCpu` | `0x67feb64` | 80 | `4b2b8a2b` |
| `CommandPlayer::SetCursorPlayer` | `0x668e988` | 388 | `0ff9a70d` |
| `TeamAIInfo::SetComLevel` | `0x6829560` | 12 | `c6afee6c` |
| `TeamAIInfo::SetIsCostOver` | `0x6829590` | 16 | `a2d0efa0` |
| `TeamAIInfo::GetComLevel` | `0x6829524` | 60 | `e3cc157f` |

`install_com_defence` checks seven complete bodies and three PLT entries before
installing any detour. The original exported bodies stay callable. An ABI
mismatch leaves the COM adapter inactive. Install before the native-pad adapter;
invoke `com_defence_cursor_info_ready` before its existing one-player scan.

## Validation and remaining hardware work

Focused command:

```powershell
python -m pytest tests/test_com_defence_v130.py tests/test_native_pad_routing.py -q -p no:faulthandler
```

Result: **15 passed**, including the native ABI/dispatch/difficulty oracles and
the real host-compiled adapters. The corrected pad fixture checks cursor bytes
during and after the callback, P1/P2 histories, restoration, and no COM binding.
Ownership tests cover repeated loading, later cursor changes, invalid indices,
missing registry, inactive/2P/human preservation, AI pointer aliases, mode
changes, rematch reset and all seven configured difficulty levels. Missing
optional native inputs are reported as unavailable tests.

Switch acceptance still needs a controlled Legend comparison across possession
changes, active defender selection, goalkeepers, corners, halftime and rematch,
followed by 2P and a return to 1P. Check the new difficulty log at the same time.
These bounded tests establish routing and contract corrections, not a complete
match simulation or a measured increase in defensive aggression.
