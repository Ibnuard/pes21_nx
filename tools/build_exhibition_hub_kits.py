"""Pack local preview textures from the installed Mobile kit descriptors and atlases."""
import argparse
import io
from pathlib import Path
import re
import struct
import zlib

from PIL import Image

from build_barca_real_madrid_mobile_kit_canary import decode_wesys_payload, descriptor_texture_names
from build_fl26_cup_catalog import index_cpk, cpk_member


DESCRIPTOR = re.compile(r"common/etc/uniform/team/(\d+)/\1_DEF_([1-9])(?:st|nd|rd|th)_realUni\.bin$")
WIDTH, KIT_HEIGHT, BODY_HEIGHT = 256, 384, 512


def build(loose, output):
    descriptors = loose / "dt200_mobile_all.cpk"
    textures = loose / "dt120_mobile_all.cpk"
    desc, desc_base = index_cpk(descriptors)
    tex, tex_base = index_cpk(textures)
    entries, images, missing = {}, {}, []
    for member in desc:
        match = DESCRIPTOR.fullmatch(member)
        if not match:
            continue
        team, number = map(int, match.groups())
        raw, _ = decode_wesys_payload(cpk_member(descriptors, desc, desc_base, member), member)
        body = descriptor_texture_names(raw)[0]
        path = f"Models/character/Uniform16/D/{body}.png"
        if path not in tex:
            missing.append(path)
            continue
        if path not in images:
            with Image.open(io.BytesIO(cpk_member(textures, tex, tex_base, path))) as source:
                if source.size != (WIDTH, KIT_HEIGHT):
                    missing.append(path)
                    continue
                images[path] = zlib.compress(source.convert("RGBA").tobytes(), level=6)
        entries[(team << 14) | (number - 1)] = path

    if not entries:
        raise ValueError("No installed Uniform16 kits for the Exhibition preview")
    for skin in range(1, 7):
        path = f"Models/character/Uniform16/D/skin{skin}.png"
        with Image.open(io.BytesIO(cpk_member(textures, tex, tex_base, path))) as source:
            if source.size != (WIDTH, BODY_HEIGHT):
                raise ValueError(f"Unexpected native skin atlas {path}")
            lower = source.convert("RGBA").crop((0, KIT_HEIGHT, WIDTH, BODY_HEIGHT))
            images[path] = zlib.compress(lower.tobytes(), level=6)
            entries[skin] = path
    output.parent.mkdir(parents=True, exist_ok=True)
    start = 12 + len(entries)*12
    offsets = {}
    for name in images:
        offsets[name] = start
        start += len(images[name])
    temporary = output.with_suffix(".tmp")
    with temporary.open("wb") as stream:
        stream.write(struct.pack("<8sI", b"FNXKIT02", len(entries)))
        for key, path in sorted(entries.items()):
            stream.write(struct.pack("<3I", key, offsets[path], len(images[path])))
        for payload in images.values():
            stream.write(payload)
    temporary.replace(output)
    print(f"{len(entries)-6} installed kits across {len({key >> 14 for key in entries if key > 6})} teams")
    print(f"{len(missing)} descriptors without compatible art. {output.stat().st_size} bytes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("loose_cpk", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    build(args.loose_cpk, args.output)
