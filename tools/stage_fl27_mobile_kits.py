#!/usr/bin/env python3
"""Stage a kit-only LooseCpk update for an installed FL27 Mobile roster pair."""

from __future__ import annotations

import argparse
import io
import json
import re
import tempfile
from collections import Counter
from concurrent.futures import ProcessPoolExecutor, as_completed
from functools import lru_cache
from pathlib import Path

from PIL import Image

from build_barca_real_madrid_mobile_kit_canary import (
    cpk_inventory, decode_wesys_payload, descriptor_texture_names, package_cpk,
    read_indexed, validate_cpk,
)
from build_eng_spa_mobile_kits import mobile_descriptor, safe_reference
from build_full_mobile_kit_migration import (
    BACK_SIZES, BODY_SIZES, KINDS, ROOT, load_json, render_preview_payload,
    sha256_file, source_descriptor, target_descriptor, write_payload,
)
from build_kit_preview_canary import thumbnail_members
from build_madrid_preserve_order import restore_order
from build_real_madrid_mobile_kit_canary import (
    convert_back, convert_body, decode_ftex_top, image_png_bytes, index_cpk, winning_member,
)
from package_native_club_license import enable_real_kits
from pesdb import parse_team_records
from prepare_loose_cpk import checked_cpk, read_manifest, write_manifest
from sync_fl27_transfers import team_name


TEAM_MEMBER = "common/etc/pesdb/Team.bin"
LABELS = ("dt120", "dt200", "dt240")

# PES21 descriptor offsets and packed fields documented by Sider's kitinfo.cpp.
KIT_BYTES = dict(ShortSleevesModel=0, ShirtModel=1, LongSleevesType=2,
                 ShortsModel=3, Collar=20, WinterCollar=21)
KIT_RGB = dict(ShirtColor1=4, ShirtColor2=7, ShortsColor=10, SocksColor=13,
               UndershirtColor=16)
KIT_BITS = {
    "TightKit": (26, 15, 1), "ShirtPattern": (36, 5, 3), "SleeveLimits": (26, 13, 2),
    "Name": (30, 0, 1), "NameShape": (28, 14, 2), "NameY": (28, 3, 6),
    "NameSize": (28, 9, 5), "NameStretch": (37, 0, 2), "BackNumberY": (24, 0, 5),
    "BackNumberSize": (24, 5, 5), "BackNumberSpacing": (24, 10, 4),
    "BackNumberType": (28, 2, 1), "ChestNumberX": (26, 3, 5),
    "ChestNumberY": (24, 14, 5), "ChestNumberSize": (26, 8, 5),
    "ShortsNumberSide": (22, 15, 1), "ShortsNumberX": (22, 5, 5),
    "ShortsNumberY": (22, 0, 5), "ShortsNumberSize": (22, 10, 5),
    "RightShortX": (30, 11, 5), "RightShortY": (32, 0, 5),
    "RightLongX": (32, 15, 5), "RightLongY": (34, 4, 5),
    "LeftShortX": (30, 1, 5), "LeftShortY": (30, 6, 5),
    "LeftLongX": (32, 5, 5), "LeftLongY": (32, 10, 5),
}


def kitserver_fields(descriptor: bytes, config: dict[str, str]) -> bytes:
    result = bytearray(descriptor)
    for key in config.keys() & KIT_BYTES.keys():
        result[KIT_BYTES[key]] = int(config[key])
    for key in config.keys() & KIT_RGB.keys():
        value = config[key]
        if not re.fullmatch(r"#[0-9a-fA-F]{6}", value):
            raise ValueError(f"invalid Sider RGB field: {key}={value}")
        offset = KIT_RGB[key]
        result[offset:offset + 3] = bytes.fromhex(value[1:])
    for key in config.keys() & KIT_BITS.keys():
        offset, bit, width = KIT_BITS[key]
        length = (bit + width + 7) // 8
        mask = ((1 << width) - 1) << bit
        value = int(config[key]) << bit
        if value & ~mask:
            raise ValueError(f"Sider descriptor field out of range: {key}={config[key]}")
        original = int.from_bytes(result[offset:offset + length], "little")
        result[offset:offset + length] = ((original & ~mask) | value).to_bytes(length, "little")
    return bytes(result)


def local_path(root: Path, relative: str) -> Path:
    path = (root / relative.replace("\\", "/")).resolve()
    if not path.is_relative_to(root.resolve()):
        raise ValueError(f"kit path is outside {root}: {relative!r}")
    return path


