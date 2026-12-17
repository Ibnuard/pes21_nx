"""Measure the neck on a released mobile face in mesh space at two mip levels.

Measurements alone never authorize a change of identity or appearance row.
Use only the reviewed skeleton scale and cooked vertex streams. If a region
has too few opaque samples or the levels disagree, keep the existing palette.
"""
import struct

import numpy as np

from realface_packed_vertex_audit import audit_core_streams
from realface_skin_batch import classify


def mesh_arrays(data, triangles):
    # The position buffer repeats stride and vertex count. Confirm the entire
    # set of streams (including triangle indices) before consuming any offset.
    offset = -1
    while True:
        offset = data.find(struct.pack("<I", 12), offset + 1)
        if offset < 0:
            raise ValueError("No validated mobile position stream")
        if data[offset:offset+8] != data[offset+8:offset+16]:
            continue
        vertices = struct.unpack_from("<I", data, offset + 4)[0]
        if not 50 < vertices < 18000:
            continue
        try:
            layout = audit_core_streams(data, vertices, triangles)
        except ValueError:
            continue
        break
    spans = layout["spans"]
    pos = np.frombuffer(data, "<f4", vertices*3, spans["position"]["offset"]).reshape(-1, 3)
    dtype = "<f4" if layout["full_precision_uvs"] else "<f2"
    uv = np.frombuffer(data, dtype, vertices*layout["uv_channels"]*2, spans["uv"]["offset"])
    uv = uv.reshape(vertices, -1)[:, :2].astype(float)
    ib = layout["index_buffer"]
    indices = np.frombuffer(data, "<u" + str(ib["index_size"]), ib["indices"], ib["data_offset"])
    if not np.isfinite(pos).all() or not np.isfinite(uv).all() or np.any(indices >= vertices):
        raise ValueError("Invalid geometry or UV")
    return pos, uv, indices.reshape(-1, 3)


def neck_sectors(pos, uv, faces, image):
    """Median RGB inside three sectors on each of two bands, in cooked cm."""
    z = pos[faces, 2]
    tri = faces[(z.max(1) >= 149) & (z.min(1) <= 157)]
    # Barycentric points sit inside each triangle, away from UV seams.
    weights = np.array([[i+.333, j+.333, 5.334-i-j]
                        for i in range(6) for j in range(6-i)]) / 6
    x, y, z = (weights @ pos[tri]).reshape(-1, 3).T
    coords = (weights @ uv[tri]).reshape(-1, 2)
    if np.any((coords < 0) | (coords > 1)):
        return None
    i, j = (coords * np.array(image.size)).astype(int).T
    rgba = np.asarray(image.convert("RGBA"))[j.clip(0, image.height-1), i.clip(0, image.width-1)]
    bands = []
    for low, high in [(150, 153.5), (153.5, 156.5)]:
        group = []
        for left, right in [(-10, -6), (-6, -1), (-1, 3.5)]:
            mask = ((x > 2) & (z >= low) & (z < high) & (y >= left) &
                    (y < right) & (rgba[:, 3] >= 250))
            if mask.sum() < 8:
                return None
            group.append(np.median(rgba[mask, :3], axis=0).tolist())
        bands.append(group)
    return bands


def review_neck(mesh, triangles, texture, palette, current, candidate):
    """Check the prior texture-based candidate against the released mesh."""
    if current not in range(1, 7) or candidate not in range(1, 7) or current == candidate:
        return "unchanged", []
    if len(texture.mips) < 2:
        return "missing_mip", []
    geometry = mesh_arrays(mesh, triangles)
    samples = []
    for level in range(2):
        groups = neck_sectors(*geometry, texture.decode(level))
        if groups is None:
            return "insufficient_samples", []
        samples.extend(classify(group, palette, current) for group in groups)
    if any(row["nearest_skin"] != candidate for row in samples):
        return "disagreement", samples
    if (sum(row["votes"].count(candidate) for row in samples) < 9 or
            any(row["improvement"] < 3 or row["delta_e76"][candidate] > 22 for row in samples)):
        return "uncertain", samples
    return "confirmed", samples
