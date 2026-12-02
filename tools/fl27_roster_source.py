"""Read club memberships from a local FL27 season CPK and optional EDIT save."""

from __future__ import annotations

import struct
import subprocess
import tempfile
from pathlib import Path

from build_fl26_cup_catalog import decoded_member, index_cpk
from pesdb import PlayerAssignment, parse_pes21_assignments, parse_team_records


PREFIX = "common/etc/pesdb/"
# PES21 PC EDIT layout, checked against FL27 27.1.0. The save stores displayed
# shirt numbers. PC PlayerAssignment stores that number minus one.
EDIT_TEAM_OFFSET = 0x8ED2FC
EDIT_TEAM_WIDTH = 588
EDIT_ROSTER_OFFSET = 0x9D4648
EDIT_ROSTER_WIDTH = 284
EDIT_ROSTER_CAPACITY = (0xA09880 - EDIT_ROSTER_OFFSET) // EDIT_ROSTER_WIDTH


def read_edit_rosters(raw: bytes) -> dict[int, list[PlayerAssignment]]:
    if len(raw) < EDIT_ROSTER_OFFSET:
        raise ValueError("EDIT data.dat is too short for the FL27 team layout")
    count = struct.unpack_from("<H", raw, 100)[0]
    if not 0 < count <= EDIT_ROSTER_CAPACITY or len(raw) < EDIT_ROSTER_OFFSET + count * EDIT_ROSTER_WIDTH:
        raise ValueError("invalid FL27 EDIT team count or roster bounds")
    team_ids = {struct.unpack_from("<I", raw, EDIT_TEAM_OFFSET + i * EDIT_TEAM_WIDTH)[0]
                for i in range(count)}
    if 0 in team_ids or len(team_ids) != count:
        raise ValueError("invalid FL27 EDIT team IDs")
    result = {}
    for index in range(count):
        offset = EDIT_ROSTER_OFFSET + index * EDIT_ROSTER_WIDTH
        team, *ids = struct.unpack_from("<41I", raw, offset)
        shirts = struct.unpack_from("<40H", raw, offset + 164)
        if team not in team_ids or team in result:
            raise ValueError(f"EDIT roster does not reference a unique team: {team}")
        entries = [PlayerAssignment(pid, team, slot, shirt)
                   for slot, (pid, shirt) in enumerate(zip(ids, shirts)) if pid]
        if (len({row.player_id for row in entries}) != len(entries)
                or any(not 0 <= row.shirt <= 99 for row in entries)):
            raise ValueError(f"invalid EDIT roster entries for team {team}")
        result[team] = entries
    return result


def load_edit_data(edit: Path, decryptor: Path) -> bytes:
    # The upstream CLI may export a key-bearing header. Read only data.dat
    # and discard the entire private temporary directory on exit.
    with tempfile.TemporaryDirectory(prefix="fnx-fl27-edit-") as temp:
        decoded = Path(temp) / "decoded"
        process = subprocess.run([str(decryptor), "decrypt", str(edit), str(decoded)],
                                 capture_output=True, timeout=90)
        if process.returncode:
            raise ValueError("could not decode FL27 EDIT; use an FL27-capable pes21-ml CLI")
        return (decoded / "data.dat").read_bytes()


def load_season(archives: list[Path], edit: Path | None, decryptor: Path | None,
                edit_data: Path | None) -> tuple[dict, bytes, dict, dict]:
    tables = {}
    required = ("Team.bin", "Player.bin", "PlayerAssignment.bin")
    for archive in archives:
        index, base = index_cpk(archive)
        for name in required:
            member = PREFIX + name
            if member in index:
                tables[name] = decoded_member(archive, index, base, member)
    if set(tables) != set(required):
        raise ValueError("season CPKs must supply Team, Player and PlayerAssignment")
    teams = parse_team_records(tables["Team.bin"], "pes21")
    base_rosters = parse_pes21_assignments(tables["PlayerAssignment.bin"])
    rosters = {
        team: [PlayerAssignment(row.player_id, team, row.order, row.shirt + 1)
               for row in entries]
        for team, entries in base_rosters.items()
    }
    stats = {"edit_teams": 0, "edit_membership_changes": 0, "edit_roster_changes": 0}
    if edit:
        if decryptor is None:
            raise ValueError("--edit or --spgame-root requires --decryptor (pes21-ml)")
        overlay = read_edit_rosters(load_edit_data(edit, decryptor))
    elif edit_data:
        overlay = read_edit_rosters(edit_data.read_bytes())
    else:
        overlay = {}
    for team, entries in overlay.items():
        # An empty row can mean no saved data for this team. Keep its CPK roster.
        if not entries or team not in teams:
            continue
        prior = rosters.get(team, [])
        stats["edit_teams"] += 1
        stats["edit_membership_changes"] += ({r.player_id for r in prior}
                                             != {r.player_id for r in entries})
        stats["edit_roster_changes"] += ([(r.player_id, r.shirt) for r in prior]
                                         != [(r.player_id, r.shirt) for r in entries])
        rosters[team] = entries
    return teams, tables["Player.bin"], rosters, stats
