#!/usr/bin/env python3
"""Build a private two-scene entrance table from the user's compatible inputs.

The installed walkout remains scene 0x10001. The stock Mobile entrance is
appended as 0x10002 for Mini Soccer. No CPK, OBB, or existing table is modified.
Only the small runtime sidecar is emitted; proprietary table bytes stay local.
"""
from __future__ import annotations

import argparse
import copy
import hashlib
import json
from pathlib import Path
import struct
import zlib

from entrance_scene_canary import Cpk
from fixdemo_scene_table import parse_scene_table, serialize_scene_table
from prepare_loose_cpk import member_name, source_members
from prepare_runtime import read_cpk_packet

TABLE = "common/demo/fixdemo/ent/table_ent.bin"


def fnv(data: bytes) -> int:
    value = 2166136261
    for byte in data:
        value = ((value ^ byte) * 16777619) & 0xffffffff
    return value


def stock_table(obb: Path) -> bytes:
    _, offset, length = source_members(obb, ("dt220_mobile_all.cpk",))[0]
    with obb.open("rb") as stream:
        header = read_cpk_packet(stream, offset, b"CPK ")[0]
        toc = int(header["TocOffset"])
        rows = read_cpk_packet(stream, offset + toc, b"TOC ")
        matches = [row for row in rows if member_name(row) == TABLE]
        if len(matches) != 1:
            raise ValueError("stock entrance table must be unique")
        row = matches[0]
        start = min(toc, int(header["ContentOffset"])) + int(row["FileOffset"])
        size = int(row["FileSize"])
        if (size != int(row["ExtractSize"]) or not 56 <= size <= 65536 or
                start < 0 or start + size > length):
            raise ValueError("unsupported stock table bounds/compression")
        stream.seek(offset + start)
        data = stream.read(size)
    if data[3:8] == b"WESYS":
        packed, decoded = struct.unpack_from("<II", data, 8)
        if packed != len(data) - 16 or not 56 <= decoded <= 65536:
            raise ValueError("unsupported stock WESYS bounds")
        unpacker = zlib.decompressobj()
        data = unpacker.decompress(data[16:], decoded + 1)
        if len(data) != decoded or not unpacker.eof or unpacker.unused_data:
            raise ValueError("invalid stock WESYS data")
    return data


def combine(current: dict, stock: dict) -> dict:
    for table in (current, stock):
        if (table["kind"] != 1 or len(table["cuts"]) != 1 or
                len(table["scenes"]) != 1 or table["has_controls"] or
                table["controls"] or table["condition_count"] != 10 or
                table["file_count"] != 10 or
                table["scenes"][0]["cuts"][-1]["cut_id"] != 0):
            raise ValueError("unreviewed entrance table layout")
    if stock["scenes"][0]["name"] != "ENT_MOBILE_CMN":
        raise ValueError("expected the stock Mobile entrance")
    result = copy.deepcopy(current)
    cut = copy.deepcopy(stock["cuts"][0])
    cut.update(id=0x10002, name="NX_MINI_STOCK_ENTRANCE")
    scene = copy.deepcopy(stock["scenes"][0])
    scene.update(id=0x10002, name="NX_MINI_STOCK_ENTRANCE")
    for row in scene["cuts"]:
        if row["cut_id"] == 0x10001:
            row["cut_id"] = 0x10002
        elif row["cut_id"] != 0:
            raise ValueError("unexpected stock cut reference")
    result["cuts"].append(cut)
    result["scenes"].append(scene)
    encoded = serialize_scene_table(result)
    if parse_scene_table(encoded, 1) != result:
        raise ValueError("combined entrance table does not roundtrip")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stock-obb", type=Path, required=True)
    parser.add_argument("--current-cpk", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--header-output", type=Path, required=True)
    args = parser.parse_args()
    stock = stock_table(args.stock_obb)
    current_cpk = Cpk(args.current_cpk)
    current = current_cpk.read(TABLE)
    combined = combine(parse_scene_table(current, 1), parse_scene_table(stock, 1))
    # All stock camera/actor motions must already exist in the installed CPK.
    for cut in combined["cuts"]:
        for variant in cut["variants"]:
            for name in filter(None, variant["files"]):
                if "common/demo/fixdemo/ent/cut_data/" + name not in current_cpk.index:
                    raise ValueError("missing preserved entrance dependency: " + name)
    data = serialize_scene_table(combined)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(data)
    pins = {"original": current, "table": data}
    lines = ["/* Generated format/identity pins only; no proprietary payload. */",
             "#ifndef FNX_MINI_SOCCER_INTRO_DATA_H", "#define FNX_MINI_SOCCER_INTRO_DATA_H"]
    for name, raw in pins.items():
        lines += [f"#define MINI_INTRO_{name.upper()}_BYTES {len(raw)}u",
                  f"#define MINI_INTRO_{name.upper()}_FNV 0x{fnv(raw):08x}u"]
    lines += ["#endif", ""]
    args.header_output.write_text("\n".join(lines), encoding="utf-8")
    report = {"schema": "NX_MINI_INTRO_V1", "scene_ids": [65537, 65538],
              "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest(),
              "original_table_sha256": hashlib.sha256(current).hexdigest(),
              "stock_table_sha256": hashlib.sha256(stock).hexdigest(),
              "existing_cpk_modified": False}
    args.output.with_suffix(".json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report))


if __name__ == "__main__":
    main()
