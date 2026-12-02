import struct
import sys
from pathlib import Path

import pytest


sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from stage_fl27_formations import formation_index, transfer_formations


def pack(rows):
    return b"".join(struct.pack("<III", *row) for row in rows)


def shape(tactic, width):
    return [(tactic, 0 if order == 0 else 1 + (order + phase) % 12,
             (phase << 20) | (order << 16) | ((width + phase) << 8) | order)
            for phase in range(3) for order in range(11)]


def test_matches_tactics_by_strategy_and_each_phase_and_preserves_other_teams():
    pc_tactics = pack([(10, 108, 1 << 24), (11, 108, 0)])
    nx_tactics = pack([(30, 90, 0), (31, 90, 1 << 24),
                       (50, 100, 0), (51, 100, 1 << 24)])
    pc = pack(list(reversed(shape(10, 50))) + shape(11, 70))
    foreign = pack(shape(50, 8) + shape(51, 15))
    local = pack(shape(30, 2) + shape(31, 4)) + foreign
    teams = [dict(fl27_id=108, native_id=90), dict(fl27_id=None, native_id=100)]
    output, report = transfer_formations(teams, pc_tactics, pc, nx_tactics, local)
    assert output == pack(shape(30, 70) + shape(31, 50)) + foreign
    assert [row["status"] for row in report] == ["updated", "no_verified_fl27_identity"]
    assert report[0]["changed_slots"] == 66

    held, report = transfer_formations(teams, pc_tactics, pc[:-12], nx_tactics, local)
    assert held == local
    assert report[0]["status"] == "incomplete_fl27_formation"


def test_formation_rejects_duplicate_or_invalid_slots():
    complete = shape(42, 50)
    with pytest.raises(ValueError, match="invalid formation record"):
        formation_index(pack([*complete, complete[0]]))
    with pytest.raises(ValueError, match="invalid formation record"):
        formation_index(pack([(42, 12, 0)]))
