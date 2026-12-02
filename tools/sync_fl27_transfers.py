#!/usr/bin/env python3
"""Preview FL27 club transfers offline and stage a matching FootballNX database."""

from __future__ import annotations

import argparse
import csv
import json
import re
import struct
import subprocess
import sys
import tempfile
from collections import Counter, defaultdict
from dataclasses import dataclass
from pathlib import Path

from build_fl26_cup_catalog import cpk_member, decoded_member, index_cpk
from convert_efootball10_players import read_bits
from fl27_roster_source import PREFIX, load_season
from generate_pesdb_runtime_rosters import _choose_balanced_xi_with_score
from native_lineup import player_positions
from pes21_player_migration import encode_pes21_wesys, normalize_name, sha256_file
from pesdb import parse_pes21_assignments, parse_player_records, split_records
from prepare_loose_cpk import read_manifest, write_manifest
from stage_efootballdb_update import native_shapes, paired_team_include
from stage_fl26_league_scorer_pool import render as render_scorers
from stage_fl26_migration_roster_include import make_include, rating_block
from sync_efootballdb_rosters import digest, json_bytes, local_output, playable_teams
from sync_player_physique import compare_archive


ROOT = Path(__file__).resolve().parents[1]
CPK_NAME = "dt200_mobile_all.cpk"
ASSIGNMENT = "PlayerAssignment.bin"
TEAM_INCLUDE = "exhibition_teams_migration_generated.inc"
ROSTER_INCLUDE = "exhibition_rosters_migration_canary_generated.inc"
SCORER_INCLUDE = "league_scorer_pool_generated.inc"
RECORD = struct.Struct("<IIII")


@dataclass(frozen=True)
class Biography:
    name: str
    nation: int
    height: int
    foot: int
    age: int
    keeper: bool


def player_data(raw: bytes) -> tuple[dict, dict[int, Biography]]:
    players = parse_player_records(raw, "pes21")
    records = {struct.unpack_from("<I", row, 8)[0]: row
               for row in split_records(raw, 312, "Player.bin")}
    biographies = {
        pid: Biography(
            players[pid].name, players[pid].nationality_code >> 1, read_bits(row, 216, 8) + 100,
            read_bits(row, 514, 1), read_bits(row, 408, 6) + 15, players[pid].position == 0,
        )
        for pid, row in records.items()
    }
    return records, biographies


def scorer_ids(source: str) -> dict[int, int]:
    section = source.partition("league_scorer_identities[] = {")[2].partition("};")[0]
    pairs = [(int(a), int(b)) for a, b in re.findall(r"\{(\d+)u, (\d+)u\}", section)]
    if (not pairs or len({a for a, _ in pairs}) != len(pairs)
            or len({b for _, b in pairs}) != len(pairs)
            or any(not a or not b for a, b in pairs)):
        raise ValueError("missing or non-unique paired native/scorer IDs")
    return dict(pairs)


def match_players(source: dict[int, Biography], target: dict[int, Biography],
                  owners: dict[int, int]) -> tuple[dict[int, int], dict[int, str]]:
    by_name = defaultdict(list)
    for native in owners:
        name = normalize_name(target[native].name)
        if name:
            by_name[name].append(native)
    proposals, rejected = {}, {}
    for pc, player in source.items():
        name = normalize_name(player.name)
        matches = []
        for native in by_name.get(name, []):
            local = target[native]
            if (local.nation == player.nation and local.foot == player.foot
                    and local.keeper == player.keeper
                    and abs(local.height - player.height) <= 3
                    and abs(local.age - player.age) <= 4):
                matches.append(native)
        direct = [native for native in matches if owners[native] & 0x7fffffff == pc]
        likely = direct or matches
        if len(likely) == 1:
            proposals[pc] = likely[0]
        else:
            rejected[pc] = "ambiguous_fingerprint" if likely else "no_verified_native_identity"
    counts = Counter(proposals.values())
    for pc, native in list(proposals.items()):
        if counts[native] > 1:
            rejected[pc] = "multiple_fl27_players_match_native_identity"
            del proposals[pc]
    return proposals, rejected


