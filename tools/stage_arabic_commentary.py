"""Build a local, optional Arabic voice pack for the FNX Mobile sound graph."""
import argparse
import csv
import hashlib
import json
import re
import struct
import xml.etree.ElementTree as ET
import zlib
from collections import Counter
from pathlib import Path

from add_cpk_members_canary import build_toc_packet, packet_payload
from build_fl26_cup_catalog import cpk_member
from prepare_runtime import read_cpk_packet
from repack_cpk_members import patch_utf_rows
from stage_indonesia_commentary import Utf, fnv64, memory_awb, mobile_index
from stage_player_commentary import TABLES, kinds, rebuild_utf, validate_mobile_graph

ROLES = {"A1": ("20_MAIN", "A1"), "A1C": ("30_MAIN", "B1"), "A1A1C": ("40_MAIN", "A1B1")}
BUILD = "5751fb78acb52b65"


def member(path, suffix):
    index, base = mobile_index(path)
    key, = [k for k in index if k.endswith("/" + suffix)]
    return cpk_member(path, index, base, key)


def rc_trees(path):
    data = zlib.decompress(member(path, "rc_config.bin")[16:])
    count, = struct.unpack_from("<I", data)
    if count != 520:
        raise ValueError("expected the 2021 sound tree")
    keys = []
    for i in range(0, count-2, 2):
        tree, = struct.unpack_from("<I", data, 8 + 12*i)
        node, = struct.unpack_from("<I", data, 8 + 12*(i+1))
        length, = struct.unpack_from("<I", data, tree)
        if struct.unpack_from("<II", data, node) != (0xff01, 2021):
            raise ValueError("unknown RC node format")
        keys.append(data[tree+4:tree+4+length])
    return keys


def main_label(name):
    prefix, role, event = name.split("_", 2)
    if prefix != "AR" or role not in ROLES:
        raise ValueError("unknown speaker " + name)
    dest, speaker = ROLES[role]
    return dest, f"EN_{speaker}_{event}"


def adapt_control(control, mobile_patch):
    # RC nodes reference byte offsets in the final NUL-delimited string pool.
    # Change only the speaker prefix, without moving any subsequent label.
    if rc_trees(control) != rc_trees(mobile_patch):
        raise ValueError("unreviewed control trees")
    source = member(control, "rc_config.bin")
    data = bytearray(zlib.decompress(source[16:]))
    pos, size = struct.unpack_from("<II", data, 8 + 519*12)
    end = pos + size
    while pos < end:
        stop = data.index(0, pos, end)
        name = data[pos:stop].decode("ascii")
        if name not in ("", "SILENT", "B1_SILENT"):
            label = main_label(name)[1].encode("ascii")
            if len(label) > stop-pos:
                raise ValueError("RC string overflow")
            data[pos:stop] = label.ljust(stop-pos, bytes(1))
        pos = stop + 1
    packed = zlib.compress(data, 9)
    return source[:8] + struct.pack("<II", len(packed), len(data)) + packed


def rc_labels(path):
    rc = zlib.decompress(member(path, "rc_config.bin")[16:])
    count, = struct.unpack_from("<I", rc)
    offset, size = struct.unpack_from("<II", rc, 8 + 12 * (count - 1))
    return set(rc[offset:offset + size].decode("ascii").split("\0"))


def identities(migration, plan, registry):
    header = migration / "selector/exhibition_rosters_migration_canary_generated.inc"
    if f'#define PES21_PLAYER_MIGRATION_BUILD_ID "{BUILD}"' not in header.read_text("utf8"):
        raise ValueError("unreviewed roster build")
    active = {p["ef_base_id"]: p for p in json.loads(registry.read_bytes())["players"]
              if p["status"] == "active"}
    transfer = json.loads((migration / "identity-map.json").read_bytes())
    owners = Counter(int(r["applied_native_id"]) for r in transfer.values()
                     if r.get("applied_native_id"))
    players = {}
    for row in json.loads(plan.read_bytes())["players"]:
        base, native = row["base_id"], row["native_player_id"]
        evidence = row.get("source_identity_evidence") or {}
        applied = transfer.get(str(row["fl27_id"]), {})
        registered = active.get(base)
        if (registered and registered == row.get("registry")
                and base == row["fl27_id"] == evidence.get("base_id") == applied.get("base_id")
                and evidence.get("policy") == "base_id_name_biography_v1"
                and registered["fingerprint"] == row["fingerprint"] == evidence.get("canonical_fingerprint")
                and native == registered["native_player_id"] == applied.get("applied_native_id")
                and 0 < native <= 0x3ffff and owners[native] == 1):
            players[base] = native
    catalog = json.loads((migration / "selector/catalog.json").read_bytes())
    direct = {t["team_id"] for t in catalog["teams"] if t["team_id"] == t["physical_team_id"]}
    with (migration / "rosters.csv").open(encoding="utf-8-sig") as f:
        teams = {int(r["team_id"]) for r in csv.DictReader(f) if r["status"] == "exact_fl27"}
    return players, teams & direct


