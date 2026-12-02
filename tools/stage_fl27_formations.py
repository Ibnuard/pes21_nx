#!/usr/bin/env python3
"""Stage the installed FL27 default formations for verified FootballNX teams."""

from __future__ import annotations

import argparse
import json
import struct
import subprocess
import sys
import tempfile
from collections import Counter, defaultdict
from pathlib import Path

from build_fl26_cup_catalog import decoded_member, index_cpk
from pes21_player_migration import encode_pes21_wesys
from pesdb import parse_team_records
from prepare_loose_cpk import write_manifest
from stage_fl27_mobile_kits import identity_rows, load_json, matching_baseline, source_teams
from sync_fl27_transfers import CPK_NAME, PREFIX, ROOT, sha256_file
from sync_player_physique import compare_archive


FORMATION_TABLE = "TacticsFormation.bin"
FORMATION_MEMBER = PREFIX + FORMATION_TABLE
FORMATION_KEYS = {(phase, order) for phase in range(3) for order in range(11)}


def tactics_index(table: bytes) -> dict[int, dict[int, int]]:
    by_team = defaultdict(dict)
    seen = set()
    for tactic, team, flags in struct.iter_unpack("<III", table):
        strategy = (flags >> 24) & 1
        if tactic in seen or strategy in by_team[team]:
            raise ValueError(f"duplicate tactic or strategy for team {team}")
        seen.add(tactic)
        by_team[team][strategy] = tactic
    return by_team


def formation_key(packed: int) -> tuple[int, int]:
    return (packed >> 20) & 3, (packed >> 16) & 15


def formation_index(table: bytes) -> dict[int, dict[tuple[int, int], tuple[int, int]]]:
    by_tactic = defaultdict(dict)
    for tactic, role, packed in struct.iter_unpack("<III", table):
        key = formation_key(packed)
        if (key not in FORMATION_KEYS or key in by_tactic[tactic] or packed >> 22 or
                role > 12 or (role == 0) != (key[1] == 0) or
                (packed & 255) > 48 or ((packed >> 8) & 255) > 105):
            raise ValueError(f"invalid formation record for tactic {tactic}, phase/slot {key}")
        by_tactic[tactic][key] = (role, packed & 0xFFFF)
    return by_tactic


def transfer_formations(teams: list[dict], source_tactics: bytes, source_forms: bytes,
                        native_tactics: bytes, native_forms: bytes) -> tuple[bytes, list[dict]]:
    source_by_team, native_by_team = map(tactics_index, (source_tactics, native_tactics))
    source, native = map(formation_index, (source_forms, native_forms))
    replacements = {}
    results = []
    for team in teams:
        row = dict(team)
        results.append(row)
        source_id, native_id = row["fl27_id"], row["native_id"]
        if source_id is None:
            row["status"] = "no_verified_fl27_identity"
            continue
        old, new = native_by_team.get(native_id, {}), source_by_team.get(source_id, {})
        if (old.keys() != {0, 1} or
                any(native.get(tactic, {}).keys() != FORMATION_KEYS for tactic in old.values())):
            raise ValueError(f"invalid Mobile formation baseline for team {native_id}")
        if new.keys() != {0, 1} or any(source.get(tactic, {}).keys() != FORMATION_KEYS
                                      for tactic in new.values()):
            row["status"] = "incomplete_fl27_formation"
            continue
        changed = 0
        for strategy in (0, 1):
            target, origin = old[strategy], new[strategy]
            replacements[target] = source[origin]
            changed += sum(native[target][key] != source[origin][key] for key in FORMATION_KEYS)
        row.update(status="updated" if changed else "already_matches", changed_slots=changed)

    output = bytearray(native_forms)
    for offset, (tactic, role, packed) in enumerate(struct.iter_unpack("<III", native_forms)):
        if tactic in replacements:
            role, position = replacements[tactic][formation_key(packed)]
            struct.pack_into("<II", output, offset * 12 + 4, role, (packed & 0xFFFF0000) | position)
    checked = formation_index(output)
    if any(checked[tactic] != replacements.get(tactic, shape) for tactic, shape in native.items()):
        raise ValueError("formation readback differs from the FL27 or native records")
    return bytes(output), results


def build(args: argparse.Namespace, staging: Path) -> dict:
    fl27 = args.fl27.resolve()
    season = fl27 / "download/data_s2627.cpk"
    plan = load_json(args.transfer_plan)
    catalog = load_json(args.catalog)
    pinned_catalog = Path(plan["inputs"]["catalog"]["path"])
    if (sha256_file(season) != plan["inputs"]["season_0"]["sha256"] or
            sha256_file(pinned_catalog) != plan["inputs"]["catalog"]["sha256"] or
            identity_rows(catalog) != identity_rows(load_json(pinned_catalog))):
        raise ValueError("formation sources do not match the verified team mappings")
    manifest, files = matching_baseline(args.baseline, args.fallback)
    baseline_cpk = files[CPK_NAME]
    pc_index, pc_base = index_cpk(season)
    mobile_index, mobile_base = index_cpk(baseline_cpk)
    raw_team = decoded_member(season, pc_index, pc_base, PREFIX + "Team.bin")
    teams = source_teams(catalog, plan, parse_team_records(raw_team, "pes21"))
    tables = ("Tactics.bin", FORMATION_TABLE)
    pc = [decoded_member(season, pc_index, pc_base, PREFIX + name) for name in tables]
    mobile = [decoded_member(baseline_cpk, mobile_index, mobile_base, PREFIX + name) for name in tables]
    payload, results = transfer_formations(teams, *pc, *mobile)
    if payload == mobile[1]:
        raise ValueError("no FL27 formation changes")
    output = staging / "update"
    cpk = output / "LooseCpk" / CPK_NAME
    cpk.parent.mkdir(parents=True)
    table = staging / FORMATION_TABLE
    table.write_bytes(encode_pes21_wesys(payload))
    subprocess.run([sys.executable, str(ROOT / "tools/repack_cpk_members.py"),
                    str(baseline_cpk), str(cpk), "--expect-members", str(len(mobile_index)),
                    "--replace", f"{FORMATION_MEMBER}={table}"], check=True)
    count, changed = compare_archive(baseline_cpk, cpk)
    written_index, written_base = index_cpk(cpk)
    if changed != [FORMATION_MEMBER] or decoded_member(cpk, written_index, written_base, FORMATION_MEMBER) != payload:
        raise ValueError("staged archive contains an unexpected change")
    entry = next(row for row in manifest["files"] if row["name"] == CPK_NAME)
    entry.update(size=cpk.stat().st_size, sha256=sha256_file(cpk))
    write_manifest(output, manifest)
    return {"fl27_version": (fl27 / "version.ini").read_text().strip(),
            "roster_pair": manifest["build_id"], "cpk_members_checked": count,
            "counts": {scope: dict(Counter(row["status"] for row in results if row["scope"] == scope))
                       for scope in ("club", "national")}, "teams": results}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    for flag in ("fl27", "catalog", "transfer-plan", "baseline", "output"):
        parser.add_argument(f"--{flag}", type=Path, required=True)
    parser.add_argument("--fallback", type=Path, action="append", default=[])
    args = parser.parse_args()
    output = args.output.resolve()
    if output.exists():
        raise FileExistsError(output)
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="fnx-fl27-formations-", dir=output.parent) as temp:
        staging = Path(temp)
        report = build(args, staging)
        (staging / "update/formation-report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        (staging / "update").rename(output)
    print(json.dumps(report["counts"], indent=2))


if __name__ == "__main__":
    main()