def team_name(name: str) -> str:
    # Separate common club designations from the actual name. Keep words
    # such as United/City and youth or reserve suffixes significant.
    name = re.sub(r"\b([acfs])\.\s*([cf])\.?", r"\1\2", name.lower())
    words = re.sub(r"[^\w]+", " ", name).split()
    if len(words) > 1 and words[0] in {"fc", "ac", "sc", "se", "cd", "cf"}:
        words = words[1:]
    if len(words) > 1 and words[-1] in {"fc", "cf", "sc", "afc"}:
        words = words[:-1]
    return normalize_name(" ".join(words))


def match_teams(clubs: dict, pc_teams: dict, pc_rosters: dict, native_rosters: dict,
                players: dict[int, int]) -> tuple[dict[int, int], list[dict]]:
    names, exact = defaultdict(set), defaultdict(set)
    for pc_id, team in pc_teams.items():
        if pc_rosters.get(pc_id):
            names[team_name(team.name)].add(pc_id)
            exact[normalize_name(team.name)].add(pc_id)
    tentative, review = {}, []
    for logical, club in clubs.items():
        official = exact[normalize_name(club["display_name"])]
        if len(official) == 1:
            tentative[logical] = (next(iter(official)), "unique_exact_club_name")
            continue
        names_to_check = {team_name(club["display_name"]), team_name(club.get("source_name", ""))}
        named = set().union(*(names[name] for name in names_to_check if name))
        if len(named) == 1:
            tentative[logical] = (next(iter(named)), "unique_club_name")
            continue
        # Renamed same-ID clubs can be recognized by independently verified
        # roster overlap. A recycled physical slot alone is not evidence.
        local = {row.player_id for row in native_rosters[club["physical_team_id"]]}
        options = named or {logical, club["physical_team_id"]}
        confirmed = []
        for pc_id in sorted(options):
            rows = pc_rosters.get(pc_id, [])
            common = sum(players.get(row.player_id) in local for row in rows)
            if common >= 8 and common * 2 > min(len(rows), len(local)):
                confirmed.append(pc_id)
        if len(confirmed) == 1:
            tentative[logical] = (confirmed[0], "verified_roster_overlap")
        else:
            review.append({"team_id": logical, "club": club["display_name"], "status": "held",
                           "reason": "no_unique_fl27_club", "candidates": sorted(named)})
    counts = Counter(pc for pc, _ in tentative.values())
    result = {}
    for logical, (pc, evidence) in tentative.items():
        if counts[pc] == 1:
            result[logical] = pc
        else:
            evidence = "fl27_club_claimed_by_multiple_native_teams"
        review.append({"team_id": logical, "club": clubs[logical]["display_name"],
                       "fl27_team_id": pc, "fl27_club": pc_teams[pc].name,
                       "status": "mapped" if logical in result else "held", "reason": evidence})
    return result, sorted(review, key=lambda row: row["team_id"])


