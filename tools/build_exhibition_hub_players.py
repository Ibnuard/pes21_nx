"""Build an Exhibition mesh bank from local PES bodies, owned faces, and motions."""
import argparse
from collections import defaultdict
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile
import zlib

import numpy as np
from PIL import Image

from build_story_player_preview import (
    NATIVE_ELF_SHA256, SKELETON_SHA256, Sampler, accessor, cpk_member,
    digest, file_digest, index_cpk, render_rotations, rotate, skin_transforms, unpack_wesys,
)
from build_barca_real_madrid_mobile_kit_canary import decode_wesys_payload


CONTENT = "PesMobile/Content"
FACE = "Assets/character/RealFace"
PART = re.compile(r"(\d+)_(face|face_tablet|hair|hair_parts_color_tablet)\.uasset$")
SUFFIXES = (".uasset", ".uexp", ".ubulk")
CLIPS = ("match_home10.gani", "match_away08.gani")
PC_RIG = "common/demo/anime/FoxAnim/FixDemo/CharacterAssets/"
MAX_JOINTS = 32


def tables(loose, clubs):
    cpk = loose / "dt200_mobile_all.cpk"
    index, base = index_cpk(cpk)
    def read(member):
        return decode_wesys_payload(cpk_member(cpk, index, base, member), member)[0]

    assigns = read("common/etc/pesdb/PlayerAssignment.bin")
    teams = defaultdict(set)
    for _, player, team, _ in struct.iter_unpack("<4I", assigns):
        if player and (not clubs or team in clubs):
            teams[team].add(player)
    appearance = read("common/etc/appearance/PlayerAppearance.bin")
    if len(appearance) % 60:
        raise ValueError("Unexpected PlayerAppearance row size")
    skin = {struct.unpack_from("<I", appearance, o)[0]: appearance[o+37] & 7
            for o in range(0, len(appearance), 60)}
    return teams, skin


def export_faces(players, args, work):
    native, exported = work / "native", work / "exports"
    destination = native / CONTENT / FACE
    destination.mkdir(parents=True)
    sources, files = {}, {}
    for pak in args.pak:
        names = set(subprocess.check_output([args.repak, "list", str(pak)], text=True).splitlines())
        files[pak] = names
        for member in names:
            parent, name = member.rsplit("/", 1) if "/" in member else ("", member)
            match = PART.fullmatch(name) if parent == f"{CONTENT}/{FACE}" else None
            if match and int(match[1]) in players:
                sources[name.removesuffix(".uasset")] = pak

    for directory in args.override:
        for asset in directory.glob("*.uasset"):
            match = PART.fullmatch(asset.name)
            if not match or int(match[1]) not in players:
                continue
            sources[asset.stem] = directory

    jobs = defaultdict(list)
    for stem, source in sources.items():
        if source.is_dir():
            for suffix in SUFFIXES:
                member = source / (stem + suffix)
                if member.is_file():
                    shutil.copyfile(member, destination / member.name)
        else:
            jobs[source].extend(member for suffix in SUFFIXES
                                if (member := f"{CONTENT}/{FACE}/{stem}{suffix}") in files[source])

    with (args.output / "export.log").open("w", encoding="utf8") as log:
        for pak, members in jobs.items():
            for i in range(0, len(members), 90):
                filters = [arg for member in members[i:i+90] for arg in ("-i", member)]
                subprocess.run([args.repak, "unpack", "-q", "-f", "-o", str(native), *filters, str(pak)],
                               stdout=log, stderr=subprocess.STDOUT, check=True)
        packages = [f"{FACE}/{stem}" for stem in sorted(sources)]
        for i in range(0, len(packages), 42):
            group = packages[i:i+42]
            subprocess.run([str(args.umodel), "-export", "-gltf", "-png", "-game=ue4.22",
                            f"-path={native/CONTENT}", f"-out={exported}",
                            *(f"-pkg={item}" for item in group[1:]), group[0]],
                           stdout=log, stderr=subprocess.STDOUT, check=True)
    return exported / FACE