def target(bank, name, players, teams, arabic):
    if bank == "20_MAIN":
        if name in arabic:
            return main_label(name)
    elif bank == "00_TEAM":
        match = re.fullmatch(r"AR_A1_(?:T[A-Z0-9]+|V[12])_R(\d{4,5})(?:_\d\d)?", name)
        if match and int(match[1]) in teams:
            return bank, "EN" + name[2:]
    elif bank == "10_PLAYER":
        match = re.fullmatch(r"AR_((?:A1|B1|A1B1)_P[A-Z0-9]+_R)(\d{6})(_\d\d)?", name)
        if match and int(match[2]) in players:
            return bank, f"EN_{match[1]}{players[int(match[2])]:06d}{match[3] or ''}"


def audio(awb):
    magic, version, off, ident, reserved, n, align, key = struct.unpack_from("<4s4BIHH", awb)
    if (magic, off, ident, reserved, align, key) != (b"AFS2", 4, 2, 0, 32, 0) or version not in (1, 2):
        raise ValueError("unsupported AWB")
    ids = struct.unpack_from(f"<{n}H", awb, 16)
    offsets = struct.unpack_from(f"<{n+1}I", awb, 16 + 2*n)
    if ids != tuple(range(n)) or offsets[0] < 20 + 6*n or offsets[-1] != len(awb):
        raise ValueError("invalid streaming index")
    view = memoryview(awb)
    for i in range(n):
        start, end = (offsets[i] + 31) & ~31, offsets[i+1]
        if not start + 96 <= end <= len(awb):
            raise ValueError("invalid recording length")
        data = view[start:end]
        frames, delay, padding = struct.unpack_from(">IHH", data, 16)
        if (data[:8] != b"HCA\0\x02\0\0\x60" or data[40:46] != b"ciph\0\0"
                or data[8:16] != b"fmt\0\x01\x00\xbb\x80"
                or len(data) != 96 + frames * int.from_bytes(data[28:30], "big")):
            raise ValueError("expected plain mono 48 kHz HCA")
        yield data, frames*1024 - delay - padding


def select(path, bank, policy):
    top = Utf(member(path, bank + ".acb"))
    cues, waves = top.child("CueTable").rows, top.child("WaveformTable").rows
    recordings = list(audio(member(path, bank + ".awb")))
    result = {}
    for row in top.child("CueNameTable").rows:
        cue = cues[row["CueIndex"]]
        wave = waves[cue["ReferenceIndex"]]
        data, samples = recordings[wave["StreamAwbId"]]
        if (cue["ReferenceType"] != 1 or wave["Streaming"] != 1 or wave["EncodeType"] != 2
                or wave["NumSamples"] != samples or wave["SamplingRate"] != 48000):
            raise ValueError("incompatible source waveform")
        key = target(bank, row["CueName"], *policy)
        if key:
            if key in result:
                raise ValueError("ambiguous cue " + str(key))
            result[key] = (bytes(data), samples, cue["Length"])
    return result


def align_mobile_acb(raw):
    """Mirror the outer Mobile UTF layout, including the empty-table sentinel."""
    top = Utf(raw)
    if top.blobs % 32 or top.rows[0]["AcfMd5Hash"] != (0, 16):
        raise ValueError("unexpected mobile ACB prefix")
    out = bytearray(raw[:top.blobs])
    for field, kind in kinds(top).items():
        if kind != 11:
            continue
        part = top.blob(0, field)
        if not part:
            continue
        if field == "StreamAwbAfs2Header":
            out.extend(bytes(32))
        out.extend(bytes(-len(out) % 32))
        offset, fmt = top.cell(0, field)
        struct.pack_into(fmt, out, offset, len(out) - top.blobs, len(part))
        out.extend(part)
    out.extend(bytes(-len(out) % 32))
    struct.pack_into(">I", out, 4, len(out) - 8)
    return bytes(out)