def sider_map(kit_root: Path) -> dict[int, Path]:
    paths = {}
    for line in (kit_root / "map.txt").read_text(encoding="utf-8-sig").splitlines():
        entry = line.partition("#")[0].strip()
        if entry:
            match = re.fullmatch(r'(\d+)\s*,\s*"([^"]+)"', entry)
            if not match:
                raise ValueError(f"unexpected Sider map entry: {entry}")
            paths[int(match[1])] = local_path(kit_root, match[2])
    return paths


def sider_variants(folder: Path) -> list[Path]:
    orders = []
    for filename in ("order.ini", "gk_order.ini"):
        lines = (folder / filename).read_text(encoding="utf-8-sig").splitlines()
        orders.append([value for line in lines if (value := line.partition(";")[0].strip())])
    if len(orders[0]) < 2 or not orders[1] or any("[" in entry for group in orders for entry in group):
        raise ValueError("unsupported Sider default kit order")
    return [local_path(folder, name) for name in (*orders[0][:2], orders[1][0])]


def read_sider_variant(folder: Path) -> tuple[dict[str, str], list[bytes]]:
    config = {}
    for line in (folder / "config.txt").read_text(encoding="utf-8-sig").splitlines():
        key, equal, value = line.partition(";")[0].partition("=")
        if equal:
            config[key.strip()] = value.strip()
    textures = [(folder / (safe_reference(config[key]) + ".ftex")).read_bytes()
                for key in ("KitFile", "BackNumbersFile")]
    return config, textures


def decode_texture(texture: bytes, sider: bool) -> Image.Image:
    # Hashless Kitserver FTEX exports omit the stock CPK's marker at offset 20.
    # Their embedded mip format is the same and still goes through all checks.
    if sider and texture[20:24] == bytes(4) and texture[48:64] == bytes(16):
        texture = texture[:20] + b"\x01" + texture[21:]
    return decode_ftex_top(texture)[0]


def convert_team(pc: list[dict], texture_root: str, sider_folder: Path | None,
                 source_id: int, mobile_id: int, transform: dict) -> dict:
    payloads = {label: {} for label in LABELS}
    preview_bodies = {}
    variants = sider_variants(sider_folder) if sider_folder else [None] * len(KINDS)
    for (kind, suffix, preview_kind), variant in zip(KINDS, variants, strict=True):
        descriptor, _ = winning_member(pc, source_descriptor(source_id, kind))
        if variant is None:
            refs = descriptor_texture_names(descriptor)
            textures = [winning_member(pc, texture_root + safe_reference(ref) + ".ftex")[0]
                        for ref in refs[:2]]
        else:
            config, textures = read_sider_variant(variant)
            descriptor = kitserver_fields(descriptor, config)
        body, back = (decode_texture(texture, variant is not None) for texture in textures)
        if body.size not in BODY_SIZES or back.size not in BACK_SIZES:
            raise ValueError(f"unverified {kind} atlas layouts {body.size}/{back.size}")

        prefix = f"u{mobile_id:04d}{suffix}"
        body_png = image_png_bytes(convert_body(body, transform), optimize=False)
        uniform = "Models/character/Uniform16"
        payloads["dt120"][f"{uniform}/D/{prefix}.png"] = body_png
        payloads["dt120"][f"{uniform}/Font/{prefix}_back.png"] = image_png_bytes(
            convert_back(back, transform), optimize=False)
        payloads["dt200"][target_descriptor(mobile_id, kind)] = mobile_descriptor(descriptor, prefix)
        if preview_kind is not None:
            preview_bodies[preview_kind] = body_png
    return {"payloads": payloads, "preview_bodies": preview_bodies}


def identity_rows(catalog: dict) -> dict[int, tuple]:
    fields = ("physical_team_id", "display_name", "source_name", "category")
    return {row["team_id"]: tuple(row[key] for key in fields) for row in catalog["teams"]}


