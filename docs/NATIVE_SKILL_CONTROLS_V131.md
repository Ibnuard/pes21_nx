# Native directional skills — v131

v131 makes the existing native directional skills usable while LS remains held
for dribbling. It retains the v130 scheduler and the game's native skill,
animation, ability, assist, and ball-state decisions.

## Player controls

Use a controller with both sticks. While possessing the ball, keep steering
with **LS**, release **ZR**, and **flick RS** toward the desired side of the
player. Return RS to neutral before the next flick. Forward, sideways, and
backward requests use the original native semi-auto entries; native Auto
Special Techniques chooses an eligible variation. Directions depend on player
facing and the native camera conversion, rather than always meaning screen up.

The original RS-then-new-LS gesture and double-click **R3** heel-lift request
remain available. Existing **Y then B** shot feint, **A then B** lofted-kick
feint, **ZR + Y** controlled shot, **L + Y** chip, and **R + ZR** super cancel
retain their priority. Do not hold a face button while attempting an RS skill.

This does not expose or force the game's Auto Special Techniques setting.
Its default is ON, which filters several manual skill kinds. A flick requests
a directional native skill; it does not guarantee a named trick or bypass a
player's abilities. Rendered skill variety still requires Switch acceptance.

## Why v130 felt limited to R3

The physical RS axes were already correct. The native semi-auto command table
requires an RS CLICK followed by an LS CLICK. A player who continuously holds
LS while dribbling never creates that second transition. R3 uses a separate
button-history sequence, so its successful execution did not prove that the
directional gesture worked during continuous dribbling.

The regression test now compiles the actual wrapper HID mapper, input emitter,
Cobra pad packer, and pad-prime code. It then executes the real ARM64
`PadInputUnit::Update`, Cobra axis/button readers, history reader, command
recognizer, native assist getter, and Feint Main. Held LS plus fresh RS fails
with the original table; releasing and re-pressing LS succeeds. Changing only
the native LS predicate to PRESS_INTERVAL permits the practical gesture.

## Scoped implementation

`source/native_skill_controls.inc` installs a guarded Feint Main vtable wrapper.
The scheduler still admits kind 25 only for a local live attacking player,
after kick actions and before continuous Dribble. No new gameplay command is
fabricated.

The sampler observes the genuine native ring after each local-pad sample. An
RS transition across the command builder's **0.8** power threshold, with LS
already above that threshold, arms one possible adaptation. The earlier 0.7
threshold would consume a gradual flick before native recognition accepted
it; a regression exercises 0.75 then full deflection.

For that exact admitted unit/input/sample, the wrapper copies the native
command vector into reusable storage owned by the pad. Only matching native
semi-auto kinds 2–5, with the original three-step RS CLICK / LS CLICK /
ZR-neutral signature, receive LS PRESS_INTERVAL instead of LS CLICK. All
other bytes, angles, windows, order, output kinds, and mirror flags stay intact.
The command table is never edited in place.

The synchronous call owns a **0x68-byte** copy of ThinkUnitInputData and a
one-pointer PadAccessor backed by that pad's real sampled history. The guarded
Main consumers read only this history pointer. No shared input, accessor,
history, or support-setting object is overwritten. The native Main stores
its selected kind, mirror flag and angles, not these temporary pointers.
Per-pad storage is about 29 KiB; copying occurs only for a qualifying flick,
with no frame-time allocation. Reentry falls back to the unmodified original
call. Holding RS cannot repeatedly apply the relaxation.

Integration in `native_pad_lab.inc`:

- `native_skill_controls_sampled(pad_no, unit)` runs after genuine native
  sampling and after publication of the canonical local-pad unit.
- `native_skill_controls_reset()` runs at the native pad reset boundary,
  discarding match ownership and sample admission for both pads.
- The existing candidate signature is unchanged. It records exact local
  unit/input ownership and rejects kicks, held face buttons, defence, and
  set pieces. Main rechecks the current cursor's human ownership before using
  the adapted copy.

The original direct Main entry is saved before the vtable write; the wrapper
does not call through its own patched slot. Wrong native bodies, missing
symbols, short mappings, or another hook owning that slot disable installation
without guessing another ABI.

## Native evidence

Compatible local `dist/pes21_nx/libUE4.so` SHA-256:
`a27939569d6013502873076b517e8bc0d9f63cabacd17d944d88a8b1dcc8d187`.
Ghidra/IDA were unavailable. These findings use bounded ELF/relocation reads,
Capstone, and ARM64 Unicorn execution. Raw diagnostics remain ignored under
`local-debug/native-skills-v131`; no game payload is committed.

| Contract | Native evidence |
| --- | --- |
| Main pointer slot | Feint vtable `0x93a7940 + 0x58` resolves Main `0x66aa938`; object vptr is vtable +16, so virtual Main is vptr +`0x48`. |
| Actual dispatch | `ThinkUnitBase::Exec` `0x66903b0`, 176 bytes, FNV `e396e4a2`, loads vptr +`0x48` and forwards the same input and previous kind. The test executes this dispatch. |
| Input lifetime | Manager Exec `0x6697750` uses one stack ThinkUnitInputData for ListUpdate and subsequent UpdateThinkUnits. Full input constructor `0x66902fc`, 180 bytes, FNV `38af9897`, writes through +`0x60`; aligned extent is `0x68`. |
| Main and recognizer | Main 1364 bytes / FNV `11c401c5`; IsCommandEntered `0x6813ca0`, 3752 bytes / FNV `110ce3ba`. |
| Accessor | IsPress `0x68135d0`, 64 bytes / FNV `e7f3ea89`, and the recognizer read PadAccessor[0] as the native PadInputUnit pointer. |
| History layout | Get `0x6818fa0`, 32 bytes / FNV `16645783`: 100 records of 20 bytes, head at +`0x7d0`; LS and RS powers are record +8 and +16. |
| Real physical sampling | PadInputUnit Update `0x6818bc4`, 940 bytes / FNV `53125872`; Cobra GetAxis `0x77dd404`, 144 bytes / FNV `3d1af438`. |
| Native vector and threshold | Command builder `0x6689f98`, 2212 bytes / FNV `6d90e020`: inline entries are `0x124` bytes and steps 28 bytes; stick threshold constant `0x7ea4038` is 0.8. |

The installer also retains the guarded v130 list/work constructors. With the
original mirror-enabled table ordering, opposite side inputs can return the
same native kind with a different mirror flag. Tests preserve that native
result instead of changing the output to match a guessed animation name.

## Verification and remaining acceptance

Run:

```text
python -m pytest tests/test_native_skill_controls_v130.py tests/test_native_skill_controls_v131.py tests/test_native_pad_routing.py -q
```

Result for the compatible local runtime: **75 passed**.

Coverage includes all four physical RS directions, immediate and gradual
flicks, P1/P2 transport and sample ownership, actual native Main output `0x5c`,
held-RS nonrepeat, original gestures, reset/rematch, CPU ownership changes,
defence/setplay, kick/face-button exclusion, command-table immutability,
temporary input extent, reentrant call-through, and installer guards. The
native oracle maps less than 1 MiB; optional local runtime/Unicorn absence
produces an explicit test skip.

The physical two-pad fixtures each use an isolated native single-player
registry context to test command recognition; they do not emulate a complete
two-player match. Full live-match scheduling and rendering still need device
acceptance. Test both pads with a skilled and ordinary player, held-LS front,
side and backward flicks, R3, passing/shooting, defence, set pieces, rematch,
and Mini Soccer. Successful native command output is not a claim that every
player will display every animation.
