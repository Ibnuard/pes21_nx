#!/usr/bin/env python3
"""Stage complete mapped FL27 club squads and ratings for offline FootballNX."""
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
from pathlib import Path

from add_cpk_members_canary import rebuild as add_cpk_members
from build_fl26_cup_catalog import cpk_member, decoded_member, index_cpk
from convert_efootball10_players import PES21_ABILITY_BITS, read_bits, write_bits
from fl27_identity import reconcile_identities
from fl27_roster_source import PREFIX, load_edit_data, load_season
from pes21_player_migration import (PES21_COM_STYLE_BITS, PES21_POSITION_BITS, PES21_SKILL_BITS,
                                   encode_pes21_wesys, neutral_portrait, protected_face_ids,
                                   table_raw, write_pes21_string)
from pesdb import parse_pes21_assignments
from prepare_loose_cpk import write_manifest
from stage_efootballdb_update import allocate_players, fixed_ids, native_shapes, paired_team_include, read_tables
from stage_fl26_league_scorer_pool import render as render_scorers
from stage_fl26_migration_roster_include import make_include
from sync_fl27_transfers import (ASSIGNMENT, CPK_NAME, RECORD, ROOT, ROSTER_INCLUDE, SCORER_INCLUDE,
                                TEAM_INCLUDE, load_inputs, match_teams, player_data, scorer_ids,
                                sha256_file, starting_order)
from sync_efootballdb_rosters import digest, json_bytes, local_output
from sync_player_physique import compare_archive


def source_rating_fields():
    from pes21_rating.rating import ABILITY_NAMES, GOALKEEPING_NAMES, PLAYERBIN_LAYOUT

    pairs = (PLAYERBIN_LAYOUT.abilities + PLAYERBIN_LAYOUT.goalkeeping,
             ABILITY_NAMES + GOALKEEPING_NAMES)
    aliases = {"place_kicking": "set_piece_taking", "jump": "jumping",
               "ball_winning": "tackling", "gk_clearing": "gk_parrying"}
    for (offset, shift, width, bias), name in zip(*pairs, strict=True):
        if (offset * 8 + shift != PES21_ABILITY_BITS[aliases.get(name, name)] + 1
                or width != 6 or bias != 40):
            raise ValueError(f"PC and Mobile ability descriptors disagree: {name}")
    if [b * 8 + s for b,s,_,_ in PLAYERBIN_LAYOUT.position_grades] != list(PES21_POSITION_BITS.values()):
        raise ValueError("PC and Mobile position grades differ")
    if PLAYERBIN_LAYOUT.weak_foot_accuracy != (57, 6, 2, 1):
        raise ValueError("unexpected weak-foot field")
    return PLAYERBIN_LAYOUT


def import_ratings(row: bytes, stats, layout) -> bytes:
    from pes21_rating.rating import decode_playerbin_record

    output = bytearray(row)
    fields = (layout.abilities + layout.goalkeeping + layout.position_grades +
              (layout.registered_position, layout.weak_foot_accuracy))
    values = (stats.abilities + stats.goalkeeping + stats.position_grades +
              (stats.registered_position, stats.weak_foot_accuracy))
    for (offset, shift, width, bias), value in zip(fields, values, strict=True):
        if not 0 <= value - bias < 1 << width:
            raise ValueError(f"FL27 rating value cannot fit native field {offset}:{shift}")
        write_bits(output, offset * 8 + shift, width, value - bias)
    result = bytes(output)
    if decode_playerbin_record(result, 0) != stats:
        raise ValueError("native rating inputs did not round-trip")
    return result


def new_record(template: bytes, pc: bytes, native: int, name: str) -> bytes:
    # Copy the established bio fields, avoiding any PC appearance references.
    row = bytearray(template)
    struct.pack_into("<I", row, 8, native)
    for offset in (68, 129, 190, 251):
        write_pes21_string(row, offset, name)
    for bit, width in ((155, 5), (216, 8), (224, 9), (233, 9), (256, 7), (408, 6),
                       (438, 3), (454, 2), (458, 2), (514, 1),
                       *((bit,1) for bit in set(PES21_SKILL_BITS.values()) | set(PES21_COM_STYLE_BITS.values()))):
        write_bits(row, bit, width, read_bits(pc, bit, width))
    # Clear special card and old national appearance counters from the donor.
    write_bits(row, 508, 1, 0)
    write_bits(row, 498, 1, 0)
    row[23] = 0
    return bytes(row)


