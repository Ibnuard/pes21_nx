"""Synchronize the Exhibition model bank with verified appearance changes."""
import hashlib
import re
import struct
import zlib

HEADER = struct.Struct("<8sII")
ENTRY = struct.Struct("<4I")


def sync_bank(bank, changes):
    """changes maps verified native IDs to (expected old palette, new palette)."""
    magic, count, frames = HEADER.unpack_from(bank)
    start = HEADER.size + count * ENTRY.size
    if magic != b"FNXMD169" or frames != 2 or not count or start > len(bank):
        raise ValueError("Unsupported Exhibition bank")
    result = bytearray(bank[:start])
    end = start
    applied = set()
    previous = -1
    for index in range(count):
        pos = HEADER.size + index * ENTRY.size
        player, offset, length, size = ENTRY.unpack_from(bank, pos)
        if (player <= previous or (index == 0 and player != 0) or offset != end
                or not length or length > len(bank) - offset):
            raise ValueError("Invalid model directory")
        previous = player
        end += length
        block = bank[offset:end]
        if player and player in changes:
            old, new = changes[player]
            if not 1 <= new <= 6 or not 1 <= old <= 6 or not 8 <= size <= 16 * 1024**2:
                raise ValueError("Invalid face record")
            decoder = zlib.decompressobj()
            raw = decoder.decompress(block, size + 1)
            if (len(raw) != size or not decoder.eof or decoder.unused_data
                    or struct.unpack_from("<I", raw)[0] != old):
                raise ValueError(f"Unexpected source face for {player}")
            if old != new:
                block = zlib.compress(struct.pack("<I", new) + raw[4:], 5)
                applied.add(player)
        ENTRY.pack_into(result, pos, player, len(result), len(block), size)
        result.extend(block)
    if end != len(bank):
        raise ValueError("Trailing model data")
    return bytes(result), applied


def paired_assets(source, output, report, manifest, expected_sha256):
    """Bind one audited source bank to a verified stage_skin_profile_update report."""
    from pack_runtime_assets import read_archive, pack_entries
    from realface_skin_scope import effective_body_skin

    if output.exists() or source.resolve() == output.resolve():
        raise ValueError("Use a new output file for the paired asset archive")
    metadata, files = read_archive(source)
    if metadata["sha256"] != expected_sha256:
        raise ValueError("Unexpected source asset bank. Recheck player ownership")
    if not report.get("physique_and_identity_unchanged") or not report.get("players"):
        raise ValueError("Unverified appearance stage")
    changes = {}
    seen = set()
    for row in report["players"]:
        player = row["native_player_id"]
        if not player or player in changes or not row["fingerprint"] or not row["base_id"] or row["base_id"] in seen:
            raise ValueError("Invalid or duplicate player identity")
        seen.add(row["base_id"])
        changes[player] = (effective_body_skin(row["skin_before"]), row["skin_after"])
    key = "exhibitionpreview/models.bin"
    files[key], applied = sync_bank(files[key], changes)
    cfg = "runtime/trophy.cfg"
    raw = manifest.read_bytes()
    expected = report["cpk_sha256"].encode()
    if (not raw.startswith(("PESNX_LOOSE_CPK_V2 " + report["source_build"] + " ").encode()) or
            not re.fullmatch(rb"[0-9a-f]{64}", expected) or
            not re.search(rb"(?m)^dt200_mobile_all\.cpk [0-9]+ " + expected + rb"\r?$", raw)):
        raise ValueError("Manifest and staged appearance data disagree")
    if cfg in files:
        trophy = files[cfg]
        pin = re.search(rb"(?m)^cpk_sha256=([0-9a-f]{64})\r?$", trophy)
        if not pin or not re.search(rb"(?m)^dt220_mobile_all\.cpk [0-9]+ " + pin[1] + rb"\r?$", raw):
            raise ValueError("Trophy data is not paired with this manifest")
        digest = hashlib.sha256(raw).hexdigest().encode()
        files[cfg], n = re.subn(rb"(?m)^manifest_sha256=[0-9a-f]{64}(?=\r?$)",
                                b"manifest_sha256=" + digest, trophy)
        if n != 1:
            raise ValueError("Missing or ambiguous trophy manifest pin")
    packed = pack_entries(files, output)
    return {"updated_models": sorted(applied), "sha256": packed["sha256"],
            "source_sha256": expected_sha256, "members": len(files)}