def propose_moves(clubs: dict, team_map: dict, pc_rosters: dict, native_rosters: dict,
                  player_map: dict, rejected: dict, pc_bios: dict, target: dict,
                  owners: dict) -> tuple[list[dict], list[dict]]:
    current = defaultdict(list)
    for team, data in clubs.items():
        for row in native_rosters[data["physical_team_id"]]:
            current[row.player_id].append(team)
    destinations = defaultdict(list)
    for team, pc_team in team_map.items():
        for row in pc_rosters[pc_team]:
            destinations[row.player_id].append((team, row.shirt))
    moves, held = [], []
    for pc, locations in sorted(destinations.items()):
        native = player_map.get(pc)
        origin = current.get(native, [])
        if len(locations) == 1 and origin == [locations[0][0]]:
            continue
        event = {"fl27_player_id": pc, "name": pc_bios[pc].name if pc in pc_bios else "",
                 "native_player_id": native, "from_clubs": origin,
                 "to_clubs": [team for team, _ in locations]}
        if native is None:
            event["reason"] = rejected.get(pc, "edit_player_missing_from_season_database")
        elif len(locations) != 1 or len(origin) > 1:
            event["reason"] = "ambiguous_club_membership"
        elif len(origin) != 1 or origin[0] not in team_map:
            event["reason"] = "no_verified_playable_origin_club"
        else:
            team, shirt = locations[0]
            identity = owners[native]
            moves.append({**event, "name": target[native].name, "from_team_id": origin[0],
                          "to_team_id": team, "fl27_shirt": shirt,
                          "base_id": identity if identity < 0x80000000 else None})
            continue
        held.append(event)
    # Missing from mapped FL27 squads never means a release. List departures
    # that lack a destination so they can be reviewed independently.
    pc_by_native = {native: pc for pc, native in player_map.items()}
    for native, origin in sorted(current.items()):
        if not any(team in team_map for team in origin):
            continue
        pc = pc_by_native.get(native)
        if pc not in destinations:
            held.append({"fl27_player_id": pc, "native_player_id": native,
                         "name": target[native].name, "from_clubs": origin, "to_clubs": [],
                         "reason": "no_verified_fl27_destination_club"})
    return moves, held


def starting_order(entries: list[tuple[int, int, int, int]], records: dict,
                   preferred: list[int], roles: list[int], ratings: dict) -> list[int]:
    if not 18 <= len(entries) <= 40 or len({row[1] for row in entries}) != len(entries):
        raise ValueError("squad must have 18..40 distinct players")
    if roles.count(0) != 1:
        raise ValueError("default tactic must contain exactly one keeper slot")
    candidates = []
    for _, pid, _, _ in entries:
        position, familiarity = player_positions(records[pid])
        candidates.append((pid, ratings.get(pid, 0), position, familiarity))
    # Keep a feasible current XI. Fill vacancies with the most suitable
    # remaining players and keep the relative order of the remaining bench.
    first, _, _ = _choose_balanced_xi_with_score(candidates, roles, preferred)
    chosen = set(first)
    return first + [i for i in range(len(entries)) if i not in chosen]


def patch_membership(tables: dict, clubs: dict, moves: list[dict], records: dict,
                     ratings: dict) -> tuple[bytes, list[dict], list[dict]]:
    raw = tables[ASSIGNMENT]
    original = list(RECORD.iter_unpack(raw))
    if len({row[0] for row in original}) != len(original):
        raise ValueError("baseline contains duplicate assignment IDs")
    groups = {}
    for row in original:
        groups.setdefault(row[2], []).append(row)
    native_by_team = {team: sorted(rows, key=lambda row: ((row[3] >> 8) & 255, row[1]))
                      for team, rows in groups.items()}
    shapes, tactics = native_shapes(tables)
    gk_slots = defaultdict(set)
    for tactic, role, packed in struct.iter_unpack("<III", tables["TacticsFormation.bin"]):
        if role == 0:
            gk_slots[tactic].add((packed >> 16) & 15)
    accepted = moves[:]
    held = []
    while accepted:
        moved = {move["native_player_id"] for move in accepted}
        incoming, outgoing = defaultdict(list), defaultdict(dict)
        for move in accepted:
            src, dst = move["from_team_id"], move["to_team_id"]
            outgoing[src][move["native_player_id"]] = move
            incoming[dst].append(move)
        changed = {}
        blocked = {}
        assigned_shirts = {}
        for team in sorted(incoming.keys() | outgoing.keys()):
            physical = clubs[team]["physical_team_id"]
            previous = native_by_team[physical]
            rows = [row for row in previous if row[1] not in moved]
            used = {row[3] & 255 for row in rows}
            try:
                for event in incoming[team]:
                    pid = event["native_player_id"]
                    old_team = clubs[event["from_team_id"]]["physical_team_id"]
                    row_id = next(row[0] for row in native_by_team[old_team] if row[1] == pid)
                    shirt = event["fl27_shirt"]
                    if not 1 <= shirt <= 99 or shirt in used:
                        shirt = next(number for number in range(1, 100) if number not in used)
                    used.add(shirt)
                    assigned_shirts[pid] = shirt
                    # Keep the row ID but reset the old club's set-piece flags.
                    rows.append((row_id, pid, physical, shirt))
                if physical not in shapes:
                    raise ValueError("missing native formation")
                roles = [slot["role"] for slot in shapes[physical]]
                order = starting_order(rows, records, [r[1] for r in previous[:11]], roles, ratings)
                for tactic in tactics[physical]:
                    if gk_slots[tactic] != {roles.index(0)}:
                        raise ValueError("keeper slot differs across native tactics")
                for index, source in enumerate(order):
                    entry, pid, tid, flags = rows[source]
                    changed.setdefault(physical, []).append(
                        (entry, pid, tid, (flags & ~0xff00) | (index << 8)))
            except ValueError as error:
                blocked[team] = str(error)
        if not blocked:
            # Preserve the input table's contiguous team groups and row count.
            # Teams outside the move retain their original rows and order.
            output_groups = [sorted(changed[team]) if team in changed else rows
                             for team, rows in groups.items()]
            patched = b"".join(RECORD.pack(*row) for rows in output_groups for row in rows)
            return patched, [
                {**move, "native_shirt": assigned_shirts[move["native_player_id"]]}
                for move in accepted
            ], held
        next_events = []
        for event in accepted:
            reasons = {str(team): blocked[team] for team in (event["from_team_id"], event["to_team_id"])
                       if team in blocked}
            if reasons:
                held.append({**event, "reason": "native_roster_constraints", "details": reasons})
            else:
                next_events.append(event)
        accepted = next_events
    return raw, [], held