def read_source(paths, target):
    from pes21_rating.rating import decode_playerbin_record
    from pes21_rating.sources import read_edit_data

    archives = [paths[key] for key in sorted((k for k in paths if k.startswith("season_")),
                                            key=lambda key: int(key.split("_")[1]))]
    edit_data = paths.get("edit_data")
    if "edit" in paths:
        raw_edit = load_edit_data(paths["edit"], paths["decryptor"])
    else:
        raw_edit = edit_data.read_bytes() if edit_data else None
    # The same decoded save is shared by roster and edited rating reads.
    with tempfile.TemporaryDirectory(prefix="fnx-fl27-stats-") as temp:
        overlay = Path(temp) / "data.dat" if raw_edit else None
        if overlay:
            overlay.write_bytes(raw_edit)
        pc_teams, pc_raw, pc_rosters, evidence = load_season(archives, None, None, overlay)
    pc_records, pc = player_data(pc_raw)
    owners = target["owners"]
    _, native = player_data(target["tables"]["Player.bin"])
    from sync_fl27_transfers import match_players
    linked, _ = match_players(pc, native, owners)
    clubs = {tid: club for tid, club in target["teams"].items() if club["kind"] == "club"}
    team_map, review = match_teams(clubs, pc_teams, pc_rosters, target["native_rosters"], linked)
    roster_players = {row.player_id for tid in team_map.values() for row in pc_rosters[tid]}
    stats = {pid: decode_playerbin_record(pc_records[pid], 0) for pid in roster_players if pid in pc_records}
    edits = set()
    if raw_edit:
        for row in read_edit_data(raw_edit):
            if row.player_id in stats:
                if not row.abilities:
                    raise ValueError(f"invalid EDIT rating for {row.player_id}")
                stats[row.player_id] = row.abilities
                edits.add(row.player_id)
    return pc_records, pc, native, pc_rosters, clubs, team_map, review, stats, edits, evidence


def draft_squads(target, clubs, team_map, pc_rosters, resolved, stats, records):
    before = {tid: [row.player_id for row in target["native_rosters"][club["physical_team_id"]]]
              for tid, club in clubs.items()}
    required = {tid: pc_rosters[pc_team] for tid, pc_team in team_map.items()}
    review = {}
    eligible = set(required)
    for tid, rows in required.items():
        unresolved = [r.player_id for r in rows if r.player_id not in resolved or r.player_id not in stats
                      or (resolved[r.player_id].native_id is None and resolved[r.player_id].status not in
                          {"new_fl27", "legacy_fresh_slot"})]
        if unresolved:
            review[tid] = ("unresolved_player", unresolved)
        elif not 18 <= len(rows) <= 40 or not any(stats[row.player_id].registered_position == 0 for row in rows):
            review[tid] = ("invalid_source_squad_size_or_keeper", [])
    eligible -= review.keys()
    while True:
        destination = {}
        duplicate = set()
        for tid in sorted(eligible):
            for row in required[tid]:
                nid = resolved[row.player_id].native_id
                if nid is None:
                    continue
                if nid in destination:
                    duplicate.update((tid, destination[nid]))
                destination[nid] = tid
        for tid in duplicate:
            review[tid] = ("same_player_in_multiple_fl27_clubs", [])
        if duplicate:
            eligible -= duplicate
            continue
        leftovers = {}
        blocked = set()
        for tid, squad in before.items():
            if tid in eligible:
                continue
            retained = [nid for nid in squad if nid not in destination]
            if retained == squad:
                continue
            deficit = max(0, 18 - len(retained))
            needs_keeper = not any(read_bits(records[n], 434, 4) == 0 for n in retained)
            if deficit or needs_keeper:
                outgoing = defaultdict(list)
                for nid in squad:
                    if nid in destination:
                        outgoing[destination[nid]].append(nid)
                suitable = ({dst: members for dst, members in outgoing.items()
                             if any(read_bits(records[n], 434, 4) == 0 for n in members)}
                            if needs_keeper else outgoing)
                if not suitable:
                    raise ValueError(f"cannot preserve goalkeeper for existing club {tid}")
                # Keep the smallest number of destination squads on hold.
                # Re-evaluate after each hold rather than blocking every
                # transfer out of an old club for a one-player shortfall.
                blocked.add(min(suitable, key=lambda dst: (
                    -min(len(suitable[dst]), deficit), len(suitable[dst]), len(required[dst]), dst)))
            else:
                leftovers[tid] = retained
        if not blocked:
            return {tid: required[tid] for tid in sorted(eligible)}, leftovers, review
        for tid in blocked:
            review[tid] = ("outgoing_would_break_other_club", [])
        eligible -= blocked


