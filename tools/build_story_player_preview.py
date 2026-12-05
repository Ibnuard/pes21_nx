#!/usr/bin/env python3
"""Prepare the Story editor's preview from stock, locally exported PES meshes."""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import struct

import numpy as np
from PIL import Image

from build_fl26_cup_catalog import cpk_member, index_cpk
from convert_ef_referee import Sampler, render_rotations, rotate, unpack_wesys
from convert_pes21_referee import NATIVE_ELF_SHA256, SKELETON_SHA256, digest, file_digest


TEXTURE_SIZE = 192
APPEARANCE_LIMIT = 256
VERTEX = struct.Struct("<6fI")
REAL_FACES = ("113596", "40937", "133157")
PES_IDLE = "common/demo/anime/FoxAnim/FixDemo/Animations/dml_ent_aisle_cmn_idle03.gani"
PES_IDLE_FRAME = 15
PES_BODY = "common/anime/FoxAnim/Body/CharacterAssets/"
BASE_HAIR = (
    "EditHair/st_sg_dw_00_NM_hair",
    "EditHair/st_sg_up_19_NM_hair",
    "EditHair/md_nr_bk_19_NM_hair",
)


def accessor(document: dict, payload: bytes, index: int) -> np.ndarray:
    entry = document["accessors"][index]
    view = document["bufferViews"][entry["bufferView"]]
    types = {5121: "u1", 5123: "<u2", 5125: "<u4", 5126: "<f4"}
    sizes = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}
    dtype = np.dtype(types[entry["componentType"]])
    elements = sizes[entry["type"]]
    stride = view.get("byteStride", dtype.itemsize * elements)
    offset = view.get("byteOffset", 0) + entry.get("byteOffset", 0)
    values = np.ndarray((entry["count"], elements), dtype, payload, offset, (stride, dtype.itemsize))
    if entry.get("normalized"):
        return values.astype(np.float32) / np.iinfo(dtype).max
    return values


def read_idle_pose(demo_cpk: Path, body_cpk: Path, mobile_elf: Path) -> dict[str, np.ndarray]:
    from native_animation_bake import NativeAnimationVM

    if file_digest(mobile_elf) != NATIVE_ELF_SHA256:
        raise ValueError("unsupported PES Mobile animation decoder")
    index, base = index_cpk(body_cpk)
    skeleton = {name: unpack_wesys(cpk_member(body_cpk, index, base, PES_BODY + name))
                for name in SKELETON_SHA256}
    if any(digest(data) != SKELETON_SHA256[name] for name, data in skeleton.items()):
        raise ValueError("unsupported PES21 body skeleton")
    index, base = index_cpk(demo_cpk)
    motion = unpack_wesys(cpk_member(demo_cpk, index, base, PES_IDLE))
    sampler = Sampler(NativeAnimationVM(mobile_elf), skeleton["body_anim_skel.ask"], skeleton["body_skel.frig"])
    rotations, positions = sampler.sample(motion)[PES_IDLE_FRAME]
    conversions = render_rotations(skeleton["body_render_skel.ask"], sampler.bones)
    # The exported UE joints use the render ASK axes with local Y and Z exchanged
    # and the new local Z reversed. The position axes are already shared.
    axes = np.array(((1, 0, 0), (0, 0, -1), (0, 1, 0)))
    origin = np.array((positions[0][0], 0., positions[0][2]))
    pose = {}
    for bone, rotation, position, conversion in zip(sampler.bones, rotations, positions, conversions):
        matrix = np.eye(4)
        frame = np.array([rotate(rotation, rotate(conversion, axis)) for axis in axes.T]).T
        matrix[:3, :3] = frame
        matrix[:3, 3] = position[:3] - origin
        pose[bone["name"]] = matrix
    return pose


def skin_transforms(document: dict, payload: bytes, pose: dict[str, np.ndarray]) -> np.ndarray:
    nodes = document["nodes"]
    skin = document["skins"][0]
    joints = skin["joints"]
    inverse = accessor(document, payload, skin["inverseBindMatrices"]).reshape(-1, 4, 4).transpose(0, 2, 1)
    parents = {child: parent for parent, node in enumerate(nodes) for child in node.get("children", [])}
    posed = {}
    for i, joint in enumerate(joints):
        name = nodes[joint]["name"]
        if name == "sk_root_hip":
            matrix = np.eye(4)
            matrix[:3, 3] = pose[name][:3, 3] - np.linalg.inv(inverse[i])[:3, 3]
            posed[joint] = matrix
        elif name in pose:
            posed[joint] = pose[name] @ inverse[i]
    transforms = []
    for joint in joints:
        while joint not in posed and joint in parents:
            joint = parents[joint]
        transforms.append(posed.get(joint, np.eye(4)))
    if len(posed) < 3:
        raise ValueError("mesh does not use the stock PES21 skeleton")
    return np.array(transforms)