def source_teams(catalog: dict, plan: dict, teams_pc: dict) -> list[dict]:
    nations = {entry["key"] for entry in catalog["categories"] if entry["kind"] == "national"}
    mapped = {row["team_id"]: row for row in plan["team_mapping"]}
    clubs = {row["team_id"] for row in catalog["teams"] if row["category"] not in nations}
    if set(mapped) != clubs or len(mapped) != len(plan["team_mapping"]):
        raise ValueError("transfer plan does not have exactly one entry per playable club")
    results = []
    for row in catalog["teams"]:
        logical = row["team_id"]
        scope = "national" if row["category"] in nations else "club"
        source_id = None
        if scope == "national":
            names = {team_name(row[key]) for key in ("display_name", "source_name")}
            if logical in teams_pc and team_name(teams_pc[logical].name) in names:
                source_id = logical
        else:
            decision = mapped[logical]
            if decision["status"] == "mapped":
                source_id = decision["fl27_team_id"]
                if (decision["club"] != row["display_name"] or source_id not in teams_pc or
                        decision["fl27_club"] != teams_pc[source_id].name):
                    raise ValueError(f"FL27 and Mobile identity report disagree for club {logical}")
        results.append(dict(team_id=logical, native_id=row["physical_team_id"],
                            team=row["display_name"], scope=scope, fl27_id=source_id))
    targets = {row["native_id"] for row in results}
    sources = [row["fl27_id"] for row in results if row["fl27_id"] is not None]
    if len(targets) != len(results) or len(set(sources)) != len(sources):
        raise ValueError("ambiguous source or destination team slot")
    return results


def matching_baseline(update: Path, fallback: list[Path]) -> tuple[dict, dict]:
    manifest = read_manifest(update)
    if manifest["version"] != 2:
        raise ValueError("a full V2 LooseCpk roster pair is required")
    paths = {}
    for entry in manifest["files"]:
        name = entry["name"]
        for root in (update, *fallback):
            path = root / "LooseCpk" / name
            if (path.is_file() and path.stat().st_size == entry["size"] and
                    sha256_file(path) == entry["sha256"]):
                checked_cpk(path)
                paths[name] = path
                break
        else:
            raise ValueError(f"no CPK matches the current roster manifest: {name}")
    return manifest, paths


def existing_payload(index: dict, member: str, payload: bytes) -> bool:
    if member.lower() not in index["rows"]:
        return False
    previous = read_indexed(index, member)
    if previous == payload:
        return True
    if not member.endswith(".png"):
        return False
    with Image.open(io.BytesIO(previous)) as before, Image.open(io.BytesIO(payload)) as after:
        return before.size == after.size and before.convert("RGBA").tobytes() == after.convert("RGBA").tobytes()


def kit_worker(paths: list[Path], texture_root: str, team: dict, sider_folder: Path | None,
               transform: dict) -> dict:
    indexes = worker_indexes(tuple(paths))
    return convert_team(indexes, texture_root, sider_folder, team["fl27_id"], team["native_id"], transform)


@lru_cache(maxsize=1)
def worker_indexes(paths: tuple[Path, ...]) -> list[dict]:
    return [index_cpk(path, path.name, i) for i, path in enumerate(paths)]