def input_files(runtime: Path, selector: Path, archives: list[Path],
                edit: Path | None, decryptor: Path | None, edit_data: Path | None) -> dict:
    paths = {"manifest": runtime / "LooseCpk/manifest.txt",
             "native_cpk": runtime / "LooseCpk" / CPK_NAME,
             "catalog": selector / "catalog.json", "team_include": selector / TEAM_INCLUDE,
             "roster_include": selector / ROSTER_INCLUDE, "scorer_include": selector / SCORER_INCLUDE}
    paths.update({f"season_{i}": path for i, path in enumerate(archives)})
    paths.update({name: path for name, path in
                  (("edit", edit), ("decryptor", decryptor), ("edit_data", edit_data)) if path})
    return {name: {"path": str(path.resolve()), "sha256": sha256_file(path)}
            for name, path in paths.items()}


def load_inputs(inputs: dict) -> dict:
    paths = {name: Path(entry["path"]).resolve() for name, entry in inputs.items()}
    for name, entry in inputs.items():
        if sha256_file(paths[name]) != entry["sha256"]:
            raise ValueError(f"input changed: {name}; create a fresh preview")
    manifest = read_manifest(paths["manifest"].parent.parent)
    cpk = paths["native_cpk"]
    record = next(row for row in manifest["files"] if row["name"] == CPK_NAME)
    if manifest["version"] != 2 or record["size"] != cpk.stat().st_size or record["sha256"] != inputs["native_cpk"]["sha256"]:
        raise ValueError("native dt200 does not match the full loose manifest")
    catalog = json.loads(paths["catalog"].read_bytes())
    teams = playable_teams(catalog)
    team_include = paths["team_include"].read_text(encoding="utf-8")
    roster_include = paths["roster_include"].read_text(encoding="utf-8")
    build = manifest["build_id"]
    if team_include != paired_team_include(catalog, build):
        raise ValueError("team selector include is not paired with this catalog and runtime")
    index, base = index_cpk(cpk)
    tables = {name: decoded_member(cpk, index, base, PREFIX + name)
              for name in ("Player.bin", ASSIGNMENT, "Tactics.bin", "TacticsFormation.bin")}
    if len(tables["Player.bin"]) != 43074 * 312:
        raise ValueError("expected 43,074 native player rows")
    ratings = rating_block(roster_include)
    if roster_include != make_include(catalog, tables[ASSIGNMENT], tables["Player.bin"], build,
                                      ratings, expected_teams=len(teams)):
        raise ValueError("native roster include does not match the baseline dt200")
    owners = scorer_ids(paths["scorer_include"].read_text(encoding="utf-8"))
    native_rosters = parse_pes21_assignments(tables[ASSIGNMENT])
    native_members = {r.player_id for team in teams.values()
                      for r in native_rosters[team["physical_team_id"]]}
    if set(owners) != native_members:
        raise ValueError("scorer IDs do not cover the same native players as the paired catalog")
    return {"paths": paths, "manifest": manifest, "catalog": catalog, "teams": teams,
            "tables": tables, "native_rosters": native_rosters, "owners": owners, "ratings": ratings}