def adapt(base, items):
    top = Utf(base)
    outer = dict(top.rows[0])
    n = len(items)
    awb = memory_awb([(i, data) for i, (_, (data, _, _)) in enumerate(items)])
    awb = awb[:4] + b"\x01" + awb[5:]
    for key, kind in kinds(top).items():
        if kind == 11:
            outer[key] = top.blob(0, key) or (0, 0)
    for key in TABLES:
        if not top.blob(0, key):
            continue
        table = top.child(key)
        rows = table.rows[:n]
        if not n or len(rows) != n:
            raise ValueError("mobile graph capacity exceeded")
        for i, (name, (_, samples, duration)) in enumerate(items):
            if key == "CueTable":
                rows[i].update(CueId=i, ReferenceIndex=i, Length=duration)
            elif key == "CueNameTable":
                rows[i].update(CueName=name, CueIndex=i)
            elif key == "WaveformTable":
                rows[i].update(Id=i, NumSamples=samples, SamplingRate=48000, LoopFlag=1,
                               Streaming=1, EncodeType=2, NumChannels=1)
        outer[key] = rebuild_utf(table, rows)
    outer["StreamAwbHash"] = hashlib.md5(awb).digest()
    outer["StreamAwbAfs2Header"] = awb[:20+6*n] + b"\0\0"
    acb = align_mobile_acb(rebuild_utf(top, [outer], compact_blobs=True))
    decoded = Utf(acb)
    if outer["Name"] in ("10_PLAYER", "00_TEAM"):
        # Same sequence/track graph on both name banks.
        validate_mobile_graph(decoded, expected_name=outer["Name"])
    names = decoded.child("CueNameTable").rows
    waves = decoded.child("WaveformTable").rows
    cues = decoded.child("CueTable").rows
    for i, (payload, samples) in enumerate(audio(awb)):
        if (names[i] != {"CueName": items[i][0], "CueIndex": i}
                or cues[i]["ReferenceIndex"] != i or waves[i]["Id"] != i
                or samples != waves[i]["NumSamples"] or payload != items[i][1][0]):
            raise ValueError("round trip failed")
    return acb, awb


def write_cpk(source, files, out):
    with source.open("rb") as f:
        header = read_cpk_packet(f, 0, b"CPK ")[0]
        h, template, encrypted = packet_payload(f, 0, b"CPK ")
        _, toc, toc_encrypted = packet_payload(f, header["TocOffset"], b"TOC ")
        _, etoc, etoc_encrypted = packet_payload(f, header["EtocOffset"], b"ETOC")
        if encrypted or toc_encrypted or etoc_encrypted or header["ContentOffset"] != 2048:
            raise ValueError("unexpected dt41 layout")
        f.seek(0)
        prefix = f.read(2048)
    rows = []
    with out.open("wb") as f:
        f.write(prefix)
        for path, content in sorted(files.items(), key=lambda item: item[0].lower()):
            directory, name = path.rsplit("/", 1)
            rows.append(dict(DirName=directory, FileName=name, FileOffset=f.tell()-2048,
                             FileSize=len(content), ExtractSize=len(content), ID=len(rows)))
            f.write(content)
            f.write(bytes(-f.tell() % 2048))
        size = sum(map(len, files.values()))
        fields = dict(ContentSize=f.tell()-2048, EnabledPackedSize=size,
                      EnabledDataSize=size, Files=len(files))
        dirs = [dict(LocalDir=r["DirName"], UpdateDateTime=0) for r in rows]
        dirs.append(dict(LocalDir="", UpdateDateTime=0))
        for tag, data in (("Toc", build_toc_packet(toc, rows, [])),
                          ("Etoc", rebuild_utf(Utf(etoc), dirs))):
            fields[tag+"Offset"] = f.tell()
            fields[tag+"Size"] = 16 + len(data)
            f.write(struct.pack("<4sIQ", tag.upper().encode().ljust(4), 255, len(data)))
            f.write(data)
            f.write(bytes(-f.tell() % 2048))
        f.seek(0)
        f.write(h + patch_utf_rows(template, [fields]))
    index, base = mobile_index(out)
    if set(index) != set(files) or base != 2048:
        raise ValueError("unexpected CPK directory")
    with out.open("rb") as f:
        for path, blob in files.items():
            f.seek(base + index[path]["FileOffset"])
            if index[path]["FileSize"] != len(blob) or f.read(len(blob)) != blob:
                raise ValueError("CPK round trip failed at " + path)
        if "aaaaa/aaaaa" not in files:
            f.seek(0)
            return dict(control_size=out.stat().st_size, control_fnv64=f"{fnv64(f.read()):016x}")
        prefix_size = base + index["eng/sound/awb/00_TEAM.awb"]["FileOffset"]
        suffix_start = base + index["eng/sound/config/Control/ng_list.xml"]["FileOffset"]
        f.seek(0)
        prefix = f.read(prefix_size)
        f.seek(suffix_start)
        suffix = f.read()
        return dict(size=f.tell(), prefix=prefix_size, suffix=suffix_start,
                    metadata_fnv64=f"{fnv64(prefix + suffix):016x}")