def patch_memberships(target, clubs, selected, leftovers, mapping, records, ratings):
    raw = target["tables"][ASSIGNMENT]
    groups = defaultdict(list)
    for row in RECORD.iter_unpack(raw):
        groups[row[2]].append(row)
    next_id = max(row[0] for group in groups.values() for row in group) + 1
    shapes, tactics = native_shapes(target["tables"])
    gk_slots = defaultdict(set)
    for tactic, role, packed in struct.iter_unpack("<III", target["tables"]["TacticsFormation.bin"]):
        if role == 0:
            gk_slots[tactic].add((packed >> 16) & 15)
    changed_teams = {}
    for tid in sorted(selected.keys() | leftovers.keys()):
        physical = clubs[tid]["physical_team_id"]
        baseline = target["native_rosters"][physical]
        by_native = {row[1]: row for row in groups[physical]}
        preferred = [row.player_id for row in baseline[:11]]
        rows = []
        if tid in selected:
            entries = [(mapping[row.player_id], row.shirt) for row in selected[tid]]
        else:
            by_shirt = {row.player_id: row.shirt for row in baseline}
            entries = [(nid, by_shirt[nid]) for nid in leftovers[tid]]
        for nid, shirt in entries:
            original = by_native.get(nid)
            if original:
                row_id = original[0]
            else:
                row_id = next_id
                next_id += 1
            flags = original[3] & 0xffff0000 if original else 0
            rows.append((row_id, nid, physical, flags | shirt))
        roles = [slot["role"] for slot in shapes[physical]]
        order = starting_order(rows, records, preferred, roles, ratings)
        if any(gk_slots[tactic] != {roles.index(0)} for tactic in tactics[physical]):
            raise ValueError(f"goalkeeper slot differs across native tactics for {tid}")
        changed_teams[physical] = [(entry, nid, team, flags | i << 8)
                                   for i, (entry, nid, team, flags) in enumerate(rows[j] for j in order)]
    patched = b"".join(RECORD.pack(*row) for tid, group in groups.items()
                       for row in changed_teams.get(tid, group))
    after = parse_pes21_assignments(patched)
    for tid, desired in selected.items():
        actual = after[clubs[tid]["physical_team_id"]]
        if sorted((row.player_id, row.shirt) for row in actual) != sorted(
                (mapping[row.player_id], row.shirt) for row in desired):
            raise ValueError(f"roster differs from FL27 after staging: {tid}")
    actual_ids = [row[0] for row in RECORD.iter_unpack(patched)]
    if len(set(actual_ids)) != len(actual_ids):
        raise ValueError("duplicate assignment IDs")
    for tid, club in target["teams"].items():
        if tid not in selected and tid not in leftovers:
            physical = club["physical_team_id"]
            if after[physical] != target["native_rosters"][physical]:
                raise ValueError(f"unrelated roster changed: {tid}")
    return patched, after