def reconcile(inputs: dict) -> tuple[dict, dict, bytes]:
    target = load_inputs(inputs)
    paths = target["paths"]
    archives = [paths[key] for key in sorted((key for key in paths if key.startswith("season_")),
                                            key=lambda key: int(key.split("_")[1]))]
    pc_teams, source_raw, pc_rosters, edit_stats = load_season(
        archives, paths.get("edit"), paths.get("decryptor"), paths.get("edit_data"))
    _, source = player_data(source_raw)
    records, native = player_data(target["tables"]["Player.bin"])
    clubs = {team: row for team, row in target["teams"].items() if row["kind"] == "club"}
    player_map, rejected = match_players(source, native, target["owners"])
    team_map, team_report = match_teams(clubs, pc_teams, pc_rosters, target["native_rosters"], player_map)
    moves, held = propose_moves(clubs, team_map, pc_rosters, target["native_rosters"],
                                player_map, rejected, source, native, target["owners"])
    ratings = {int(pid): int(ovr) for pid, ovr in re.findall(r"\{(\d+)u,\s*(\d+),", target["ratings"])}
    patched, accepted, blocked = patch_membership(target["tables"], clubs, moves, records, ratings)
    held.extend(blocked)
    before = target["tables"][ASSIGNMENT]
    if len(patched) != len(before):
        raise ValueError("native assignment count changed")
    updated = parse_pes21_assignments(patched)
    changed_teams = {m[key] for m in accepted for key in ("from_team_id", "to_team_id")}
    changed_slots = {clubs[team]["physical_team_id"] for team in changed_teams}
    if (set(updated) != set(target["native_rosters"])
            or any(updated[key] != rows for key, rows in target["native_rosters"].items()
                   if key not in changed_slots)):
        raise ValueError("unrelated native roster changed")
    if Counter((entry, pid) for entry, pid, _, _ in RECORD.iter_unpack(patched)) != Counter(
            (entry, pid) for entry, pid, _, _ in RECORD.iter_unpack(before)):
        raise ValueError("native assignment ID/player pairs changed")
    # Check the source and save did not change during planning.
    for name in ("edit", "edit_data", "native_cpk", *(key for key in inputs if key.startswith("season_"))):
        if name in paths and sha256_file(paths[name]) != inputs[name]["sha256"]:
            raise ValueError(f"input changed during reconciliation: {name}")
    report = {
        "schema_version": 1, "inputs": inputs, "baseline_build_id": target["manifest"]["build_id"],
        "counts": {"fl27_players": len(source), "fl27_teams": len(pc_teams), **edit_stats,
                   "playable_clubs": len(clubs), "mapped_clubs": len(team_map),
                   "verified_player_matches": len(player_map), "transfers": len(accepted),
                   "changed_clubs": len(changed_teams), "held_observations": len(held)},
        "assignment_sha256": digest(patched), "team_mapping": team_report,
        "transfers": accepted, "held": held,
    }
    return report, {**target, "native_players": native, "clubs": clubs}, patched


