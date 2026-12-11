"""Bake short local FL27 gestures against an existing Exhibition model bank."""

import argparse
from pathlib import Path
import struct
import zlib

import numpy as np
from scipy.spatial.transform import Rotation, Slerp

from build_exhibition_hub_players import CLIPS, animation_source, part


FRAMES = 25
ARM_BONES = ("sk_shoulder", "sk_upperarm", "sk_forearm", "sk_hand")


def arm_pose(source, idle, blend):
    """Carry only local arm rotations across the pose, preserving proportions."""
    result = idle.copy()
    for side in ("l", "r"):
        parent = "sk_chest"
        for name in ARM_BONES:
            joint = f"{name}_{side}"
            start = np.linalg.solve(source[parent], source[joint])
            end = np.linalg.solve(idle[parent], idle[joint])
            local = end.copy()
            local[:3, :3] = Slerp([0, 1], Rotation.from_matrix(
                np.stack((start[:3, :3], end[:3, :3]))))([blend]).as_matrix()[0]
            result[joint] = result[parent] @ local
            parent = joint
    return result


def ease(t):
    return t * t * (3 - 2 * t)


def body_track(data, frames, offset=0):
    vertices, joints, width, height = struct.unpack_from("<4I", data, offset)
    if not 0 < joints <= 32 or not 0 < vertices <= 48000 or width or height:
        raise ValueError("Unsupported Exhibition body")
    offset += 16 + vertices * 40
    return np.frombuffer(data, dtype="<f4", count=frames * joints * 12,
                         offset=offset).reshape(frames, joints, 3, 4)


def build(args):
    models = args.models.read_bytes()
    magic, count, frames = struct.unpack_from("<8s2I", models)
    body_id, offset, size, raw_size = struct.unpack_from("<4I", models, 16)
    if (magic, frames, body_id) != (b"FNXMD169", 2, 0) or count < 2:
        raise ValueError("Expected the paired Exhibition model bank")
    body = zlib.decompress(models[offset:offset + size])
    if len(body) != raw_size or struct.unpack_from("<2I", body) != (0, 2):
        raise ValueError("Invalid shared Exhibition model")
    expected = body_track(body, frames, 8)

    sample = animation_source(args)
    idle = [sample(clip, (0,))[0] for clip in CLIPS]
    folding = sample("armfolding_03_1.gani", tuple(range(6, 54, 2)))
    neutral = sample("match_home06.gani", (0,))[0]
    home = [arm_pose(source, idle[0], ease(max(0, (i - 10) / 14)))
            for i, source in enumerate(folding)]
    away = [arm_pose(neutral, idle[1], ease(i / (FRAMES - 1)))
            for i in range(FRAMES - 1)]
    motion = home + [idle[0]] + away + [idle[1]]
    baked = body_track(part(args.body, None, motion), 2 * FRAMES)
    track = baked.reshape(2, FRAMES, *baked.shape[1:])
    if track[:, -1].tobytes() != expected.tobytes():
        raise ValueError("Baked endpoint does not match the installed model rig")
    if not np.isfinite(track).all() or any(np.allclose(side[0], side[-1]) for side in track):
        raise ValueError("Invalid or static intro motion")
    args.output.write_bytes(struct.pack("<8s2I", b"FNXMO173", track.shape[2], FRAMES)
                            + track.tobytes())
    print(f"Two {FRAMES}-frame gestures, {args.output.stat().st_size} bytes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("models", "body", "mobile-elf", "demo-cpk", "output"):
        parser.add_argument(f"--{name}", type=Path, required=True)
    build(parser.parse_args())
