from __future__ import annotations

from pathlib import Path
import sys
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from fl27_identity import Resolution, reconcile_identities
from convert_efootball10_players import write_bits
from pesdb import PlayerAssignment
from sync_fl27_offline import draft_squads
from sync_fl27_transfers import Biography


def test_nationality_change_requires_same_identity_and_biography():
    pc = {9: Biography("Marli Salmon", 208, 186, 0, 17, False),
          11: Biography("Another Player", 208, 175, 0, 23, False)}
    native = {500: Biography("Marli Salmon", 204, 186, 0, 16, False),
              11: Biography("Different Player", 208, 175, 0, 23, False)}
    decisions = reconcile_identities(pc, native, {500: 9, 11: 11}, {}, set(), {})
    assert decisions[9].native_id == 500
    assert decisions[9].base_id == 9
    assert decisions[11].status == "new_fl27"


def test_duplicate_archive_rows_can_be_used_without_choosing_a_live_donor():
    bio = Biography("Mario González", 236, 174, 0, 22, False)
    legacy = Biography("MARIO GONZÁLEZ", 236, 175, 0, 22, False)
    rows = {26: bytes(8) + (26).to_bytes(4, "little") + bytes(300),
            500: bytes(8) + (500).to_bytes(4, "little") + bytes(300)}
    result = reconcile_identities({120: bio}, {26: legacy, 500: legacy}, {}, {}, {26}, rows)
    assert result[120].status == "legacy_fresh_slot"
    assert result[120].alternatives == (26,)
    rows[500] = rows[500][:-1] + b"\x01"
    result = reconcile_identities({120: bio}, {26: legacy, 500: legacy}, {}, {}, set(), rows)
    assert result[120].status == "ambiguous_identity"


def test_one_player_shortfall_only_holds_one_destination():
    local_ids = {1: list(range(100, 119)), 2: list(range(200, 218)), 3: list(range(300, 318))}
    source_ids = {2: [*local_ids[2], 117], 3: [*local_ids[3], 118]}
    assignments = lambda groups: {
        team: [PlayerAssignment(pid, team, slot, slot + 1) for slot, pid in enumerate(players)]
        for team, players in groups.items()}
    clubs = {team: {"physical_team_id": team} for team in local_ids}
    records, stats, resolved = {}, {}, {}
    for team, ids in local_ids.items():
        for slot, pid in enumerate(ids):
            row = bytearray(312)
            position = 0 if slot == 0 else 1
            write_bits(row, 434, 4, position)
            records[pid] = bytes(row)
            stats[pid] = SimpleNamespace(registered_position=position)
            resolved[pid] = Resolution("existing", pid, pid)
    selected, retained, held = draft_squads(
        {"native_rosters": assignments(local_ids)}, clubs, {2: 2, 3: 3},
        assignments(source_ids), resolved, stats, records)
    assert set(selected) == {3}
    assert set(held) == {2}
    assert len(retained[1]) == 18
    assert 117 in retained[1] and 118 not in retained[1]