def world_pose(bones, conversions, sample):
    rotations, positions = sample
    origin = np.array((positions[0][0], 0., positions[0][2]))
    axes = ((1, 0, 0), (0, 0, 1), (0, -1, 0))
    pose = {}
    for bone, rotation, position, conversion in zip(bones, rotations, positions, conversions):
        matrix = np.eye(4)
        matrix[:3, :3] = np.array([rotate(rotation, rotate(conversion, axis)) for axis in axes]).T
        matrix[:3, 3] = position[:3] - origin
        pose[bone["name"]] = matrix
    return pose


def face_forward(pose):
    hips = pose["sk_thigh_l"][:3, 3] - pose["sk_thigh_r"][:3, 3]
    angle = np.arctan2(hips[2], hips[0])
    c, s = np.cos(angle), np.sin(angle)
    yaw = np.array(((c, 0., s, 0.), (0., 1., 0., 0.), (-s, 0., c, 0.), (0., 0., 0., 1.)))
    return {name: yaw @ matrix for name, matrix in pose.items()}


def animation_source(args):
    from native_animation_bake import NativeAnimationVM

    if file_digest(args.mobile_elf) != NATIVE_ELF_SHA256:
        raise ValueError("Unsupported PES Mobile animation decoder")
    index, base = index_cpk(args.demo_cpk)
    skeleton = {name: unpack_wesys(cpk_member(args.demo_cpk, index, base, PC_RIG + name))
                for name in SKELETON_SHA256}
    if any(digest(body) != SKELETON_SHA256[name] for name, body in skeleton.items()):
        raise ValueError("Unsupported PES21 body skeleton")
    sampler = Sampler(NativeAnimationVM(args.mobile_elf), skeleton["body_anim_skel.ask"], skeleton["body_skel.frig"])
    conversions = render_rotations(skeleton["body_render_skel.ask"], sampler.bones)
    def sample(clip, frames):
        path = "common/demo/anime/FoxAnim/Interface/" + clip
        data = unpack_wesys(cpk_member(args.demo_cpk, index, base, path))
        return [face_forward(world_pose(sampler.bones, conversions, frame))
                for frame in sampler.sample(data, frame_indices=frames)]

    return sample


def poses(args):
    sample = animation_source(args)
    for clip in CLIPS:
        yield sample(clip, (0,))[0]


def pixels(path):
    if path is None:
        return 0, 0, b""
    with Image.open(path) as image:
        image = image.convert("RGBA")
        image.thumbnail((512, 512), Image.Resampling.LANCZOS)
        return image.width, image.height, image.tobytes()


def compact_boot_geometry(geometry):
    # Shorten the toe past the sock mesh, then seat the tongue against the cuff.
    toe_start = .115
    toe = geometry[:, 2] > toe_start
    forefoot = geometry[toe]
    x, z, nx, nz = forefoot[:, (0, 2, 3, 5)].T
    centre = np.copysign(.205, x)
    offset = x - centre
    depth = z - toe_start
    width = 1. - .18 * np.minimum(depth / .10, 1.)
    width_dz = np.where(depth < .10, -.18 / .10, 0.)
    depth_scale = .44
    forefoot[:, 0] = centre + width * offset
    forefoot[:, 2] = toe_start + depth_scale * depth
    forefoot[:, 3] = nx / width
    forefoot[:, 5] = (nz - forefoot[:, 3] * offset * width_dz) / depth_scale
    normals = forefoot[:, 3:6]
    normals /= np.maximum(np.linalg.norm(normals, axis=1, keepdims=True), 1e-8)
    geometry[toe] = forefoot

    # Bring the heel counter underneath the ankle. Keep the middle of the sole
    # fixed, with a smooth change in width towards the rear of each shoe.
    heel_start = .031
    heel = geometry[:, 2] < heel_start
    rear = geometry[heel]
    x, z, nx, nz = rear[:, (0, 2, 3, 5)].T
    offset = x - np.copysign(.204, x)
    distance = heel_start - z
    width = 1. - .14 * np.minimum(distance / .055, 1.)
    width_dz = np.where(distance < .055, .14 / .055, 0.)
    rear[:, 0] = x + (width - 1.) * offset
    rear[:, 2] = heel_start - .62 * distance
    rear[:, 3] = nx / width
    rear[:, 5] = (nz - rear[:, 3] * offset * width_dz) / .62
    normals = rear[:, 3:6]
    normals /= np.maximum(np.linalg.norm(normals, axis=1, keepdims=True), 1e-8)
    geometry[heel] = rear

    cuff_height, cuff_depth = geometry[:, 1].copy(), geometry[:, 2].copy()
    tongue = np.clip((cuff_height - .094) / .030, 0., 1.)
    tongue *= np.clip((cuff_depth - .060) / .035, 0., 1.)
    tongue *= np.clip((.115 - cuff_depth) / .013, 0., 1.)
    geometry[:, 1] -= .007 * tongue
    geometry[:, 2] -= .032 * tongue