def write_output(output: Path, plan: dict, target: dict, patched: bytes, stage: bool) -> None:
    output.parent.mkdir(parents=True, exist_ok=True)
    if output.exists():
        raise ValueError("output directory already exists")
    if output in (Path(entry["path"]).parent for entry in plan["inputs"].values()):
        raise ValueError("output may not overwrite an input directory")
    with tempfile.TemporaryDirectory(prefix=".fl27-stage-", dir=output.parent) as temp:
        folder = Path(temp) / "result"
        folder.mkdir()
        (folder / "transfer-plan.json").write_bytes(json_bytes(plan))
        with (folder / "transfers.csv").open("w", encoding="utf-8-sig", newline="") as stream:
            fields = ["name", "from_team", "to_team", "fl27_shirt", "native_shirt",
                      "base_id", "native_player_id", "fl27_player_id"]
            writer = csv.DictWriter(stream, fields, extrasaction="ignore")
            writer.writeheader()
            for move in plan["transfers"]:
                writer.writerow({**move, "from_team": target["clubs"][move["from_team_id"]]["display_name"],
                                 "to_team": target["clubs"][move["to_team_id"]]["display_name"]})
        with (folder / "held.csv").open("w", encoding="utf-8-sig", newline="") as stream:
            fields = ["name", "from_clubs", "to_clubs", "reason", "native_player_id", "fl27_player_id"]
            writer = csv.DictWriter(stream, fields, extrasaction="ignore")
            writer.writeheader()
            for row in plan["held"]:
                writer.writerow({**row, **{
                    key: ", ".join(target["clubs"][tid]["display_name"] for tid in row[key])
                    for key in ("from_clubs", "to_clubs")
                }})
        if stage and plan["transfers"]:
            stage_database(folder, plan, target, patched)
        if output.exists():
            raise ValueError("output directory already exists")
        folder.rename(output)