def standing_pose(document: dict, payload: bytes, attributes: dict, transforms: np.ndarray,
                  positions: np.ndarray, normals: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    joint_ids = accessor(document, payload, attributes["JOINTS_0"])
    weights = accessor(document, payload, attributes["WEIGHTS_0"])
    weights = weights / weights.sum(axis=1, keepdims=True)
    blend = np.einsum("nk,nkij->nij", weights, transforms[joint_ids])
    points = np.einsum("nij,nj->ni", blend[:, :3, :3], positions) + blend[:, :3, 3]
    return points, np.einsum("nij,nj->ni", blend[:, :3, :3], normals)


def bake_mesh(path: Path, kind: str, pose: dict[str, np.ndarray]) -> tuple[bytes, int]:
    document = json.loads(path.read_text(encoding="utf-8"))
    binary = path.with_name(document["buffers"][0]["uri"]).read_bytes()
    transforms = skin_transforms(document, binary, pose)
    destination = bytearray()
    for mesh in document["meshes"]:
        for primitive in mesh["primitives"]:
            if primitive.get("mode", 4) != 4:
                raise ValueError(f"{path}: expected triangles")
            attr = primitive["attributes"]
            points = accessor(document, binary, attr["POSITION"]).astype(np.float32)
            normals = accessor(document, binary, attr["NORMAL"]).astype(np.float32)
            if kind == "hair":
                # Clear the slightly larger scalp bounds in the stock real faces.
                origin = np.array((0., 1.58, .07))
                points = origin + (points - origin) * (1.10, 1.12, 1.10)
            points, normals = standing_pose(document, binary, attr, transforms, points, normals)
            if not np.all(np.isfinite(points)) or not np.all(np.abs(points) <= (2., 2.5, 2.)):
                raise ValueError(f"{path}: pose outside preview bounds")
            uv = np.clip(accessor(document, binary, attr["TEXCOORD_0"]), 0.0, 1.0)
            indices = accessor(document, binary, primitive["indices"]).ravel()
            length = np.maximum(np.linalg.norm(normals, axis=1), 1e-6)
            light = np.clip((normals @ np.array((-.37, .53, .76))) / length, 0, 1)
            light = .61 + .39 * light
            for start in range(0, len(indices), 3):
                corners = indices[start:start + 3]
                u_center, v_center = uv[corners].mean(axis=0)
                tint = 1 if kind == "generic" or (kind == "body" and u_center < .51 and v_center > .72) else 0
                if kind == "hair":
                    tint = 4
                for i in corners:
                    x, y, z = points[i]
                    u, v = uv[i]
                    destination.extend(VERTEX.pack(x, y, z, u, v, light[i], tint))
    count = len(destination) // VERTEX.size
    if not count or count > 48000 or count % 3:
        raise ValueError(f"{path}: unsupported vertex count {count}")
    return destination, count


def skin_color(pixels: bytes) -> np.ndarray:
    color = np.frombuffer(pixels, dtype=np.uint8).reshape(-1, 4).astype(np.float32)
    r, g, b, a = color.T
    skin = color[(a > 240) & (r > 45) & (r - g > 7) & (g - b > 5) & (r - b < 100), :3]
    return np.median(skin, axis=0) if len(skin) else np.array((155., 112., 88.))


def prepare(exports: Path, destination: Path, pose: dict[str, np.ndarray]) -> dict:
    root = exports / "Assets/character"
    default_faces = ["BaseAssets/mon999999_face", *(f"RealFace/{player}_face" for player in REAL_FACES)]
    face_set = sorted(path.relative_to(root).with_suffix("").as_posix()
                      for path in (root / "RealFace").glob("*_face.gltf"))
    hair_set = sorted((path.relative_to(root).with_suffix("").as_posix()
                      for path in (root / "EditHair").glob("*_hair.gltf") if "_acc_" not in path.stem),
                      key=lambda name: (name.endswith(("_NW_hair", "_WD_hair")), name))
    textures = {}
    rejected = []
    parts = []
    default_tones = ((1.04, .96, .90), (.98, .91, .86), (1.09, 1.04, .98), (.93, .83, .75))

    def load_texture(name: str) -> bytes:
        if name not in textures:
            with Image.open(root / name) as texture:
                textures[name] = texture.convert("RGBA").resize((TEXTURE_SIZE, TEXTURE_SIZE),
                                                                  Image.Resampling.LANCZOS).tobytes()
        return textures[name]

    def append(mesh: str, texture: str, kind: str, tone=(1., 1., 1.)) -> None:
        vertices, count = bake_mesh(root / (mesh + ".gltf"), kind, pose)
        load_texture(texture)
        packed = sum(round(value * 128) << (8 * axis) for axis, value in enumerate(tone))
        parts.append((mesh, texture, vertices, count, packed))

    append("Body/001a01p", "BaseAssets/test_body_base.png", "body")
    append("Spike/k0051", "Spike/ek0051_c_L.png", "boots")
    reference = "BaseAssets/common_face_tablet.png"
    reference_skin = skin_color(load_texture(reference))
    for i, mesh in enumerate(default_faces):
        append(mesh, reference if i == 0 else mesh + "_tablet.png", "generic" if i == 0 else "face",
               default_tones[i])
    for mesh in face_set:
        if len(parts) == 2 + APPEARANCE_LIMIT:
            break
        if mesh in default_faces:
            continue
        texture = mesh + "_tablet.png"
        try:
            tone = np.clip(skin_color(load_texture(texture)) / reference_skin, .45, 1.30)
            append(mesh, texture, "face", tone)
        except (ValueError, OSError, KeyError) as error:
            rejected.append((mesh, str(error)))
    faces = len(parts) - 2

    hair_texture = "BaseAssets/common_hair_parts_color_tablet.png"
    for mesh in BASE_HAIR:
        append(mesh, hair_texture, "hair")
    for mesh in hair_set:
        if len(parts) == 1 + faces + APPEARANCE_LIMIT:
            break
        if mesh in BASE_HAIR:
            continue
        try:
            append(mesh, hair_texture, "hair")
        except (ValueError, OSError, KeyError) as error:
            rejected.append((mesh, str(error)))
    hairstyles = len(parts) - 1 - faces

    header = struct.pack("<8sII", b"FNXSP151", faces, hairstyles)
    offset = len(header) + 16 * len(parts)
    texture_offsets = {}
    for name in dict.fromkeys(part[1] for part in parts):
        texture_offsets[name] = offset
        offset += len(textures[name])
    index = bytearray()
    for _, texture, mesh, count, tone in parts:
        index += struct.pack("<4I", offset, texture_offsets[texture], count, tone)
        offset += len(mesh)
    destination.parent.mkdir(parents=True, exist_ok=True)
    temporary = destination.with_suffix(".tmp")
    with temporary.open("wb") as output:
        output.write(header)
        output.write(index)
        for texture in texture_offsets:
            output.write(textures[texture])
        for _, _, mesh, _, _ in parts:
            output.write(mesh)
    temporary.replace(destination)
    # The native renderer receives the exact asset keys in the same order
    # as the preview. Derive from accepted parts, including rejected exports.
    face_keys = [0 if mesh.startswith("BaseAssets/") else int(Path(mesh).stem.removesuffix("_face"))
                 for mesh, *_ in parts[2:2 + faces]]
    # Display index zero is bald and has no mesh record in player.mesh.
    hair_keys = [b""] + [Path(mesh).stem.removesuffix("_hair").encode("ascii")
                        for mesh, *_ in parts[2 + faces:]]
    if len(hair_keys) != hairstyles or any(not key or len(key) >= 32 for key in hair_keys[1:]):
        raise ValueError("Invalid native Story hair key")
    catalog = destination.with_name("appearance.bin")
    temporary_catalog = catalog.with_suffix(".tmp")
    with temporary_catalog.open("wb") as output:
        output.write(struct.pack("<8sII", b"FNXAP158", faces, hairstyles))
        output.write(struct.pack(f"<{faces}I", *face_keys))
        for key in hair_keys:
            output.write(struct.pack("<32s", key))
    temporary_catalog.replace(catalog)
    return {"sha256": file_digest(destination), "bytes": destination.stat().st_size,
            "pose": PES_IDLE, "frame": PES_IDLE_FRAME, "faces": faces, "hair_options": hairstyles,
            "rejected": rejected}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exports", type=Path, help="local UE Viewer glTF and PNG export root")
    parser.add_argument("destination", type=Path, help="local StoryPreview/player.mesh")
    parser.add_argument("--demo-cpk", type=Path, required=True, help="owned PES21 scene package with the lineup idle")
    parser.add_argument("--body-cpk", type=Path, required=True, help="owned PES21 package with the body skeleton")
    parser.add_argument("--mobile-elf", type=Path, required=True, help="compatible owned PES Mobile libUE4.so")
    args = parser.parse_args()
    pose = read_idle_pose(args.demo_cpk, args.body_cpk, args.mobile_elf)
    print(json.dumps(prepare(args.exports, args.destination, pose), indent=2))


if __name__ == "__main__":
    main()