def fit_sock_ankle(geometry):
    # Tuck the lower sock into the upper while leaving the shin and its UVs alone.
    ankle = geometry[:, 1] < .155
    section = geometry[ankle]
    x, y, z, nx, ny, nz = section[:, :6].T
    lateral = np.copysign(.204, x)
    dx, dz = x - lateral, z - .029
    tuck = np.clip((.155 - y) / .062, 0., 1.)
    width, depth = 1. - .18 * tuck, 1. - .38 * tuck
    taper = np.where(y > .093, 1. / .062, 0.)
    x[:] = lateral + width * dx
    z[:] = .029 + depth * dz
    nx[:] /= width
    nz[:] /= depth
    ny[:] -= (nx * dx * .18 + nz * dz * .38) * taper
    normals = section[:, 3:6]
    normals /= np.maximum(np.linalg.norm(normals, axis=1, keepdims=True), 1e-8)
    geometry[ankle] = section


def matte_boot_atlas(rgba):
    pixels = np.frombuffer(rgba, dtype=np.uint8).reshape(-1, 4).copy()
    light = pixels[:, :3].astype(np.float32).mean(axis=1) / 255
    shade = np.rint(19 + 34 * light ** 1.18).astype(np.uint8)
    pixels[:, :3] = shade[:, None] + np.array((0, 1, 3), dtype=np.uint8)
    return pixels.tobytes()


def part(path, texture, motion, *, boots=False):
    model = json.loads(path.read_text(encoding="utf8"))
    data = path.with_name(model["buffers"][0]["uri"]).read_bytes()
    vertices = []
    used = set()
    for mesh in model["meshes"]:
        for primitive in mesh["primitives"]:
            attrs = primitive["attributes"]
            indices = accessor(model, data, primitive["indices"]).ravel()
            def attribute(name):
                return accessor(model, data, attrs[name])[indices]

            xyz, norm, uv = attribute("POSITION"), attribute("NORMAL"), attribute("TEXCOORD_0")
            bone, weight = attribute("JOINTS_0"), attribute("WEIGHTS_0")
            weight = weight.astype(np.float32)
            weight /= np.maximum(weight.sum(axis=1, keepdims=True), 1e-8)
            used.update(bone[weight > 0].tolist())
            vertices.append((xyz, norm, uv, bone, weight))
    joints = sorted(used)
    if not 0 < len(joints) <= MAX_JOINTS:
        raise ValueError(f"{path.name} uses {len(joints)} weighted joints")
    remap = np.zeros(len(model["skins"][0]["joints"]), np.uint8)
    remap[joints] = np.arange(len(joints), dtype=np.uint8)
    rows = []
    dtype = np.dtype([("geometry", "<f4", 8), ("joint", "u1", 4), ("weight", "u1", 4)])
    for xyz, norm, uv, bone, weight in vertices:
        rows_part = np.empty(len(xyz), dtype=dtype)
        rows_part["geometry"] = np.column_stack((xyz, norm, uv))
        rows_part["joint"] = remap[bone]
        rows_part["weight"] = np.rint(weight*255).astype(np.uint8)
        if not np.all(np.isfinite(rows_part["geometry"])):
            raise ValueError(f"Nonfinite geometry for {path.name}")
        rows.append(rows_part)
    packed = np.concatenate(rows)
    if boots:
        compact_boot_geometry(packed["geometry"])
    elif texture is None:
        fit_sock_ankle(packed["geometry"])
    if not 0 < len(packed) <= 48000 or len(packed) % 3:
        raise ValueError(f"Unsupported mesh budget for {path.name}")
    track = np.stack([skin_transforms(model, data, pose)[joints, :3, :] for pose in motion])
    width, height, rgba = pixels(texture)
    if boots:
        rgba = matte_boot_atlas(rgba)
    return (struct.pack("<4I", len(packed), len(joints), width, height) + packed.tobytes() +
            track.astype("<f4").tobytes() + rgba)