def stage(target, paths, history, face_inventory, registry, output):
    from pes21_rating.rating import decode_playerbin_record

    layout = source_rating_fields()
    pc_records, pc, native, pc_rosters, clubs, team_map, team_review, stats, edits, evidence = read_source(paths, target)
    records, _ = player_data(target["tables"]["Player.bin"])
    tables = read_tables(paths["native_cpk"])
    historical = {p.name: table_raw(p) for p in history.glob("*.bin")}
    if {"Player.bin", "PlayerAssignment.bin", "PlayerAppearance.bin", "BootsList.bin",
            "SpecialPlayerAssignment.bin"} - historical.keys():
        raise ValueError("historic native ownership tables are incomplete")
    owners = target["owners"].copy()
    registration = {row["ef_base_id"]: row for row in json.loads(registry.read_bytes())["players"]}
    face_ids = protected_face_ids(face_inventory)
    baseline = paths["native_cpk"].parent.parent
    portrait_cpk = baseline / "LooseCpk/dt241_mobile_all.cpk"
    portraits, portraits_base = index_cpk(portrait_cpk)
    asset_ids = face_ids | {int(m[1]) for name in portraits if (m := re.fullmatch(r"common/player/(\d+)\.png", name))}
    deleted = fixed_ids(tables["PlayerDeleteList.bin"], 4, (0,))
    resolved = reconcile_identities({pid: pc[pid] for pid in stats}, native, owners, registration,
                                    asset_ids, records)
    selected, leftovers, held = draft_squads(target, clubs, team_map, pc_rosters, resolved, stats, records)
    exact_players = {row.player_id for entries in selected.values() for row in entries}
    retained = {nid for tid, club in clubs.items() if tid not in selected for nid in leftovers.get(
        tid, [r.player_id for r in target["native_rosters"][club["physical_team_id"]]])}
    ratings_only = {pid for pid, identity in resolved.items() if pid not in exact_players
                    and identity.native_id in retained
                    and (stats[pid].registered_position == 0) ==
                        (read_bits(records[identity.native_id], 434, 4) == 0)}
    active = exact_players | ratings_only
    newly_active = {pid: resolved[pid] for pid in active if resolved[pid].native_id is None}
    reserved_ids = set(owners) | {int(row["native_player_id"]) for row in registration.values()}
    reserved_ids |= {row.native_id for row in resolved.values() if row.native_id is not None}
    reserved_ids |= {candidate for row in resolved.values() for candidate in row.alternatives}
    reserved = {str(nid): {"native_player_id": nid, "registry": {}} for nid in reserved_ids}
    allocations = allocate_players(tables, historical, reserved, newly_active, asset_ids)
    new_by_pc = {row["base_id"]: row for row in allocations}
    mapping, new_version_ids = {}, {}
    ratings = {int(pid): int(ovr) for pid,ovr in re.findall(r"\{(\d+)u,\s*(\d+),", target["ratings"])}
    output_ratings = {int(pid): (int(ovr),int(role)) for pid,ovr,role in re.findall(
        r"\{(\d+)u,\s*(\d+),\s*(\d+)\}", target["ratings"])}
    roster_report = []
    for pid in sorted(active):
        resolution = resolved[pid]
        if resolution.native_id is None:
            slot = new_by_pc[pid]
            nid, donor = slot["native_player_id"], slot["physical_source_id"]
            template = new_record(records.pop(donor), pc_records[pid], nid, pc[pid].name)
            new_version_ids[donor] = nid
        else:
            nid = resolution.native_id
            template = records[nid]
        if nid not in owners:
            key = resolution.base_id or (0xc0000000 | pid)
            if key in owners.values():
                raise ValueError(f"reused canonical player key: {key}")
            owners[nid] = key
        if not 40 <= stats[pid].overall <= 99:
            raise ValueError(f"OVR exceeds supported native UI range: {pid}/{stats[pid].overall}")
        old_ovr = ratings.get(nid) if resolution.native_id is not None else None
        records[nid] = import_ratings(template, stats[pid], layout)
        ratings[nid] = stats[pid].overall
        output_ratings[nid] = (stats[pid].overall, stats[pid].registered_position)
        mapping[pid] = nid
        roster_report.append({"fl27_player_id": pid, "native_id": nid, "canonical_id": owners[nid],
                              "name": pc[pid].name, "identity_status": resolution.status,
                              "roster_scope": "exact_club" if pid in exact_players else "ratings_only",
                              "old_flnx_ovr": old_ovr, "fl27_ovr": stats[pid].overall,
                              "rating_source": "EDIT" if pid in edits else "CPK"})
    if len(records) != 43074 or len(set(mapping.values())) != len(mapping):
        raise ValueError("fixed player count or one-to-one identity mapping failed")
    players = b"".join(records[key] for key in sorted(records))
    assignments, after = patch_memberships(target, clubs, selected, leftovers, mapping, records, ratings)
    versions = [(new_version_ids.get(pid, pid), version)
                for pid, version in struct.iter_unpack("<II", tables["InstallVersionPlayer.bin"])]
    if len(versions) != len(records) or {pid for pid, _ in versions} != records.keys():
        raise ValueError("InstallVersionPlayer row set differs from Player.bin")
    remaining_deleted = deleted - (set(mapping.values()) | set(new_version_ids))
    replacements = {
        "Player.bin": players, ASSIGNMENT: assignments,
        "InstallVersionPlayer.bin": b"".join(struct.pack("<II", *row) for row in sorted(versions, key=lambda r:(r[1],r[0]))),
        "PlayerDeleteList.bin": b"".join(struct.pack("<I", value) for value in sorted(remaining_deleted)),
    }
    club_status = []
    for row in team_review:
        tid = row["team_id"]
        reason, players_held = held.get(tid, ("no_matching_club_in_fl27", []))
        club_status.append({"team_id": tid, "club": row["club"], "club_fl27": row.get("fl27_club"),
                            "status": "exact_fl27" if tid in selected else "review",
                            "reason": "" if tid in selected else reason,
                            "held_player_ids": " ".join(map(str, players_held))})
    report = {"baseline_build_id":target["manifest"]["build_id"],
              "clubs_exact":len(selected), "clubs_review":len(clubs)-len(selected),
              "clubs_without_source":len(clubs)-len(team_map), "clubs_adjusted_for_departures":len(leftovers),
              "players_with_fl27_ratings":len(mapping), "edit_ratings":len(active & edits),
              "players_with_ratings_only":len(ratings_only),
              "players_with_changed_display_ovr":sum(row["old_flnx_ovr"] is not None and
                 row["old_flnx_ovr"] != row["fl27_ovr"] for row in roster_report),
              "identity_counts":dict(Counter(row["identity_status"] for row in roster_report)),
              "new_native_slots":len(allocations), "native_roster_rows_before":len(tables[ASSIGNMENT])//16,
              "native_roster_rows_after":len(assignments)//16, **evidence}
    with tempfile.TemporaryDirectory(prefix=".fl27-full-", dir=output.parent) as temp:
        result = Path(temp) / "result"
        loose = result / "update/LooseCpk"
        loose.mkdir(parents=True)
        replacement_manifest = {}
        for name, raw in replacements.items():
            if raw != tables[name]:
                encoded = result / name
                encoded.write_bytes(encode_pes21_wesys(raw))
                replacement_manifest[PREFIX+name] = str(encoded)
        replace_file = result / "replace.json"
        replace_file.write_bytes(json_bytes(replacement_manifest))
        dest = loose / CPK_NAME
        subprocess.run([sys.executable, str(ROOT/"tools/repack_cpk_members.py"), str(paths["native_cpk"]),
                        str(dest), "--replace-manifest", str(replace_file)], check=True)
        count, changed = compare_archive(paths["native_cpk"], dest)
        idx, base = index_cpk(dest)
        if set(changed) != replacement_manifest.keys() or any(decoded_member(dest,idx,base,PREFIX+name)!=raw
                                                               for name,raw in replacements.items()):
            raise ValueError("repacked FL27 player tables differ")
        for pc_id,nid in mapping.items():
            if decode_playerbin_record(records[nid],0) != stats[pc_id]:
                raise ValueError(f"staged OVR inputs differ: {pc_id}/{nid}")
        for path in replacement_manifest.values():
            Path(path).unlink()
        replace_file.unlink()
        manifest = target["manifest"]
        neutral_ids = [row["native_player_id"] for row in allocations]
        portrait_sha = None
        if neutral_ids:
            neutral = result / "neutral.png"
            neutral_portrait(neutral)
            portrait_output = loose / portrait_cpk.name
            added = {f"common/player/{nid}.png": neutral for nid in neutral_ids}
            if set(added) & portraits.keys():
                raise ValueError("new FL27 portrait would overwrite a native owner's asset")
            add_cpk_members(portrait_cpk, portrait_output, added)
            portrait_index, portrait_base = index_cpk(portrait_output)
            if set(portrait_index) != portraits.keys() | added.keys():
                raise ValueError("rebuilt portrait CPK entries do not match the update")
            neutral_bytes = neutral.read_bytes()
            for name in portrait_index:
                expected = (neutral_bytes if name in added else
                            cpk_member(portrait_cpk, portraits, portraits_base, name))
                if cpk_member(portrait_output, portrait_index, portrait_base, name) != expected:
                    raise ValueError(f"rebuilt portrait differs: {name}")
            neutral.unlink()
            portrait_sha = sha256_file(portrait_output)
            portrait_entry = next(row for row in manifest["files"] if row["name"] == portrait_output.name)
            portrait_entry.update(size=portrait_output.stat().st_size, sha256=portrait_sha)
        pair = digest(json_bytes([manifest["build_id"], portrait_sha,
                                  {name:digest(raw) for name,raw in replacements.items()}]))[:16]
        manifest["build_id"] = pair
        entry = next(row for row in manifest["files"] if row["name"] == CPK_NAME)
        entry.update(size=dest.stat().st_size, sha256=sha256_file(dest))
        write_manifest(result/"update",manifest)
        selector = result/"selector"
        selector.mkdir()
        catalog = target["catalog"]
        (selector/"catalog.json").write_bytes(json_bytes(catalog))
        (selector/TEAM_INCLUDE).write_text(paired_team_include(catalog,pair),encoding="utf-8")
        rating_text = ("static const ExhibitionMigrationPlayerRating exhibition_player_migration_canary_ratings[] = {\n"
                       + "".join(f"    {{{nid}u, {ovr}, {role}}},\n" for nid,(ovr,role) in sorted(output_ratings.items()))
                       + "};")
        (selector/ROSTER_INCLUDE).write_text(
            make_include(catalog,assignments,players,pair,rating_text,expected_teams=len(target["teams"])),encoding="utf-8")
        active_native = {r.player_id for team in target["teams"].values() for r in after[team["physical_team_id"]]}
        pc_by_native = {nid:pid for pid,nid in mapping.items()}
        ef, pc_only = [], []
        for nid in sorted(active_native):
            identity = owners[nid]
            name = native[nid].name if nid in native else pc[pc_by_native[nid]].name
            if identity < 0x80000000:
                ef.append({"status":"active","native_player_id":nid,"portrait_asset_id":nid,
                           "canonical_name":name,"ef_base_id":identity})
            else:
                pc_only.append({"native_player_id":nid,"fl26_player_id":identity & 0x7fffffff,"name":name})
        scorer, _ = render_scorers(catalog,after,{pid:read_bits(row,434,4) for pid,row in records.items()},
                                   {"players":ef},{"player_slots":pc_only},expected_teams=len(target["teams"]))
        (selector/SCORER_INCLUDE).write_text(scorer,encoding="utf-8")
        assert scorer_ids(scorer)=={pid:owners[pid] for pid in active_native}
        (result/"identity-map.json").write_bytes(json_bytes({str(pid): dict(resolved[pid].__dict__) | {
            "applied_native_id":mapping.get(pid),"canonical_id":owners.get(mapping.get(pid)),
            "fl27_name":pc[pid].name}
            for pid in sorted(resolved)}))
        for name, rows in (("rosters.csv",club_status),("players.csv",roster_report)):
            with (result/name).open("w",encoding="utf-8-sig",newline="") as stream:
                writer=csv.DictWriter(stream,list(rows[0]))
                writer.writeheader()
                writer.writerows(rows)
        report.update(build_id=pair, cpk_members_checked=count, changed_tables=changed, dt200_sha256=entry["sha256"],
                      neutral_portraits_added=len(neutral_ids),dt241_sha256=portrait_sha,
                      matching_nro="needs_build")
        (result/"stage-report.json").write_bytes(json_bytes(report))
        result.rename(output)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("plan", "history", "face-inventory", "registry", "output"):
        parser.add_argument("--"+key,type=Path,required=True)
    parser.add_argument("--decryptor",type=Path)
    parser.add_argument("--rating-library",type=Path,help="local src directory of pes21-player-rating")
    args=parser.parse_args()
    try:
        if args.rating_library:
            sys.path.insert(0,str(args.rating_library.resolve()))
        previous=json.loads(args.plan.read_bytes())
        inputs=previous["inputs"]
        if "decryptor" in inputs and (not args.decryptor or
                args.decryptor.resolve()!=Path(inputs["decryptor"]["path"]).resolve()):
            raise ValueError("explicitly supply the same local EDIT decryptor used in the preview")
        target=load_inputs(inputs)
        output=local_output(args.output)
        if output.exists():
            raise ValueError("output directory already exists")
        output.parent.mkdir(parents=True,exist_ok=True)
        report=stage(target,target["paths"],args.history,args.face_inventory,args.registry,output)
        print(json.dumps(report,ensure_ascii=False))
    except (OSError,ValueError,KeyError,ImportError,subprocess.SubprocessError) as error:
        parser.exit(1,f"FL27 offline import: {error}\n")


if __name__=="__main__":
    main()
