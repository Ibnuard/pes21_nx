# Newly saved Game Plan preset restore — v126

The user confirmed that presets saved by the current build also failed to
load. This is not limited to obsolete preset files. A fresh 26-player squad
reproduces the failure through the production snapshot, disk storage, identity
rehydration and restore functions.

## Confirmed failure

The native settings contain a forty-entry appointment table, but only the
first eighteen entries describe registered squad MemberIds. The wrapper's
roster bootstrap writes every available roster index to `Coach + 0x218`.
A 26-player squad therefore has values 18–25 in settings bytes 18–25 even
though these reserves have no registered MemberId.

The v124 rekey validation treated all forty entries as registered MemberIds.
It rejected the first value 18 during every fresh restore of this roster. The
same shared path also rejected a Master League current plan on the second
office opening. Earlier host fixtures filled the reserve tail with `0xff`,
so they missed this native state.

The fix rekeys only the registered order entries and player duties at bytes
40–49. It retains the current native roster tail after lineup replacements;
the saved tail may belong to an earlier roster ordering. Flags 50–51 are
unchanged. Player-identity validation, canonical storage, native transaction
rollback and scoped save compatibility remain in force. This corrects the
v124 role audit's description of the entire forty-entry table as MemberIds.

## Native evidence

The optional legally supplied ELF has SHA-256
`a27939569d6013502873076b517e8bc0d9f63cabacd17d944d88a8b1dcc8d187`.
Local ELF/Capstone inspection established the actual transfer chain:

- `matchPlan::Data::SetupDataFromTmpdbMatch` at `0x07d7bf9c` transfers the
  complete settings from `Coach + 0x218` to `CommonData + 0x1b4`.
- `CommonDataInfo::GetMatchPlanSettings` at `0x07d7a0bc` and
  `SquadEditUtility::LoadSquadDataFromMatchPlanData` at `0x07d788cc` carry
  these settings into `SquadData::SetMatchPlanSettings` at `0x06d2facc`.
- The setter preserves all forty appointment values. `GetSquadMemberId`
  at `0x06d2fddc` and `GetSquadOrderNo` at `0x06d3132c` search the eighteen
  registered member keys, not the full reserve roster.

This is local shell evidence, not a retained REA Evidence record. Ghidra was
unavailable in the configured provider. No proprietary bytes or raw native
disassembly are included in the repository.

## Separate native return-buffer correction

`SquadData::GetMatchPlanSettings` at `0x06d2f9c0` writes 56 bytes to its
caller-supplied return buffer, including four cleared trailing bytes. The
wrapper type previously reserved only 52. It now provides all 56 bytes,
while preset files continue to serialize exactly the original 52 logical
bytes. Restore initializes the additional native padding before use. The
`GameplanPreset` disk layout and checksum payload remain 1,152 bytes.

This ABI mismatch is independently verified, but it is not presented as the
proven cause of the observed load refusal. The inspected v125 snapshot code
reused larger formation scratch storage, whereas the invalid reserve-tail
validation reproducibly rejects the new preset itself.

## Verification and limits

`tests/test_gameplan_preset_roundtrip_v126.py` exercises actual production
snapshot, scoped write/read, canonical player-ID recovery, replacement,
settings rekey and restore. Its four cases load immediately, load after a
new session with different native keys, load after starter/reserve edits,
and restore through the office path. Each preserves all assigned duties,
formations, tactics, current native reserve data and the opposing squad.
Replacing only the corrected gate with its pre-v126 implementation causes
all four cases to fail at restore; all four pass with this fix.

`tests/test_gameplan_preset_native_v126.py` executes the actual compatible
ARM64 getter and setter under Unicorn with a full reserve tail. It checks
every logical settings byte, the four trailing native bytes and a canary
after the production return type. The native fixture is optional and skips
clearly when the compatible owned library or tooling is absent.

The updated existing role, restore-boundary and Manager League fixtures now
model the current native settings snapshot. Office reopen tests and the
independent ready-squad admission correction are documented separately in
[Master League reopen v126](MASTER_GAMEPLAN_REOPEN_V126.md).

These checks cover native leaf semantics and host integration, not a full
Switch session. Device acceptance still needs save/load after a restart,
reserve replacements, assigned set pieces, and repeated office opening.
No backend or player-database update is required for this correction.