def build(args: argparse.Namespace, staging: Path) -> dict:
    fl27 = args.fl27.resolve()
    season = fl27 / "download/data_s2627.cpk"
    plan = load_json(args.transfer_plan)
    original_catalog = Path(plan["inputs"]["catalog"]["path"])
    if (sha256_file(season) != plan["inputs"]["season_0"]["sha256"] or
            sha256_file(original_catalog) != plan["inputs"]["catalog"]["sha256"]):
        raise ValueError("FL27 source database or original Mobile catalog differs from the club mapping inputs")
    catalog = load_json(args.catalog)
    if identity_rows(catalog) != identity_rows(load_json(original_catalog)):
        raise ValueError("native team identities differ from the verified transfer plan")
    pc_db = index_cpk(season, season.name, 0)
    teams_pc = parse_team_records(decode_wesys_payload(read_indexed(pc_db, TEAM_MEMBER), TEAM_MEMBER)[0], "pes21")
    teams = source_teams(catalog, plan, teams_pc)

    kit_root = fl27 / "SiderAddons/content/kits"
    sider = sider_map(kit_root)
    manifest, matched = matching_baseline(args.roster_update, args.fallback)
    base_paths = {label: matched[f"{label}_mobile_all.cpk"] for label in LABELS}
    base = {label: index_cpk(path, label, 0) for label, path in base_paths.items()}
    config = load_json(ROOT / "data/real_madrid_mobile_kit_canary.json")
    texture_root = config["football_life"]["texture_root"]
    pc_cpks = [fl27 / "Data/dt34_g4.cpk", season, *args.kit_overlay]
    print(f"Verified {len(matched)} baseline archives and {len(teams)} playable team identities", flush=True)

    payloads = {label: {} for label in LABELS}
    paths = {label: {} for label in LABELS}
    preview_jobs = {}
    admitted = set()
    old_team = read_indexed(base["dt200"], TEAM_MEMBER)
    with ProcessPoolExecutor(max_workers=args.workers) as executor:
        jobs = {}
        for team in teams:
            source_id = team["fl27_id"]
            if source_id is None:
                team.update(status="no_verified_fl27_identity")
                continue
            team["source"] = "sider" if source_id in sider else "cpk"
            future = executor.submit(kit_worker, pc_cpks, texture_root, team, sider.get(source_id), config["atlas_transform"])
            jobs[future] = team
        for number, future in enumerate(as_completed(jobs), 1):
            team = jobs[future]
            try:
                converted = future.result()
            except (FileNotFoundError, KeyError, ValueError) as error:
                team.update(status="kit_unavailable", reason=str(error))
                continue
            admitted.add(team["native_id"])
            team["changed_members"] = 0
            for label, members in converted["payloads"].items():
                for member, payload in members.items():
                    if not existing_payload(base[label], member, payload):
                        write_payload(staging, label, member, payload, payloads[label], paths[label])
                        team["changed_members"] += 1
            for kind, body in converted["preview_bodies"].items():
                names = thumbnail_members(base["dt240"], team["native_id"], kind)
                if not names:
                    raise ValueError(f"missing native preview for team {team['native_id']}: {kind}")
                template = read_indexed(base["dt240"], names[0])
                preview_jobs[executor.submit(render_preview_payload, body, template)] = (team, names)
            if number % 25 == 0 or number == len(jobs):
                print(f"Checked kit set {number}/{len(jobs)}", flush=True)

        for future in as_completed(preview_jobs):
            team, names = preview_jobs[future]
            payload = future.result()
            for name in names:
                if not existing_payload(base["dt240"], name, payload):
                    write_payload(staging, "dt240", name, payload, payloads["dt240"], paths["dt240"])
                    team["changed_members"] += 1

    if not admitted:
        raise ValueError("no complete FL27 kit set could be converted")
    updated_team, flags = enable_real_kits(old_team, admitted)
    changed_flags = {row["team_id"] for row in flags if row["before"] != row["after"]}
    if changed_flags:
        write_payload(staging, "dt200", TEAM_MEMBER, updated_team, payloads["dt200"], paths["dt200"])
    for team in teams:
        if team["native_id"] in admitted:
            changed = team["changed_members"] or team["native_id"] in changed_flags
            team["status"] = "updated" if changed else "already_matches"

    update = staging / "update"
    dest = update / "LooseCpk"
    dest.mkdir(parents=True)
    report = {}
    for label, expected in payloads.items():
        if not expected:
            continue
        inventory = cpk_inventory(base_paths[label])
        actions = {member: "replace" if member in inventory else "add" for member in expected}
        work = staging / label
        work.mkdir()
        packaged = package_cpk(ROOT, work, label, base_paths[label], actions, expected, paths[label])
        additions = sorted(set(expected) - set(inventory))
        name = f"{label}_mobile_all.cpk"
        candidate = dest / name
        restore_order(Path(packaged["candidate"]), candidate, [*inventory, *additions])
        result = validate_cpk(base_paths[label], candidate, actions, expected)
        row = next(row for row in manifest["files"] if row["name"] == name)
        row.update(size=result["size"], sha256=result["candidate_sha256"])
        report[name] = {"size": row["size"], "sha256": row["sha256"],
                        "actions": dict(Counter(actions.values())),
                        "other_members_verified": result["unrelated_members_byte_identical"]}
    if not report:
        raise ValueError("the entire FL27 kit set already matches the installed baseline")
    write_manifest(update, manifest)
    if read_manifest(update) != manifest:
        raise ValueError("written manifest differs from verified package")
    return {"fl27_version": (fl27 / "version.ini").read_text().strip(),
            "roster_pair": manifest["build_id"], "hardware_tested": False,
            "counts": {scope: dict(Counter(row["status"] for row in teams if row["scope"] == scope))
                       for scope in ("club", "national")},
            "kit_flags_changed": sorted(changed_flags), "archives": report, "teams": teams}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    for flag in ("fl27", "catalog", "transfer-plan", "roster-update", "output"):
        parser.add_argument(f"--{flag}", type=Path, required=True)
    parser.add_argument("--fallback", type=Path, action="append", default=[])
    parser.add_argument("--kit-overlay", type=Path, action="append", default=[],
                        help="Additional verified FL27 kit archives in load order")
    parser.add_argument("--workers", type=int, default=6)
    args = parser.parse_args()
    output = args.output.resolve()
    if output.exists():
        raise FileExistsError(output)
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="fl27-kit-stage-", dir=output.parent) as workspace:
        staging = Path(workspace)
        report = build(args, staging)
        (staging / "update/kit-report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        (staging / "update").rename(output)
    print(json.dumps(report["counts"], indent=2))


if __name__ == "__main__":
    main()
