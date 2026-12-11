"""Build a local black Story hair atlas from the owned Mobile base PAK."""
import argparse
from pathlib import Path
import subprocess
import tempfile

from build_low_pitch_phase_patch import name_entries
from build_pes_stadium_stock import ue_name_hashes
from cooked_texture import Texture


CONTENT = "PesMobile/Content/"
ATLAS = "common_hair_parts_color_tablet"
SOURCE = f"Assets/character/BaseAssets/{ATLAS}"
TARGET = f"Assets/character/StoryAsset/{ATLAS}"
PAK_NAME = "PesMobile-StoryHair-Android_ETC1_P.pak"
BLACK = bytes(round(channel * .16) for channel in range(256))


def black_atlas(texture):
    if texture.format != "PF_B8G8R8A8" or (texture.width, texture.height) != (128, 128):
        raise ValueError("Unexpected stock hair atlas format")
    for index in range(len(texture.mips)):
        old = texture.payload(index)
        new = bytearray(old.translate(BLACK))
        new[3::4] = old[3::4]
        yield new


def alias_header(header):
    source, target = f"/Game/{SOURCE}", f"/Game/{TARGET}"
    for name, start, end in name_entries(header):
        if name == source and header[end - 4:end] == ue_name_hashes(name):
            alias = target.encode("ascii") + b"\0" + ue_name_hashes(target)
            if len(alias) == end - start - 4:
                return header[:start + 4] + alias + header[end:]
    raise ValueError("Stock hair atlas package identity could not be verified")


def build(base_pak, output_dir, repak):
    output_dir.mkdir(parents=True, exist_ok=True)
    output = output_dir / PAK_NAME
    if output.exists():
        raise FileExistsError(output)
    with tempfile.TemporaryDirectory(prefix="story-hair-", dir=output_dir) as work:
        work = Path(work)
        native, stage = work / "native", work / "stage"
        source, target = native / (CONTENT + SOURCE), stage / (CONTENT + TARGET)
        source.parent.mkdir(parents=True)
        for suffix in (".uasset", ".uexp", ".ubulk"):
            source.with_suffix(suffix).write_bytes(subprocess.check_output(
                [repak, "get", str(base_pak), CONTENT + SOURCE + suffix]))
        target.parent.mkdir(parents=True)
        texture = Texture(source.with_suffix(".uexp"))
        black_atlas_mips = list(black_atlas(texture))
        files = texture.replace(black_atlas_mips)
        files["uasset"] = alias_header(source.with_suffix(".uasset").read_bytes())
        for suffix, data in files.items():
            target.with_suffix("." + suffix).write_bytes(data)
        check = Texture(target.with_suffix(".uexp"))
        if [check.payload(i) for i in range(len(check.mips))] != black_atlas_mips:
            raise ValueError("Black texture did not round-trip")
        candidate = work / PAK_NAME
        subprocess.run([repak, "pack", "--version", "V8A", "--compression", "Zlib",
                        str(stage), str(candidate)], check=True)
        members = subprocess.check_output([repak, "list", str(candidate)], text=True).splitlines()
        expected = {f"{CONTENT}{TARGET}.{suffix}": data for suffix, data in files.items()}
        if set(members) != expected.keys() or any(
            subprocess.check_output([repak, "get", str(candidate), member]) != data
            for member, data in expected.items()
        ):
            raise ValueError("Black Story hair PAK did not round-trip")
        candidate.replace(output)
    return output


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("base_pak", type=Path)
    parser.add_argument("output_dir", type=Path)
    parser.add_argument("--repak", default="repak")
    args = parser.parse_args()
    print(build(args.base_pak, args.output_dir, args.repak))