def build(data, mobile, migration, plan, registry, output):
    voice, control = data / "dt41_ara_all.cpk", data / "dt43_ara_all.cpk"
    if member(control, "tree_control.xml") != member(mobile, "tree_control.xml"):
        raise ValueError("unreviewed event tree")
    players, teams = identities(migration, plan, registry)
    ng = ET.fromstring(member(control, "ng_list.xml"))
    for row in ng.findall("Players/Player"):
        players.pop(int(row.attrib["Id"]), None)
    for row in ng.findall("Teams/Team"):
        teams.discard(int(row.attrib["Id"]))
    mobile_patch = mobile.with_name("dt530_mobile_eng_all.cpk")
    policy = players, teams, rc_labels(control)
    controls = {"eng/sound/config/Rc/rc_config.bin": adapt_control(control, mobile_patch),
                "eng/sound/config/Control/tree_control.xml": member(control, "tree_control.xml"),
                "eng/sound/config/Control/ng_list.xml": member(control, "ng_list.xml")}
    files, headers, counts = {}, set(), {}
    for bank in ("00_TEAM", "10_PLAYER", "20_MAIN"):
        selected = select(voice, bank, policy)
        if bank == "20_MAIN" and set(selected) != {main_label(name) for name in policy[2] if name.startswith("AR_")}:
            raise ValueError("RC tree contains unresolved dialogue")
        for dest in ([bank] if bank != "20_MAIN" else ["20_MAIN", "30_MAIN", "40_MAIN"]):
            items = sorted((name, value) for (group, name), value in selected.items() if group == dest)
            acb, awb = adapt(member(mobile, dest+".acb"), items)
            files[f"eng/sound/acb/{dest}.acb"] = acb
            files[f"eng/sound/awb/{dest}.awb"] = awb
            headers.update(fnv64(data[:96]) for _, (data, _, _) in items)
            counts[dest] = len(items)
            if dest in ("00_TEAM", "10_PLAYER"):
                counts[dest + "_ids"] = len({name.split("_R")[1].split("_")[0] for name, _ in items})
    index, base = mobile_index(mobile)
    for path in index:
        if path.startswith(("common/", "eng/sound/config/", "eng/version/")):
            files[path] = cpk_member(mobile, index, base, path)
    files.update(controls)
    # Reuse the Mobile archive's dummy entry for the decoder's sorted, bounded lookup.
    files["aaaaa/aaaaa"] = struct.pack(f"<8sII{len(headers)}Q", b"FNXARA01", len(headers), 0, *sorted(headers))
    if set(index) != set(files):
        raise ValueError("incompatible Mobile file list")
    output.parent.mkdir(parents=True, exist_ok=True)
    control_out = output.with_name("ArabicControl.cpk")
    temp = output.with_suffix(".cpk.tmp")
    control_temp = control_out.with_suffix(".cpk.tmp")
    if output.name != "Arabic.cpk" or output.resolve() in (p.resolve() for p in (mobile, control, voice)):
        raise ValueError("use a separate .cpk output")
    try:
        metadata = write_cpk(voice, files, temp)
        metadata.update(write_cpk(control, controls, control_temp))
        if rc_labels(temp) != rc_labels(control_temp) or rc_trees(control_temp) != rc_trees(control):
            raise ValueError("different controls for main and patch")
        control_temp.replace(control_out)
        temp.replace(output)
    finally:
        temp.unlink(missing_ok=True)
        control_temp.unlink(missing_ok=True)
    return dict(build=BUILD, banks=counts, headers=len(headers), **metadata)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("data", "mobile", "migration", "plan", "output"):
        parser.add_argument("--" + key, type=Path, required=True)
    parser.add_argument("--registry", type=Path, default=Path("data/pes21_player_registry.json"))
    print(json.dumps(build(**vars(parser.parse_args())), indent=2))
