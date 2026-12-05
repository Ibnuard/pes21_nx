"""Build isolated stock stadium materials from the locally owned base PAK."""
import argparse
from collections import deque
from pathlib import Path, PurePosixPath
import re
import struct
import subprocess
import tempfile
import zlib

from build_low_pitch_phase_patch import name_entries


CONTENT = "PesMobile/Content"
NATIVE = "/Game/Assets/bg_lighting_AM1/"
STOCK = "/Game/Assets/bg_lighting_PES/"
PAK_NAME = "PesMobile-PesStadium-Android_ETC1_P.pak"
SUFFIXES = (".uasset", ".uexp", ".ubulk", ".uptnl")


def make_legacy_crc_table():
    table = []
    for index in range(256):
        crc = index << 24
        for _ in range(8):
            crc = ((crc << 1) & 0xffffffff) ^ (0x04c11db7 if crc & 0x80000000 else 0)
        table.append(crc)
    return table


LEGACY_CRC = make_legacy_crc_table()


def ue_name_hashes(name):
    # UE4.22 uses the legacy case-insensitive CRC for ASCII FNames and
    # the TCHAR CRC over four bytes per codepoint for the case-sensitive CRC.
    legacy = 0
    for char in name.upper().encode("ascii"):
        legacy = (legacy >> 8) ^ LEGACY_CRC[(legacy ^ char) & 0xff]
    return struct.pack("<HH", legacy & 0xffff, zlib.crc32(name.encode("utf-32le")) & 0xffff)


def replace_names(header, packages):
    out = bytearray(header)
    for name, start, end in name_entries(header):
        if name not in packages:
            continue
        replacement = STOCK + name.removeprefix(NATIVE)
        if len(name) != len(replacement) or header[end - 4:end] != ue_name_hashes(name):
            raise ValueError(f"Unsupported FName entry {name}")
        out[start + 4:end] = replacement.encode("ascii") + b"\0" + ue_name_hashes(replacement)
    return bytes(out)


def package_assets(native, stage, roots):
    pending = deque(roots)
    assets = {}
    while pending:
        package = pending.popleft()
        if package in assets:
            continue
        relative = PurePosixPath(CONTENT, package.removeprefix("/Game/"))
        header = native / relative.with_suffix(".uasset")
        data = header.read_bytes()
        names = {name for name, _, _ in name_entries(data)}
        if package not in names:
            raise ValueError(f"Cooked asset has no package identity {package}")
        for name in sorted(names - {package}):
            if name.startswith(NATIVE):
                member = native / CONTENT / name.removeprefix("/Game/")
                if member.with_suffix(".uasset").is_file():
                    pending.append(name)
        assets[package] = (relative, data)

    for package, (relative, header) in assets.items():
        alias = (stage / CONTENT / (STOCK + package.removeprefix(NATIVE)).removeprefix("/Game/"))
        alias.parent.mkdir(parents=True, exist_ok=True)
        alias.with_suffix(".uasset").write_bytes(replace_names(header, assets))
        for suffix in SUFFIXES[1:]:
            source = native / relative.with_suffix(suffix)
            if source.is_file():
                alias.with_suffix(suffix).write_bytes(source.read_bytes())
    return len(assets)


def build(base_pak, output_dir, repak):
    manifest = Path(__file__).resolve().parents[1] / "source/stadium_pes_materials.inc"
    roots = [f"{NATIVE}{group}/{name}" for group, name in
             re.findall(r"PES_STOCK_MATERIAL\((\w+),\s*(\w+)\)", manifest.read_text())]
    if not roots:
        raise ValueError("No stock stadium materials")
    output_dir.mkdir(parents=True, exist_ok=True)
    output = output_dir / PAK_NAME
    if output.exists():
        raise FileExistsError(output)
    with tempfile.TemporaryDirectory(prefix="pes-stadium-", dir=output_dir) as work:
        staging = Path(work)
        native, stage, check = (staging / name for name in ("native", "stage", "check"))
        prefix = CONTENT + "/Assets/bg_lighting_AM1/"
        subprocess.run([repak, "unpack", str(base_pak), "-q", "-o", str(native),
                        "-i", prefix + "Materials", "-i", prefix + "Textures",
                        "-i", prefix + "Billboard"], check=True)
        count = package_assets(native, stage, roots)
        candidate = staging / PAK_NAME
        subprocess.run([repak, "pack", "--version", "V8A", "--compression", "Zlib",
                        str(stage), str(candidate)], check=True)
        subprocess.run([repak, "unpack", str(candidate), "-q", "-o", str(check)], check=True)
        staged = {p.relative_to(stage): p.read_bytes() for p in stage.rglob("*") if p.is_file()}
        unpacked = {p.relative_to(check): p.read_bytes() for p in check.rglob("*") if p.is_file()}
        if staged != unpacked:
            raise ValueError("Stock stadium PAK did not round-trip")
        candidate.replace(output)
    print(f"{count} stock packages verified in {output}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("base_pak", type=Path)
    parser.add_argument("output_dir", type=Path)
    parser.add_argument("--repak", default="repak")
    args = parser.parse_args()
    build(args.base_pak, args.output_dir, args.repak)