def build(args):
    args.output.mkdir(parents=True, exist_ok=True)
    teams, skin = tables(args.loose, set(args.clubs or ()))
    players = set().union(*teams.values()) | set(args.player)
    bank, rejected = {}, {}
    shared_hair = args.stock / "BaseAssets/common_hair_parts_color_tablet.png"
    motion = list(poses(args))
    body = part(args.stock / "Body/001a01p.gltf", None, motion)
    boots = part(args.stock / "Spike/k0051.gltf", args.stock / "Spike/ek0051_c_L.png", motion, boots=True)
    bank[0] = struct.pack("<2I", 0, 2) + body + boots
    with tempfile.TemporaryDirectory(prefix="hub-models-", dir=args.output) as scratch:
        exports = export_faces(players, args, Path(scratch))
        for ident in sorted(players):
            head, color = exports / f"{ident}_face.gltf", exports / f"{ident}_face_tablet.png"
            if not head.exists() or not color.exists():
                continue
            try:
                parts = [part(head, color, motion)]
                hair_mesh = exports / f"{ident}_hair.gltf"
                color = exports / f"{ident}_hair_parts_color_tablet.png"
                if hair_mesh.exists():
                    parts.append(part(hair_mesh, color if color.exists() else shared_hair, motion))
                bank[ident] = struct.pack("<2I", min(6, max(1, skin.get(ident, 1))), len(parts)) + b"".join(parts)
            except (ValueError, OSError, KeyError) as error:
                rejected[ident] = str(error)

    blobs = {ident: zlib.compress(raw, 5) for ident, raw in bank.items()}
    if len(blobs) < 2 or len(blobs) > 4096:
        raise ValueError("Exhibition player bank has no valid faces or exceeds directory capacity")
    output = args.output / "models.bin"
    temporary = output.with_suffix(".tmp")
    offset = 16 + len(blobs)*16
    with temporary.open("wb") as stream:
        stream.write(struct.pack("<8s2I", b"FNXMD169", len(blobs), len(CLIPS)))
        for ident in sorted(blobs):
            blob = blobs[ident]
            stream.write(struct.pack("<4I", ident, offset, len(blob), len(bank[ident])))
            offset += len(blob)
        for ident in sorted(blobs):
            stream.write(blobs[ident])
    temporary.replace(output)
    report = {"supported_players": sorted(bank.keys()-{0}), "rejected": rejected,
              "team_coverage": {team: len(ids & bank.keys()) for team, ids in sorted(teams.items())},
              "clips": CLIPS, "bytes": output.stat().st_size}
    (args.output / "model-report.json").write_text(json.dumps(report, indent=2)+"\n", encoding="utf8")
    print(f"{len(blobs)-1} exact face models, {output.stat().st_size} bytes")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("loose", "stock", "output", "umodel", "mobile-elf"):
        p.add_argument("--"+name, type=Path, required=True)
    p.add_argument("--demo-cpk", type=Path, required=True, help="Local FL27 PC Data/dt12_g4.cpk")
    p.add_argument("--clubs", type=int, nargs="+")
    p.add_argument("--player", type=int, action="append", default=[])
    p.add_argument("--pak", type=Path, required=True, action="append")
    p.add_argument("--override", type=Path, action="append", default=[])
    p.add_argument("--repak", default="repak")
    build(p.parse_args())
