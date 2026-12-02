from __future__ import annotations

import struct
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from convert_efootball10_players import write_bits
from fl27_roster_source import EDIT_ROSTER_OFFSET, EDIT_TEAM_OFFSET, read_edit_rosters
from pesdb import PlayerAssignment, TeamRecord, parse_pes21_assignments
from sync_fl27_transfers import Biography, match_players, match_teams, patch_membership, propose_moves


def test_edit_reads_displayed_shirts_and_detects_duplicate_members():
    data = bytearray(EDIT_ROSTER_OFFSET + 284)
    struct.pack_into("<H", data, 100, 1)
    struct.pack_into("<I", data, EDIT_TEAM_OFFSET, 123)
    struct.pack_into("<III", data, EDIT_ROSTER_OFFSET, 123, 789, 456)
    struct.pack_into("<HH", data, EDIT_ROSTER_OFFSET + 164, 1, 22)
    assert read_edit_rosters(data)[123] == [
        PlayerAssignment(789, 123, 0, 1), PlayerAssignment(456, 123, 1, 22)]
    struct.pack_into("<I", data, EDIT_ROSTER_OFFSET + 8, 789)
    with pytest.raises(ValueError, match="invalid EDIT roster"):
        read_edit_rosters(data)


def test_identity_reused_numeric_key_and_duplicate_candidates():
    mat = Biography("Matías Pérez", 150, 179, 1, 24, False)
    fake = Biography("Different Name", 150, 179, 1, 24, False)
    target = {500: fake, 600: mat}
    owners = {500: 70, 600: 133}
    assert match_players({70: mat}, target, owners)[0] == {70: 600}
    assert match_players({70: mat, 133: mat}, target, owners)[0] == {}
    assert match_players({70: mat}, {500: fake}, {500: 70})[0] == {}


def test_real_club_name_beats_reused_id_and_dotted_suffix():
    clubs = {10: {"display_name": "Botafogo", "physical_team_id": 20},
             11: {"display_name": "Buriram United F.C.", "physical_team_id": 21}}
    pc = {20: TeamRecord(20, "Other Club"), 30: TeamRecord(30, "Botafogo"),
          31: TeamRecord(31, "Botafogo FC"), 32: TeamRecord(32, "Buriram United")}
    rosters = {team: [PlayerAssignment(1, team, 0, 7)] for team in pc}
    assert match_teams(clubs, pc, rosters, {}, {})[0] == {10: 30, 11: 32}


def fixture():
    roles = [0] + [1] * 10
    clubs = {100: {"physical_team_id": 1000}, 200: {"physical_team_id": 2000}}
    records, assignment = {}, []
    for team, size in ((1000, 19), (2000, 18), (500, 18)):
        for slot in range(size):
            pid = team + slot
            row = bytearray(312)
            write_bits(row, 434, 4, roles[slot] if slot < 11 else 1)
            records[pid] = bytes(row)
            assignment.append(struct.pack("<IIII", pid, pid, team, ((slot + 1) | slot << 8) | 0x200000))
    tables = {"PlayerAssignment.bin": b"".join(assignment),
              "Tactics.bin": struct.pack("<IIIIII", 1, 1000, 0, 2, 2000, 0),
              "TacticsFormation.bin": b"".join(
                  struct.pack("<III", tid, role, (phase << 20) | (slot << 16) | 100)
                  for tid in (1, 2) for phase in (0, 1, 2) for slot, role in enumerate(roles))}
    return clubs, records, tables


def test_move_keeps_national_row_flags_and_blocks_empty_keeper_slot():
    clubs, records, tables = fixture()
    pid = 1003
    # Same identity also represents the national team in a distinct assignment.
    tables["PlayerAssignment.bin"] += struct.pack("<IIII", 99999, pid, 500, 50 | 18 << 8)
    event = {"native_player_id": pid, "from_team_id": 100, "to_team_id": 200, "fl27_shirt": 4}
    raw, accepted, held = patch_membership(tables, clubs, [event], records, {})
    before = parse_pes21_assignments(tables["PlayerAssignment.bin"])
    after = parse_pes21_assignments(raw)
    assert len(raw) == len(tables["PlayerAssignment.bin"])
    assert not held and accepted[0]["native_shirt"] == 19
    assert after[500] == before[500]
    assert pid not in {row.player_id for row in after[1000]}
    assert after[2000][-1].player_id == pid
    assert next(row for row in struct.iter_unpack("<IIII", raw) if row[0] == pid)[3] >> 16 == 0
    raw, accepted, held = patch_membership(tables, clubs, [{**event, "native_player_id": 1000}], records, {})
    assert raw == tables["PlayerAssignment.bin"] and not accepted
    assert held[0]["reason"] == "native_roster_constraints"


def test_unavailable_destination_and_unmapped_origin_do_not_remove_player():
    local = {1000: [PlayerAssignment(42, 1000, 0, 10)], 2000: [PlayerAssignment(24, 2000, 0, 10)]}
    clubs = {100: {"physical_team_id": 1000}, 200: {"physical_team_id": 2000}}
    pc = {9000: [PlayerAssignment(56, 9000, 0, 10)]}
    bios = {56: Biography("Test", 1, 180, 1, 19, False)}
    moves, held = propose_moves(clubs, {100: 9000}, pc, local, {56: 24}, {},
                                bios, {42: bios[56], 24: bios[56]}, {24: 56, 42: 60})
    assert moves == []
    assert {row["reason"] for row in held} == {
        "no_verified_playable_origin_club", "no_verified_fl27_destination_club"}