def stage_database(folder: Path, plan: dict, target: dict, patched: bytes) -> None:
    paths, catalog = target["paths"], target["catalog"]
    baseline_cpk = paths["native_cpk"]
    cpk = folder / "update/LooseCpk" / CPK_NAME
    cpk.parent.mkdir(parents=True)
    index, base = index_cpk(baseline_cpk)
    member = PREFIX + ASSIGNMENT
    original = cpk_member(baseline_cpk, index, base, member)
    table = folder / ASSIGNMENT
    table.write_bytes(encode_pes21_wesys(patched) if original[3:8] == b"WESYS" else patched)
    subprocess.run([sys.executable, str(ROOT / "tools/repack_cpk_members.py"), str(baseline_cpk),
                    str(cpk), "--expect-members", str(len(index)), "--replace", f"{member}={table}"],
                   check=True)
    table.unlink()
    count, changed = compare_archive(baseline_cpk, cpk)
    new_index, new_base = index_cpk(cpk)
    if changed != [member] or decoded_member(cpk, new_index, new_base, member) != patched:
        raise ValueError("rebuilt dt200 changed unexpected archive data")
    manifest = target["manifest"]
    entry = next(row for row in manifest["files"] if row["name"] == CPK_NAME)
    entry.update(sha256=sha256_file(cpk), size=cpk.stat().st_size)
    build = digest(json_bytes([manifest["build_id"], entry["sha256"]]))[:16]
    manifest["build_id"] = build
    write_manifest(folder / "update", manifest)
    selector = folder / "selector"
    selector.mkdir()
    (selector / "catalog.json").write_bytes(json_bytes(catalog))
    (selector / TEAM_INCLUDE).write_text(paired_team_include(catalog, build), encoding="utf-8")
    teams = len(target["teams"])
    (selector / ROSTER_INCLUDE).write_text(make_include(
        catalog, patched, target["tables"]["Player.bin"], build, target["ratings"],
        expected_teams=teams), encoding="utf-8")
    ef_players, fl_players = [], []
    for native, identity in target["owners"].items():
        name = target["native_players"][native].name
        if identity < 0x80000000:
            ef_players.append({"status": "active", "native_player_id": native, "ef_base_id": identity,
                               "portrait_asset_id": native, "canonical_name": name})
        else:
            fl_players.append({"native_player_id": native, "fl26_player_id": identity & 0x7fffffff,
                               "name": name})
    positions = {pid: row.position for pid, row in
                 parse_player_records(target["tables"]["Player.bin"], "pes21").items()}
    scorer_text, stats = render_scorers(catalog, parse_pes21_assignments(patched), positions,
                                       {"players": ef_players}, {"player_slots": fl_players},
                                       expected_teams=teams)
    if scorer_ids(scorer_text) != target["owners"]:
        raise ValueError("regenerated scorer IDs differ from the baseline identity map")
    (selector / SCORER_INCLUDE).write_text(scorer_text, encoding="utf-8")
    receipt = {"build_id": build, "baseline_build_id": plan["baseline_build_id"],
               "counts": plan["counts"], "cpk_members_checked": count, "changed_members": changed,
               "dt200_sha256": entry["sha256"], "matching_nro": "needs_build"}
    (folder / "stage-report.json").write_bytes(json_bytes(receipt))


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="mode", required=True)
    preview = sub.add_parser("preview", help="compare the local FL27 and FootballNX rosters")
    source = preview.add_mutually_exclusive_group(required=True)
    source.add_argument("--fl27-root", type=Path, help="FL27 installation containing download/data_s2627.cpk")
    source.add_argument("--season-cpk", type=Path, action="append", help="season CPKs in base-to-patch order")
    edit = preview.add_mutually_exclusive_group()
    edit.add_argument("--spgame-root", type=Path, help="Documents/SPGAME directory")
    edit.add_argument("--edit", type=Path, help="encrypted EDIT00000000")
    edit.add_argument("--edit-data", type=Path, help="already decoded EDIT data.dat")
    preview.add_argument("--decryptor", type=Path, help="local FL27-capable pes21-ml executable")
    preview.add_argument("--runtime-base", type=Path, required=True, help="FootballNX root with LooseCpk")
    preview.add_argument("--selector", type=Path, required=True, help="matching selector folder with catalog and three includes")
    stage = sub.add_parser("stage", help="recheck and stage the exact preview into a detached candidate")
    stage.add_argument("--plan", type=Path, required=True)
    stage.add_argument("--decryptor", type=Path, help="same local pes21-ml executable used for this preview")
    for command in (preview, stage):
        command.add_argument("--output", type=Path, required=True, help="new directory under local-debug or local-inputs")
    args = parser.parse_args()
    try:
        output = local_output(args.output)
        if output.exists():
            raise ValueError("output directory already exists")
        saved = None
        if args.mode == "preview":
            if bool(args.edit or args.spgame_root) != bool(args.decryptor):
                raise ValueError("use --decryptor together with --edit or --spgame-root")
            archives = args.season_cpk or [args.fl27_root / "download/data_s2627.cpk"]
            edit_path = args.edit
            if args.spgame_root:
                edit_path = args.spgame_root / "Football Life/2027/save/EDIT00000000"
            inputs = input_files(args.runtime_base, args.selector, archives, edit_path,
                                 args.decryptor, args.edit_data)
        else:
            saved = json.loads(args.plan.read_bytes())
            if saved.get("schema_version") != 1:
                raise ValueError("unsupported transfer plan version")
            inputs = saved["inputs"]
            if "decryptor" in inputs:
                if not args.decryptor or args.decryptor.resolve() != Path(inputs["decryptor"]["path"]).resolve():
                    raise ValueError("supply the preview's local --decryptor explicitly to stage an EDIT plan")
            elif args.decryptor:
                raise ValueError("this preview did not use an EDIT decryptor")
        report, target, patched = reconcile(inputs)
        if saved is not None and json_bytes(saved) != json_bytes(report):
            raise ValueError("preview no longer reproduces exactly; create a fresh preview")
        write_output(output, report, target, patched, args.mode == "stage")
        print(json.dumps({"output": str(output), **report["counts"]}, ensure_ascii=False))
    except (OSError, ValueError, KeyError, StopIteration, subprocess.SubprocessError) as error:
        parser.exit(1, f"FL27 transfer: {error}\n")


if __name__ == "__main__":
    main()
