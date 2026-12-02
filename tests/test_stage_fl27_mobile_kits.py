import sys
from pathlib import Path


sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from pesdb import TeamRecord
from stage_fl27_mobile_kits import kitserver_fields, sider_map, sider_variants, source_teams


def test_fl27_id_and_native_kit_slot_are_resolved_independently():
    def team(logical, native, name, category):
        return dict(team_id=logical, physical_team_id=native, category=category,
                    display_name=name.upper(), source_name=name)

    catalog = {
        "categories": [{"key": "national", "kind": "national"}],
        "teams": [team(1001, 4001, "Mapped FC", "clubs"), team(11, 12, "Example", "national"),
                  team(1002, 4002, "Unmapped FC", "clubs")],
    }
    plan = {"team_mapping": [
        dict(team_id=1001, status="mapped", fl27_team_id=50, fl27_club="Mapped FC", club="MAPPED FC"),
        dict(team_id=1002, status="held", fl27_team_id=1002),
    ]}
    pc = {50: TeamRecord(50, "Mapped FC"), 11: TeamRecord(11, "Example"),
          1002: TeamRecord(1002, "Different FC")}
    assert [(row["native_id"], row["fl27_id"]) for row in source_teams(catalog, plan, pc)] == [
        (4001, 50), (12, 11), (4002, None),
    ]


def test_sider_default_orders_and_descriptor_fields(tmp_path):
    folder = tmp_path / "Nations" / "Example"
    folder.mkdir(parents=True)
    (tmp_path / "map.txt").write_text('11, "Nations\\Example"\n', encoding="utf-8")
    (folder / "order.ini").write_text("p2 ; home\np3\np1\n", encoding="utf-8")
    (folder / "gk_order.ini").write_text("g2\ng1\n", encoding="utf-8")
    assert sider_variants(sider_map(tmp_path)[11]) == [folder / name for name in ("p2", "p3", "g2")]

    descriptor = bytes([0xFF]) * 120
    parsed = kitserver_fields(descriptor, {"ShirtColor1": "#1C2D37", "ChestNumberY": "18", "RightLongX": "14"})
    assert parsed[4:7] == bytes.fromhex("1c2d37")
    assert parsed[24:27] == bytes.fromhex("ffbffc")
    assert parsed[32:35] == bytes.fromhex("ff7ff7")
    assert parsed[40:] == descriptor[40:]
